// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/video_decoder.hpp"

#include <errno.h>
#include <new>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/log.hpp"
#include "video_h264.hpp"
#include "video_mdev.hpp"
#if (defined(__QNXNTO__) && defined(__X86__)) || defined(NBT_TEST_SOFTWARE_VIDEO)
#define NBT_VIDEO_PRIVATE_WINDOW 1
#include "video_software.hpp"
#else
#include "video_mmr.hpp"
#endif

namespace nbt {
namespace app {
namespace {

// A backend owns its resources. The worker starts and releases thread-bound
// display objects. interrupt() may run on the caller to unblock a pending send.
#ifdef NBT_VIDEO_PRIVATE_WINDOW
typedef SoftwareVideo VideoOutput;
#else
class VideoOutput {
 public:
  bool configure(const VideoStream& stream, const VideoPlacement& where) {
    static unsigned sequence = 0;
    char path[64];
    snprintf(path, sizeof(path), "/dev/name/local/nbt-video-%d-%u", static_cast<int>(getpid()),
             ++sequence);
    return pipeline_.open(path, stream, where, 8) && channel_.open(path, 1000);
  }
  bool start() { return true; }
  void events() { pipeline_.log_events(); }
  void interrupt() { pipeline_.close(); }
  void finish() {}
  void close() { channel_.close(); }
  int send(MdevCode code, uint8_t* data, size_t size, unsigned timeout) {
    const struct iovec part = {data, size};
    return channel_.send(code, &part, 1, timeout);
  }

 private:
  MmrPipeline pipeline_;
  MdevChannel channel_;
};
#endif

const unsigned kRecords = 6;

uint64_t now_us() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

bool not_taken(int err) {
  return err == ETIMEDOUT || err == EAGAIN || err == EBUSY || err == EINTR;
}

/* One record for the decoder's input, in a buffer of its own (reused). */
struct Record {
  MdevCode code;
  bool idr;
  uint8_t* data;
  size_t size, capacity;
};

/* The head unit's pipeline and its input channel, fed by a thread of its
 * own from a small ring of records, so that the caller never waits on the
 * head unit; on the desktop, the records written as they would be sent
 * (NBT_VIDEO_CAPTURE). */
class Backend {
 public:
  explicit Backend(unsigned timeout_ms)
      : capture_(NULL),
        timeout_ms_(timeout_ms),
        head_(0),
        count_(0),
        running_(false),
        started_(false),
        stop_(false),
        failed_(false),
        await_idr_(false),
        config_lost_(false),
        sending_since_us_(0) {
    memset(records_, 0, sizeof(records_));
    memset(&stats_, 0, sizeof(stats_));
    pthread_mutex_init(&mutex_, NULL);
    pthread_cond_init(&cond_, NULL);
  }

  ~Backend() {
    shut_down();
    for (unsigned i = 0; i < kRecords; ++i) free(records_[i].data);
    pthread_cond_destroy(&cond_);
    pthread_mutex_destroy(&mutex_);
  }

  bool open(const char* capture, const VideoStream& stream, const VideoPlacement& where) {
    if (capture && capture[0]) {
      capture_ = fopen(capture, "wb");
      if (!capture_) return false;
    } else if (!output_.configure(stream, where)) {
      return false;
    }
    running_ = pthread_create(&thread_, NULL, &Backend::entry, this) == 0;
    if (!running_) return false;
    pthread_mutex_lock(&mutex_);
    while (!started_) pthread_cond_wait(&cond_, &mutex_);
    const bool ready = !failed_;
    pthread_mutex_unlock(&mutex_);
    return ready;
  }

  /* Copies `parts` into the next free record; false when none is free. */
  bool post(MdevCode code, bool idr, const struct iovec* parts, int count) {
    size_t size = 0;
    for (int i = 0; i < count; ++i) size += parts[i].iov_len;
    pthread_mutex_lock(&mutex_);
    bool ok = count_ < kRecords && !stop_ && !failed_;
    Record& r = records_[(head_ + count_) % kRecords];
    if (ok && size > r.capacity) {
      uint8_t* grown = static_cast<uint8_t*>(realloc(r.data, size));
      ok = grown != NULL;
      if (ok) {
        r.data = grown;
        r.capacity = size;
      }
    }
    if (ok) {
      r.code = code;
      r.idr = idr;
      r.size = 0;
      for (int i = 0; i < count; ++i) {
        memcpy(r.data + r.size, parts[i].iov_base, parts[i].iov_len);
        r.size += parts[i].iov_len;
      }
      ++count_;
      pthread_cond_signal(&cond_);
    }
    pthread_mutex_unlock(&mutex_);
    return ok;
  }

  /* What the sending thread found since the last call. */
  void take_flags(bool* failed, bool* await_idr, bool* config_lost) {
    pthread_mutex_lock(&mutex_);
    *failed = failed_;
    *await_idr = await_idr_;
    *config_lost = config_lost_;
    await_idr_ = config_lost_ = false;
    pthread_mutex_unlock(&mutex_);
  }

  void count_busy() {
    pthread_mutex_lock(&mutex_);
    ++stats_.busy;
    pthread_mutex_unlock(&mutex_);
  }

  VideoStats stats() {
    pthread_mutex_lock(&mutex_);
    VideoStats s = stats_;
    s.queued = count_;
    s.stalled_ms =
        sending_since_us_ ? static_cast<unsigned>((now_us() - sending_since_us_) / 1000u) : 0u;
    pthread_mutex_unlock(&mutex_);
    return s;
  }

  /* The pipeline goes first: a send it holds then ends, and the thread with
   * it. */
  void shut_down() {
    pthread_mutex_lock(&mutex_);
    stop_ = true;
    pthread_cond_signal(&cond_);
    pthread_mutex_unlock(&mutex_);
    output_.interrupt();
    if (running_) pthread_join(thread_, NULL);
    running_ = false;
    output_.close();
    if (capture_) fclose(capture_);
    capture_ = NULL;
  }

 private:
  static void* entry(void* self) {
    static_cast<Backend*>(self)->run();
    return NULL;
  }

  int transmit(const Record& r) {
    if (!capture_) return output_.send(r.code, r.data, r.size, timeout_ms_);
    MdevHeader header;
    mdev_header(&header, r.code, r.size);
    const bool ok = fwrite(&header, sizeof(header), 1, capture_) == 1 &&
                    (!r.size || fwrite(r.data, r.size, 1, capture_) == 1) && fflush(capture_) == 0;
    return ok ? 0 : EIO;
  }

  void run() {
    const bool ready = capture_ || output_.start();
    pthread_mutex_lock(&mutex_);
    failed_ = !ready;
    started_ = true;
    pthread_cond_signal(&cond_);
    while (ready) {
      while (!stop_ && !count_) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += 500000000;
        if (until.tv_nsec >= 1000000000) {
          until.tv_nsec -= 1000000000;
          ++until.tv_sec;
        }
        if (pthread_cond_timedwait(&cond_, &mutex_, &until) == ETIMEDOUT) {
          pthread_mutex_unlock(&mutex_);
          output_.events(); /* idle: what mm-renderer says */
          pthread_mutex_lock(&mutex_);
        }
      }
      /* At the end the head unit's pipeline is gone; a capture is written
       * whole. */
      if (stop_ && (!capture_ || !count_)) break;
      const Record& r = records_[head_];
      const uint64_t begin = now_us();
      sending_since_us_ = begin;
      pthread_mutex_unlock(&mutex_);
      const int err = transmit(r); /* the record stays ours until popped */
      output_.events();
      const unsigned took = static_cast<unsigned>(now_us() - begin);
      pthread_mutex_lock(&mutex_);
      sending_since_us_ = 0;
      stats_.last_send_us = took;
      if (took > stats_.max_send_us) stats_.max_send_us = took;
      const MdevCode code = r.code;
      head_ = (head_ + 1) % kRecords;
      --count_;
      if (!err) {
        if (code == kMdevPacket) ++stats_.decoded;
      } else if (not_taken(err) && code == kMdevPacket) {
        /* What follows would reference it: dropped up to the next IDR. */
        ++stats_.busy;
        await_idr_ = true;
        while (count_ && records_[head_].code == kMdevPacket && !records_[head_].idr) {
          head_ = (head_ + 1) % kRecords;
          --count_;
        }
      } else if (not_taken(err) && code == kMdevConfig) {
        config_lost_ = true; /* sent again before the next IDR */
      } else {
        log_info("video: the decoder's input is gone (record %d, errno %d)", code, err);
        failed_ = true;
        count_ = 0;
      }
    }
    pthread_mutex_unlock(&mutex_);
    output_.finish();
  }

  VideoOutput output_;
  FILE* capture_;
  unsigned timeout_ms_;
  pthread_t thread_;
  pthread_mutex_t mutex_;
  pthread_cond_t cond_;
  Record records_[kRecords];
  unsigned head_, count_;
  bool running_, started_, stop_, failed_, await_idr_, config_lost_;
  uint64_t sending_since_us_;
  VideoStats stats_;
};

}  // namespace

VideoDecoder::VideoDecoder()
    : state_(kClosed),
      backend_(NULL),
      sets_size_(0),
      sets_sent_(false),
      send_timeout_ms_(100),
      skipped_(0) {
  memset(&last_, 0, sizeof(last_));
}

VideoDecoder::~VideoDecoder() {
  close();
}

void video_destination(int window_w, int window_h, int picture_w, int picture_h, int fit,
                       int out[4]) {
  out[0] = out[1] = 0;
  out[2] = window_w;
  out[3] = window_h;
  if ((fit != kVideoFit && fit != kVideoCover) || window_w <= 0 || window_h <= 0 ||
      picture_w <= 0 || picture_h <= 0) {
    return;
  }
  /* The width decides when window_w / picture_w is the smaller scale (fit)
   * or the larger (cover). */
  const int64_t by_w = static_cast<int64_t>(window_w) * picture_h;
  const int64_t by_h = static_cast<int64_t>(window_h) * picture_w;
  int w = window_w, h = window_h;
  if (fit == kVideoFit ? by_w <= by_h : by_w >= by_h) {
    h = static_cast<int>((static_cast<int64_t>(picture_h) * window_w + picture_w / 2) / picture_w);
  } else {
    w = static_cast<int>((static_cast<int64_t>(picture_w) * window_h + picture_h / 2) / picture_h);
  }
  out[2] = w & ~1;
  out[3] = h & ~1;
  if (fit == kVideoFit) {
    out[0] = ((window_w - out[2]) / 2) & ~1;
    out[1] = ((window_h - out[3]) / 2) & ~1;
  }
}

namespace {

/* A group name the screen writer's URL can carry as it is, for a window of
 * a size given. */
bool group_ok(const VideoPlacement& where) {
  if (!where.group) return true;
  size_t n = 0;
  for (const char* c = where.group; *c; ++c, ++n) {
    const bool plain = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                       (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.';
    if (!plain || n >= kVideoGroupMax) return false;
  }
  return n > 0 && where.width > 0 && where.height > 0;
}

}  // namespace

bool VideoDecoder::open(const VideoStream& stream, const VideoPlacement& where) {
  close();
  if (stream.width <= 0 || stream.height <= 0 || stream.fps < 1 || stream.fps > 60 ||
      where.surface <= 0 || where.width < 0 || where.height < 0 || where.fit < kVideoStretch ||
      where.fit > kVideoCover || !group_ok(where)) {
    log_info("video: no stream %dx%d@%d to surface %d (%dx%d)", stream.width, stream.height,
             stream.fps, where.surface, where.width, where.height);
    return false;
  }
  const int64_t free = video_free_memory();
  if (!video_fits(stream)) {
    log_info("video: %dx%d does not fit: at most %dx%d, %llu MiB needed, %lld MiB free",
             stream.width, stream.height, kVideoMaxWidth, kVideoMaxHeight,
             static_cast<unsigned long long>(video_memory_needed(stream) >> 20),
             static_cast<long long>(free < 0 ? -1 : free >> 20));
    return false;
  }
  Backend* b = new (std::nothrow) Backend(send_timeout_ms_);
  const char* capture = getenv("NBT_VIDEO_CAPTURE");
  MdevFormat format;
  mdev_format(&format, stream.width, stream.height, stream.fps);
  const uint32_t start = 1;
  const struct iovec reset = {const_cast<uint32_t*>(&start), sizeof(start)};
  const struct iovec fmt = {&format, sizeof(format)};
  if (!b || !b->open(capture, stream, where) || !b->post(kMdevReset, false, &reset, 1) ||
      !b->post(kMdevFormat, false, &fmt, 1)) {
    log_info("video: no decoder for %dx%d@%d", stream.width, stream.height, stream.fps);
    delete b;
    return false;
  }
  backend_ = b;
  state_ = kAwaitIdr;
  sets_sent_ = false;
  skipped_ = 0;
  memset(&last_, 0, sizeof(last_));
  if (sets_size_) (void)set_parameter_sets(sets_, sets_size_); /* given before open() */
  static const char* const kFits[] = {"stretched", "fitted", "covering"};
  log_info("video: decoding %dx%d@%d to surface %d, %s%s%s%s, %lld MiB free", stream.width,
           stream.height, stream.fps, where.surface, kFits[where.fit],
           where.group ? ", in the window group " : "", where.group ? where.group : "",
           capture && capture[0] ? ", captured" : "",
           static_cast<long long>(free < 0 ? -1 : free >> 20));
  return true;
}

bool VideoDecoder::set_parameter_sets(const uint8_t* annexb, size_t size) {
  uint8_t sets[kParameterSetsMax];
  const size_t n = h264_parameter_sets(annexb, size, sets, sizeof(sets));
  if (!n) return false;
  if (n != sets_size_ || memcmp(sets, sets_, n) != 0) {
    memcpy(sets_, sets, n);
    sets_size_ = n;
    sets_sent_ = false;
  }
  if (!sets_sent_ && backend_) {
    const struct iovec part = {sets_, sets_size_};
    sets_sent_ = static_cast<Backend*>(backend_)->post(kMdevConfig, false, &part, 1);
  }
  return true;
}

VideoDecoder::Result VideoDecoder::decode(const uint8_t* au, size_t size, uint64_t pts_us) {
  if (state_ == kClosed) return kFailed;
  Backend* b = static_cast<Backend*>(backend_);
  bool failed = false, await_idr = false, config_lost = false;
  b->take_flags(&failed, &await_idr, &config_lost);
  if (failed) {
    close();
    return kFailed;
  }
  if (await_idr) state_ = kAwaitIdr;
  if (config_lost) sets_sent_ = false;
  if (!au || !size) return kSkipped;
  const H264Unit unit = h264_classify(au, size);
  if (unit.sets || (!sets_sent_ && sets_size_)) {
    (void)set_parameter_sets(unit.sets ? au : sets_, unit.sets ? size : sets_size_);
  }
  if (!unit.slice) return kDecoded; /* parameter sets alone: kept, sent */
  if (state_ == kAwaitIdr && !unit.idr) {
    ++skipped_;
    return kSkipped;
  }
  /* An IDR picture without its parameter sets: the last ones go before it,
   * in the same record, so a decoder that was reset has what it needs. */
  const bool prepend = unit.idr && !unit.sets && sets_size_ > 0;
  const uint64_t pts = pts_us ? pts_us : now_us();
  struct iovec parts[3];
  int count = 0;
  parts[count].iov_base = const_cast<uint64_t*>(&pts);
  parts[count++].iov_len = sizeof(pts);
  if (prepend) {
    parts[count].iov_base = sets_;
    parts[count++].iov_len = sets_size_;
  }
  parts[count].iov_base = const_cast<uint8_t*>(au);
  parts[count++].iov_len = size;
  if (!b->post(kMdevPacket, unit.idr, parts, count)) {
    /* The input is behind: this one is lost, and what references it. */
    b->count_busy();
    state_ = kAwaitIdr;
    return kBusy;
  }
  if (unit.idr) state_ = kRunning;
  return kDecoded;
}

VideoStats VideoDecoder::stats() const {
  VideoStats s = backend_ ? static_cast<Backend*>(backend_)->stats() : last_;
  s.skipped = skipped_;
  return s;
}

void VideoDecoder::close() {
  Backend* b = static_cast<Backend*>(backend_);
  if (b) {
    b->shut_down();
    last_ = b->stats();
    log_info("video: closed after %u pictures (%u skipped, %u not taken, longest send %u us)",
             last_.decoded, skipped_, last_.busy, last_.max_send_us);
  }
  delete b;
  backend_ = NULL;
  state_ = kClosed;
  sets_sent_ = false;
}

}  // namespace app
}  // namespace nbt

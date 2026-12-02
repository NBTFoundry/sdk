// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/video_decoder.hpp"

#include <errno.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/log.hpp"
#include "video_h264.hpp"
#include "video_mdev.hpp"
#include "video_mmr.hpp"

namespace nbt {
namespace app {
namespace {

/* Pictures the decoder's input may hold: 133 ms at 60 frames a second. A
 * slower decoder makes the send wait, then drop, instead of the delay grow. */
const unsigned kQueueCapacity = 8;
const unsigned kAttachWaitMs = 1000;
const unsigned kSetupTimeoutMs = 1000;

uint64_t now_us() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

/* The head unit's pipeline and its input channel; on the desktop, the
 * records written as they would be sent (NBT_VIDEO_CAPTURE). */
struct Backend {
  MmrPipeline pipeline;
  MdevChannel channel;
  FILE* capture;
  Backend() : capture(NULL) {}
  ~Backend() {
    channel.close();
    pipeline.close();
    if (capture) fclose(capture);
  }

  int send(MdevCode code, const struct iovec* parts, int count, unsigned timeout_ms) {
    if (!capture) return channel.send(code, parts, count, timeout_ms);
    size_t length = 0;
    for (int i = 0; i < count; ++i) length += parts[i].iov_len;
    MdevHeader header;
    mdev_header(&header, code, length);
    bool ok = fwrite(&header, sizeof(header), 1, capture) == 1;
    for (int i = 0; ok && i < count; ++i) {
      ok = !parts[i].iov_len || fwrite(parts[i].iov_base, parts[i].iov_len, 1, capture) == 1;
    }
    return ok && fflush(capture) == 0 ? 0 : EIO;
  }
};

unsigned g_sequence = 0;

}  // namespace

VideoDecoder::VideoDecoder()
    : state_(kClosed), backend_(NULL), sets_size_(0), sets_sent_(false), send_timeout_ms_(100) {
  memset(&stats_, 0, sizeof(stats_));
}

VideoDecoder::~VideoDecoder() { close(); }

bool VideoDecoder::open(const VideoStream& stream, const VideoPlacement& where) {
  close();
  if (stream.width <= 0 || stream.height <= 0 || stream.fps < 1 || stream.fps > 60 ||
      where.surface <= 0 || where.width < 0 || where.height < 0) {
    log_info("video: no stream %dx%d@%d to surface %d (%dx%d)", stream.width, stream.height,
             stream.fps, where.surface, where.width, where.height);
    return false;
  }
  Backend* b = new (std::nothrow) Backend;
  if (!b) return false;
  const char* capture = getenv("NBT_VIDEO_CAPTURE");
  bool ok;
  if (capture && capture[0]) {
    b->capture = fopen(capture, "wb");
    ok = b->capture != NULL;
  } else {
    /* An mdev name of this process: never iDrive's CarPlay's "mdev". */
    char path[64];
    snprintf(path, sizeof(path), "/dev/name/local/nbt-video-%d-%u", static_cast<int>(getpid()),
             ++g_sequence);
    ok = b->pipeline.open(path, stream, where, kQueueCapacity) &&
         b->channel.open(path, kAttachWaitMs);
  }
  MdevFormat format;
  mdev_format(&format, stream.width, stream.height, stream.fps);
  const uint32_t start = 1;
  const struct iovec reset = {const_cast<uint32_t*>(&start), sizeof(start)};
  const struct iovec fmt = {&format, sizeof(format)};
  ok = ok && b->send(kMdevReset, &reset, 1, kSetupTimeoutMs) == 0 &&
       b->send(kMdevFormat, &fmt, 1, kSetupTimeoutMs) == 0;
  if (!ok) {
    log_info("video: no decoder for %dx%d@%d", stream.width, stream.height, stream.fps);
    delete b;
    return false;
  }
  backend_ = b;
  state_ = kAwaitIdr;
  sets_sent_ = false;
  memset(&stats_, 0, sizeof(stats_));
  if (sets_size_) (void)set_parameter_sets(sets_, sets_size_); /* given before open() */
  log_info("video: decoding %dx%d@%d to surface %d (%dx%d)%s", stream.width, stream.height,
           stream.fps, where.surface, where.width, where.height, capture ? ", captured" : "");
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
    sets_sent_ = static_cast<Backend*>(backend_)->send(kMdevConfig, &part, 1, kSetupTimeoutMs) == 0;
  }
  return true;
}

VideoDecoder::Result VideoDecoder::decode(const uint8_t* au, size_t size, uint64_t pts_us) {
  if (state_ == kClosed) return kFailed;
  if (!au || !size) return kSkipped;
  const H264Unit unit = h264_classify(au, size);
  if (unit.sets) (void)set_parameter_sets(au, size);
  if (!unit.slice) return kDecoded; /* parameter sets alone: kept, sent */
  if (state_ == kAwaitIdr && !unit.idr) {
    ++stats_.skipped;
    return kSkipped;
  }
  /* An IDR picture without its parameter sets: the last ones go before it,
   * in the same record, so a decoder that was reset has what it needs. */
  return send(au, size, pts_us, unit.idr && !unit.sets && sets_size_ > 0);
}

VideoDecoder::Result VideoDecoder::send(const uint8_t* au, size_t size, uint64_t pts_us,
                                        bool prepend) {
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
  const uint64_t begin = now_us();
  const int err = static_cast<Backend*>(backend_)->send(kMdevPacket, parts, count, send_timeout_ms_);
  stats_.last_send_us = static_cast<unsigned>(now_us() - begin);
  if (stats_.last_send_us > stats_.max_send_us) stats_.max_send_us = stats_.last_send_us;
  if (err == 0) {
    ++stats_.decoded;
    state_ = kRunning;
    return kDecoded;
  }
  if (err == ETIMEDOUT || err == EAGAIN || err == EBUSY || err == EINTR) {
    /* Not taken: what follows would reference it. */
    ++stats_.busy;
    state_ = kAwaitIdr;
    return kBusy;
  }
  log_info("video: the decoder's input is gone (errno %d)", err);
  close();
  return kFailed;
}

void VideoDecoder::close() {
  if (backend_) {
    log_info("video: closed after %u pictures (%u skipped, %u not taken, longest send %u us)",
             stats_.decoded, stats_.skipped, stats_.busy, stats_.max_send_us);
  }
  delete static_cast<Backend*>(backend_);
  backend_ = NULL;
  state_ = kClosed;
  sets_sent_ = false;
}

}  // namespace app
}  // namespace nbt

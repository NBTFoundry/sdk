// SPDX-License-Identifier: MPL-2.0
/* nbt-asound.so: the head unit's libasound PCM playback API, as the NBT
 * toolchain's <sys/asoundlib.h> declares it, for a program that loads its
 * libasound at run time. What the program plays goes where an SDK
 * application's sound goes (AudioPcm): through NBT Manager's mixer when the
 * host names one (NBT_AUDIO_MIXER), else into the output and audio connection
 * the manager's Native audio setting gives (NBT_AUDIO_A2I, NBT_AUDIO_CONN,
 * NBT_AUDIO_ROUTE_NOTE). docs/api.md, "Audio".
 *
 * - Playback only, one channel per process (AudioPcm is one per process).
 * - Block mode, 16-bit little-endian, 1 or 2 voices, 8000 to 48000 Hz; a rate
 *   other than the output's (what the info call reports) is converted
 *   linearly.
 * - A write waits for room in frags_max fragments of frag_size bytes, as the
 *   device would. Playback starts once the queue is full
 *   (SND_PCM_START_FULL) or holds a fragment (START_DATA, START_GO). A queue
 *   that runs dry plays silence and starts again the same way; the status
 *   stays RUNNING, so no prepare is needed after it.
 * - The audio connection is wanted from the first sound until 10 s after the
 *   last one (asound_queue.hpp): the car's own sources play again meanwhile.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/asoundlib.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <new>

#include "asound_queue.hpp"
#include "nbt/app/audio_mix.hpp"
#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

using nbt::app::log_info;
using nbt::asound::FrameQueue;
using nbt::asound::QuietRoute;

namespace {

const int kMinFragment = 64;
const int kMaxFragment = 65536;
const int kMaxFrags = 256;
const int kMaxQueue = 1 << 20;
const unsigned kWriteWaitMs = 2000; /* no room for this long: the output stands still */
/* What the output still holds once the queue is empty: the mixer keeps two of
 * its fragments per client (11.6 ms), and the last render may be one more. */
const unsigned kFlushTailMs = 30;

int rate_flag(int rate) {
  switch (rate) {
    case 8000:
      return SND_PCM_RATE_8000;
    case 11025:
      return SND_PCM_RATE_11025;
    case 16000:
      return SND_PCM_RATE_16000;
    case 22050:
      return SND_PCM_RATE_22050;
    case 32000:
      return SND_PCM_RATE_32000;
    case 44100:
      return SND_PCM_RATE_44100;
    case 48000:
      return SND_PCM_RATE_48000;
    default:
      return 0;
  }
}

void deadline_in(struct timespec* ts, unsigned ms) {
  clock_gettime(CLOCK_REALTIME, ts);
  ts->tv_sec += ms / 1000;
  ts->tv_nsec += static_cast<long>(ms % 1000) * 1000000L;
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec += 1;
    ts->tv_nsec -= 1000000000L;
  }
}

/* The one open channel (AudioPcm is one per process). */
bool g_open = false;
pthread_mutex_t g_open_mu = PTHREAD_MUTEX_INITIALIZER;

}  // namespace

struct snd_pcm {
  nbt::app::AudioPcm out;
  pthread_mutex_t mu;
  pthread_cond_t room; /* signalled as the output takes frames */
  FrameQueue queue;
  QuietRoute route;
  int out_rate;
  bool configured, started, nonblock;
  int rate, voices, frag_bytes, frags, start_mode;
  uint64_t taken_bytes; /* played from the queue */
  unsigned underruns;

  snd_pcm()
      : out_rate(0),
        configured(false),
        started(false),
        nonblock(false),
        rate(0),
        voices(2),
        frag_bytes(0),
        frags(0),
        start_mode(SND_PCM_START_FULL),
        taken_bytes(0),
        underruns(0) {
    pthread_mutex_init(&mu, NULL);
    pthread_cond_init(&room, NULL);
  }
  ~snd_pcm() {
    pthread_cond_destroy(&room);
    pthread_mutex_destroy(&mu);
  }

  size_t start_level() const {
    if (start_mode == SND_PCM_START_FULL) return queue.capacity();
    return static_cast<size_t>(frag_bytes) < queue.capacity() ? static_cast<size_t>(frag_bytes)
                                                              : queue.capacity();
  }

  /* The output's playback thread. */
  static void render(void* context, int16_t* out_lr, int frames) {
    snd_pcm* pcm = static_cast<snd_pcm*>(context);
    pthread_mutex_lock(&pcm->mu);
    int got = 0;
    if (pcm->configured && !pcm->started && pcm->queue.used() &&
        pcm->queue.used() >= pcm->start_level()) {
      pcm->started = true;
    }
    if (pcm->started) {
      const size_t before = pcm->queue.used();
      got = pcm->queue.take(out_lr, frames);
      pcm->taken_bytes += before - pcm->queue.used();
      if (got < frames) { /* dry: silence, then a fresh start */
        pcm->started = false;
        ++pcm->underruns;
      }
      pthread_cond_broadcast(&pcm->room);
    } else {
      memset(out_lr, 0, static_cast<size_t>(frames) * 4u);
    }
    if (pcm->route.update(false, nbt::app::monotonic_ms())) pcm->out.set_route_wanted(false);
    pthread_mutex_unlock(&pcm->mu);
  }
};

namespace {

int open_channel(snd_pcm_t** handle, int mode) {
  if (!handle) return -EINVAL;
  *handle = NULL;
  if ((mode & SND_PCM_OPEN_DUPLEX) != SND_PCM_OPEN_PLAYBACK) return -EINVAL; /* playback only */
  pthread_mutex_lock(&g_open_mu);
  const bool busy = g_open;
  g_open = true;
  pthread_mutex_unlock(&g_open_mu);
  if (busy) return -EBUSY;
  snd_pcm* pcm = new (std::nothrow) snd_pcm;
  if (!pcm || !pcm->out.open(nbt::app::kMixRate, &snd_pcm::render, pcm, false)) {
    log_info("asound: no audio output");
    delete pcm;
    pthread_mutex_lock(&g_open_mu);
    g_open = false;
    pthread_mutex_unlock(&g_open_mu);
    return -ENODEV;
  }
  pcm->out_rate = pcm->out.sample_rate();
  pcm->nonblock = (mode & SND_PCM_OPEN_NONBLOCK) != 0;
  log_info("asound: playing at %d Hz", pcm->out_rate);
  *handle = pcm;
  return 0;
}

bool playback(int channel) {
  return channel == SND_PCM_CHANNEL_PLAYBACK;
}

int channel_info(snd_pcm_t* pcm, snd_pcm_channel_info_t* info) {
  if (!pcm || !info || !playback(info->channel)) return -EINVAL;
  const int channel = info->channel;
  memset(info, 0, sizeof(*info));
  info->channel = channel;
  strncpy(info->subname, "nbt-asound", sizeof(info->subname) - 1);
  info->formats = 1u << SND_PCM_SFMT_S16_LE;
  info->rates = static_cast<uint32_t>(rate_flag(pcm->out_rate));
  info->min_rate = info->max_rate = pcm->out_rate;
  info->min_voices = 1;
  info->max_voices = 2;
  info->max_buffer_size = kMaxQueue;
  info->min_fragment_size = kMinFragment;
  info->max_fragment_size = kMaxFragment;
  info->fragment_align = 4;
  return 0;
}

int channel_params(snd_pcm_t* pcm, snd_pcm_channel_params_t* p) {
  if (!pcm || !p || !playback(p->channel)) return -EINVAL;
  p->why_failed = 0;
  const int voices = p->format.voices;
  const int frame = voices * 2;
  if (p->mode != SND_PCM_MODE_BLOCK || p->format.format != SND_PCM_SFMT_S16_LE ||
      (voices != 1 && voices != 2) || (voices == 2 && !p->format.interleave) ||
      p->format.rate < 8000 || p->format.rate > 48000 || p->buf.block.frag_size < kMinFragment ||
      p->buf.block.frag_size > kMaxFragment || p->buf.block.frag_size % frame ||
      p->buf.block.frags_max < 1 || p->buf.block.frags_max > kMaxFrags ||
      static_cast<int64_t>(p->buf.block.frag_size) * p->buf.block.frags_max > kMaxQueue) {
    return -EINVAL;
  }
  pthread_mutex_lock(&pcm->mu);
  const bool ok = pcm->queue.reset(
      static_cast<size_t>(p->buf.block.frag_size) * static_cast<size_t>(p->buf.block.frags_max),
      voices, p->format.rate, pcm->out_rate);
  if (ok) {
    pcm->configured = true;
    pcm->started = false;
    pcm->rate = p->format.rate;
    pcm->voices = voices;
    pcm->frag_bytes = p->buf.block.frag_size;
    pcm->frags = p->buf.block.frags_max;
    pcm->start_mode = p->start_mode;
  }
  pthread_mutex_unlock(&pcm->mu);
  if (!ok) return -ENOMEM;
  log_info("asound: %d Hz x%d, %d-byte fragments x%d%s", p->format.rate, voices,
           p->buf.block.frag_size, p->buf.block.frags_max,
           p->format.rate != pcm->out_rate ? ", converted" : "");
  return 0;
}

int channel_setup(snd_pcm_t* pcm, snd_pcm_channel_setup_t* su) {
  if (!pcm || !su || !playback(su->channel)) return -EINVAL;
  const int channel = su->channel;
  memset(su, 0, sizeof(*su));
  su->channel = channel;
  su->mode = SND_PCM_MODE_BLOCK;
  pthread_mutex_lock(&pcm->mu);
  if (pcm->configured) {
    su->format.interleave = 1;
    su->format.format = SND_PCM_SFMT_S16_LE;
    su->format.rate = pcm->rate;
    su->format.voices = pcm->voices;
    su->buf.block.frag_size = pcm->frag_bytes;
    su->buf.block.frags = pcm->frags;
    su->buf.block.frags_min = 1;
    su->buf.block.frags_max = pcm->frags;
    su->buf.block.max_frag_size = kMaxFragment;
    su->msbits_per_sample = 16;
  }
  pthread_mutex_unlock(&pcm->mu);
  return pcm->configured ? 0 : -EINVAL;
}

int channel_status(snd_pcm_t* pcm, snd_pcm_channel_status_t* st) {
  if (!pcm || !st || !playback(st->channel)) return -EINVAL;
  const int channel = st->channel;
  memset(st, 0, sizeof(*st));
  st->channel = channel;
  st->mode = SND_PCM_MODE_BLOCK;
  gettimeofday(&st->stime, NULL);
  pthread_mutex_lock(&pcm->mu);
  st->status = !pcm->configured ? SND_PCM_STATUS_NOTREADY
               : pcm->started   ? SND_PCM_STATUS_RUNNING
                                : SND_PCM_STATUS_PREPARED;
  st->scount = static_cast<uint32_t>(pcm->taken_bytes);
  st->frag = pcm->frag_bytes ? static_cast<int32_t>(pcm->taken_bytes / pcm->frag_bytes) : 0;
  st->count = static_cast<int32_t>(pcm->queue.used());
  st->free = static_cast<int32_t>(pcm->queue.room());
  st->underrun = static_cast<int32_t>(pcm->underruns);
  pthread_mutex_unlock(&pcm->mu);
  return 0;
}

int channel_prepare(snd_pcm_t* pcm, int channel) {
  if (!pcm || !playback(channel)) return -EINVAL;
  pthread_mutex_lock(&pcm->mu);
  pcm->queue.clear();
  pcm->started = false;
  pthread_cond_broadcast(&pcm->room);
  pthread_mutex_unlock(&pcm->mu);
  return pcm->configured ? 0 : -EINVAL;
}

/* Plays out what is queued, then stops. */
int channel_flush(snd_pcm_t* pcm, int channel) {
  if (!pcm || !playback(channel)) return -EINVAL;
  pthread_mutex_lock(&pcm->mu);
  /* Whatever played lately is still in the output once the queue is empty
   * (the render that empties it also marks it dry). */
  const bool played = pcm->started || pcm->queue.used();
  if (pcm->queue.used()) pcm->started = true;
  const size_t bytes_per_s =
      static_cast<size_t>(pcm->rate ? pcm->rate : 1) * pcm->queue.frame_bytes();
  const unsigned wait_ms = static_cast<unsigned>(pcm->queue.used() * 1000u / bytes_per_s) + 500u;
  struct timespec until;
  deadline_in(&until, wait_ms);
  while (pcm->queue.used() && pthread_cond_timedwait(&pcm->room, &pcm->mu, &until) != ETIMEDOUT) {
  }
  pcm->queue.clear();
  pcm->started = false;
  pthread_mutex_unlock(&pcm->mu);
  if (played) usleep(kFlushTailMs * 1000u);
  return 0;
}

ssize_t write_frames(snd_pcm_t* pcm, const void* buffer, size_t size) {
  if (!pcm || (!buffer && size)) return -EINVAL;
  const uint8_t* data = static_cast<const uint8_t*>(buffer);
  pthread_mutex_lock(&pcm->mu);
  if (!pcm->configured || size % pcm->queue.frame_bytes()) {
    pthread_mutex_unlock(&pcm->mu);
    return -EINVAL;
  }
  if (pcm->route.update(nbt::asound::audible(data, size), nbt::app::monotonic_ms())) {
    pcm->out.set_route_wanted(pcm->route.wanted());
  }
  size_t done = 0;
  while (done < size) {
    const size_t n = pcm->queue.put(data + done, size - done);
    done += n;
    if (done == size) break;
    if (!pcm->started && pcm->queue.used() >= pcm->start_level()) pcm->started = true;
    if (pcm->nonblock) break;
    struct timespec until;
    deadline_in(&until, kWriteWaitMs);
    const size_t before = pcm->queue.used();
    while (pcm->queue.room() < pcm->queue.frame_bytes() &&
           pthread_cond_timedwait(&pcm->room, &pcm->mu, &until) != ETIMEDOUT) {
    }
    if (pcm->queue.used() == before) break; /* nothing played meanwhile */
  }
  pthread_mutex_unlock(&pcm->mu);
  if (!done && size) return pcm->nonblock ? -EAGAIN : -EIO;
  return static_cast<ssize_t>(done);
}

}  // namespace

extern "C" {

const char* snd_strerror(int errnum) {
  return strerror(errnum < 0 ? -errnum : errnum);
}

int snd_cards(void) {
  return 1;
}

int snd_pcm_open(snd_pcm_t** handle, int card, int device, int mode) {
  (void)card;
  (void)device;
  return open_channel(handle, mode);
}

int snd_pcm_open_name(snd_pcm_t** handle, char* name, int mode) {
  (void)name;
  return open_channel(handle, mode);
}

int snd_pcm_open_preferred(snd_pcm_t** handle, int* rcard, int* rdevice, int mode) {
  const int rc = open_channel(handle, mode);
  if (rc == 0) {
    if (rcard) *rcard = 0;
    if (rdevice) *rdevice = 0;
  }
  return rc;
}

int snd_pcm_close(snd_pcm_t* pcm) {
  if (!pcm) return -EINVAL;
  pcm->out.close(); /* joins the playback thread: render is done with pcm */
  delete pcm;
  pthread_mutex_lock(&g_open_mu);
  g_open = false;
  pthread_mutex_unlock(&g_open_mu);
  return 0;
}

int snd_pcm_nonblock_mode(snd_pcm_t* pcm, int nonblock) {
  if (!pcm) return -EINVAL;
  pthread_mutex_lock(&pcm->mu);
  pcm->nonblock = nonblock != 0;
  pthread_mutex_unlock(&pcm->mu);
  return 0;
}

int snd_pcm_channel_info(snd_pcm_t* pcm, snd_pcm_channel_info_t* info) {
  return channel_info(pcm, info);
}
int snd_pcm_plugin_info(snd_pcm_t* pcm, snd_pcm_channel_info_t* info) {
  return channel_info(pcm, info);
}
int snd_pcm_channel_params(snd_pcm_t* pcm, snd_pcm_channel_params_t* params) {
  return channel_params(pcm, params);
}
int snd_pcm_plugin_params(snd_pcm_t* pcm, snd_pcm_channel_params_t* params) {
  return channel_params(pcm, params);
}
int snd_pcm_channel_setup(snd_pcm_t* pcm, snd_pcm_channel_setup_t* setup) {
  return channel_setup(pcm, setup);
}
int snd_pcm_plugin_setup(snd_pcm_t* pcm, snd_pcm_channel_setup_t* setup) {
  return channel_setup(pcm, setup);
}
int snd_pcm_channel_status(snd_pcm_t* pcm, snd_pcm_channel_status_t* status) {
  return channel_status(pcm, status);
}
int snd_pcm_plugin_status(snd_pcm_t* pcm, snd_pcm_channel_status_t* status) {
  return channel_status(pcm, status);
}
int snd_pcm_channel_prepare(snd_pcm_t* pcm, int channel) {
  return channel_prepare(pcm, channel);
}
int snd_pcm_plugin_prepare(snd_pcm_t* pcm, int channel) {
  return channel_prepare(pcm, channel);
}
int snd_pcm_channel_go(snd_pcm_t* pcm, int channel) {
  if (!pcm || !playback(channel)) return -EINVAL;
  pthread_mutex_lock(&pcm->mu);
  if (pcm->configured) pcm->started = true;
  pthread_mutex_unlock(&pcm->mu);
  return pcm->configured ? 0 : -EINVAL;
}
int snd_pcm_channel_flush(snd_pcm_t* pcm, int channel) {
  return channel_flush(pcm, channel);
}
int snd_pcm_plugin_flush(snd_pcm_t* pcm, int channel) {
  return channel_flush(pcm, channel);
}
/* Stops at once: what is queued is dropped. */
int snd_pcm_plugin_playback_drain(snd_pcm_t* pcm) {
  if (!pcm) return -EINVAL;
  pthread_mutex_lock(&pcm->mu);
  pcm->queue.clear();
  pcm->started = false;
  pthread_cond_broadcast(&pcm->room);
  pthread_mutex_unlock(&pcm->mu);
  return 0;
}
ssize_t snd_pcm_write(snd_pcm_t* pcm, const void* buffer, size_t size) {
  return write_frames(pcm, buffer, size);
}
ssize_t snd_pcm_plugin_write(snd_pcm_t* pcm, const void* buffer, size_t size) {
  return write_frames(pcm, buffer, size);
}

}  // extern "C"

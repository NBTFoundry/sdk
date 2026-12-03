// SPDX-License-Identifier: MPL-2.0
// The mixer's voice: prompts and the microphone (src/audio_voice.hpp).
#include "audio_voice.hpp"

#include <errno.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "nbt/app/audio_mix.hpp"
#include "nbt/app/audio_route.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace app {

namespace {

// The head unit's navigation prompter, as its own navigation speaks: the A2I
// input "/input_mono_0", mono, 44100 Hz (else 48000), with the audio focus
// of eSRC_NAV_AUTO (0x1a) on the speakers (0x1). Opened for each prompt and
// closed once the focus is given back: held open, it keeps iDrive's own
// prompts silent.
const char kPromptEndpoint[] = "/input_mono_0";
const uint32_t kPromptSource = 0x1a, kPromptSink = 0x1;
const int kPromptRates[] = {44100, 48000};
const uint32_t kPromptCookies[] = {kA2iCookie, kA2iCookieFactory};
enum {
  kPromptBufferBytes = 512,
  kPromptBuffers = 2,
  kPromptSamples = kPromptBufferBytes / 2,
  kRingSamples = 8 * kMixRate,  // 8 s
  kGrantTimeoutMs = 2000,       // the focus: else the prompt plays in the mix
  kReleaseWaitMs = 5500,        // the focus given back (audioconn's own limit: 5 s)
  kHoldMs = 500,                // after the prompt's last sound, before the focus goes
  kQuietEndMs = 2000,           // a prompt without an end: over after this long without audio
  kMixStuckMs = 3000,           // in the mix, nothing taken (no output): dropped
  kBackoffMs = 30000,           // after a refusal: the mix only
  kDuckGain = 16450,            // -12 dB, 16.16
  kAttackMs = 80,
  kReleaseMs = 500,
};
const int32_t kUnity = 65536;
const int32_t kAttackStep = (kUnity - kDuckGain) / (kAttackMs * kMixRate / 1000) + 1;
const int32_t kReleaseStep = (kUnity - kDuckGain) / (kReleaseMs * kMixRate / 1000) + 1;

// The car's microphone, as its CarPlay voice uplink records it: echo
// cancelled, 16 kHz mono.
const char kMicEndpoint[] = "/output_mono_AirPlayUL";
const uint32_t kMicCookies[] = {kA2iCookieCapture, kA2iCookieFactory};
enum { kMicBufferBytes = 512, kMicBuffers = 2, kMicTimeoutMs = 2000, kMicSocketBuffer = 65536 };

// The variable's value when it names one, else `fallback`; "0" or "" turns it off.
void endpoint_from(const char* name, const char* fallback, char* out, size_t size) {
  const char* value = getenv(name);
  if (!value) value = fallback;
  if (!strcmp(value, "0")) value = "";
  snprintf(out, size, "%s", a2i_endpoint_valid(value) ? value : "");
}

// An audio focus asked for (build) or given back (release) through
// audioconn, on a thread of its own so that the prompter keeps feeding its
// input meanwhile. A job its owner gave up on finishes by itself: a focus
// granted that late is given back at once.
struct FocusJob {
  char path[128];
  uint32_t args[2];
  bool build;
  bool done, abandoned;  // under g_focus_mutex
  int status;
};
pthread_mutex_t g_focus_mutex = PTHREAD_MUTEX_INITIALIZER;

void* focus_entry(void* arg) {
  FocusJob* job = static_cast<FocusJob*>(arg);
  char out[256];
  const int status =
      AudioRoute::run(job->path, job->build ? 'b' : 'r', job->args, 2, out, sizeof(out));
  pthread_mutex_lock(&g_focus_mutex);
  job->status = status;
  job->done = true;
  const bool abandoned = job->abandoned;
  pthread_mutex_unlock(&g_focus_mutex);
  if (abandoned) {
    if (job->build && status == 0) {
      log_info("mixer: the prompt focus came after it was given up: given back");
      (void)AudioRoute::run(job->path, 'r', job->args, 2, out, sizeof(out));
    }
    delete job;
  }
  return NULL;
}

FocusJob* focus_start(const char* path, uint32_t source, uint32_t sink, bool build) {
  FocusJob* job = new (std::nothrow) FocusJob;
  if (!job) return NULL;
  snprintf(job->path, sizeof(job->path), "%s", path);
  job->args[0] = source;
  job->args[1] = sink;
  job->build = build;
  job->done = job->abandoned = false;
  job->status = -1;
  pthread_t thread;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  const bool started = pthread_create(&thread, &attr, &focus_entry, job) == 0;
  pthread_attr_destroy(&attr);
  if (!started) {
    delete job;
    return NULL;
  }
  return job;
}

// True once the job ended: its exit status in *status, the job freed.
bool focus_done(FocusJob* job, int* status) {
  pthread_mutex_lock(&g_focus_mutex);
  const bool done = job->done;
  pthread_mutex_unlock(&g_focus_mutex);
  if (!done) return false;
  *status = job->status;
  delete job;
  return true;
}

void focus_abandon(FocusJob* job) {
  pthread_mutex_lock(&g_focus_mutex);
  const bool done = job->done;
  job->abandoned = true;
  pthread_mutex_unlock(&g_focus_mutex);
  if (!done) return;
  if (job->build && job->status == 0) {  // granted just now: given back
    char out[256];
    (void)AudioRoute::run(job->path, 'r', job->args, 2, out, sizeof(out));
  }
  delete job;
}

}  // namespace

void Resampler::reset(uint32_t in_rate, uint32_t out_rate) {
  step_ =
      out_rate ? static_cast<uint32_t>((static_cast<uint64_t>(in_rate) << 16) / out_rate) : 65536;
  if (!step_) step_ = 1;
  phase_ = 0;
  prev_ = 0;
  primed_ = false;
}

int Resampler::feed(int32_t sample, int16_t* out) {
  if (!primed_) {
    prev_ = sample;
    primed_ = true;
    return 0;
  }
  int n = 0;
  while (phase_ < 65536u && n < kMaxOut) {
    const int64_t value = prev_ + ((static_cast<int64_t>(sample - prev_) * phase_) >> 16);
    out[n++] = static_cast<int16_t>(value);
    phase_ += step_;
  }
  phase_ = phase_ >= 65536u ? phase_ - 65536u : 0;
  prev_ = sample;
  return n;
}

// --- Prompts ---

MixPrompter::MixPrompter()
    : running_(false),
      stop_(false),
      ring_(NULL),
      head_(0),
      used_(0),
      in_channels_(1),
      pending_(false),
      active_(false),
      ended_(true),
      mix_(false),
      last_audio_ms_(0),
      taken_ms_(0),
      gain_(kUnity),
      event_head_(0),
      event_count_(0),
      carry_count_(0),
      carry_at_(0),
      source_(kPromptSource),
      sink_(kPromptSink),
      rate_(0),
      cookie_(0),
      backoff_until_(0),
      prompts_(0) {
  pthread_mutex_init(&mutex_, NULL);
  pthread_cond_init(&wake_, NULL);
  endpoint_[0] = audioconn_[0] = '\0';
}

MixPrompter::~MixPrompter() {
  stop();
  delete[] ring_;
  pthread_cond_destroy(&wake_);
  pthread_mutex_destroy(&mutex_);
}

bool MixPrompter::start() {
  if (running_) return true;
  if (!ring_) ring_ = new (std::nothrow) int16_t[kRingSamples];
  if (!ring_) return false;
  // NBT_PROMPT_EP: another input, or "0": prompts in the mix only.
  endpoint_from("NBT_PROMPT_EP", kPromptEndpoint, endpoint_, sizeof(endpoint_));
  if (endpoint_[0] && !AudioRoute::find_binary(audioconn_, sizeof(audioconn_))) {
    log_info("mixer: no audioconn: prompts in the mix");
    endpoint_[0] = '\0';
  }
  stop_ = false;
  running_ = pthread_create(&thread_, NULL, &MixPrompter::entry, this) == 0;
  if (running_) {
    log_info("mixer: prompts %s%s", endpoint_[0] ? "on the navigation prompter " : "in the mix",
             endpoint_);
  }
  return running_;
}

void MixPrompter::stop() {
  if (!running_) return;
  pthread_mutex_lock(&mutex_);
  stop_ = true;
  pthread_cond_signal(&wake_);
  pthread_mutex_unlock(&mutex_);
  pthread_join(thread_, NULL);
  running_ = false;
}

void* MixPrompter::entry(void* self) {
  static_cast<MixPrompter*>(self)->run();
  return NULL;
}

void MixPrompter::begin(uint32_t rate, int channels) {
  pthread_mutex_lock(&mutex_);
  in_.reset(rate, kMixRate);
  in_channels_ = channels == 2 ? 2 : 1;
  ended_ = false;
  last_audio_ms_ = monotonic_ms();
  if (!active_) {
    pending_ = true;
    pthread_cond_signal(&wake_);
  }
  pthread_mutex_unlock(&mutex_);
}

void MixPrompter::push(const uint8_t* pcm, size_t bytes) {
  if (!ring_) return;
  const size_t frame = 2u * static_cast<size_t>(in_channels_);
  pthread_mutex_lock(&mutex_);
  if (!ended_) last_audio_ms_ = monotonic_ms();
  size_t dropped = 0;
  for (size_t at = 0; at + frame <= bytes; at += frame) {
    int16_t left, right;
    memcpy(&left, pcm + at, 2);  // any alignment: the car faults on a misaligned load
    memcpy(&right, pcm + at + (frame - 2), 2);
    int16_t out[Resampler::kMaxOut];
    const int n = in_.feed((static_cast<int32_t>(left) + right) / 2, out);
    for (int i = 0; i < n; ++i) {
      if (used_ == static_cast<size_t>(kRingSamples)) {
        ++dropped;
        continue;
      }
      ring_[(head_ + used_++) % kRingSamples] = out[i];
    }
  }
  pthread_mutex_unlock(&mutex_);
  if (dropped)
    log_info("mixer: a prompt's queue is full: %u samples dropped", static_cast<unsigned>(dropped));
}

void MixPrompter::end() {
  pthread_mutex_lock(&mutex_);
  ended_ = true;
  pthread_mutex_unlock(&mutex_);
}

bool MixPrompter::in_mix() const {
  pthread_mutex_lock(&mutex_);
  const bool mix = mix_;
  pthread_mutex_unlock(&mutex_);
  return mix;
}

bool MixPrompter::take_event(char* type, int* value) {
  pthread_mutex_lock(&mutex_);
  const bool any = event_count_ != 0;
  if (any) {
    const uint16_t e = events_[event_head_];
    *type = static_cast<char>(e >> 8);
    *value = e & 0xff;
    event_head_ = (event_head_ + 1) % kEvents;
    --event_count_;
  }
  pthread_mutex_unlock(&mutex_);
  return any;
}

// Under mutex_. A full queue drops the oldest: the clients are behind.
void MixPrompter::push_event_locked(char type, int value) {
  if (event_count_ == kEvents) {
    event_head_ = (event_head_ + 1) % kEvents;
    --event_count_;
  }
  events_[(event_head_ + event_count_) % kEvents] =
      static_cast<uint16_t>(static_cast<uint8_t>(type) << 8 | (value & 0xff));
  ++event_count_;
}

// The prompter thread: the navigation focus changed.
void MixPrompter::note_focus(int focus) {
  pthread_mutex_lock(&mutex_);
  push_event_locked('F', focus);
  pthread_mutex_unlock(&mutex_);
}

bool MixPrompter::render(int32_t* voice, int32_t* gain, int frames) {
  pthread_mutex_lock(&mutex_);
  if (!active_ && !mix_ && gain_ == kUnity) {
    pthread_mutex_unlock(&mutex_);
    return false;
  }
  const int32_t target = active_ ? kDuckGain : kUnity;
  for (int i = 0; i < frames; ++i) {
    if (gain_ > target) {
      gain_ = gain_ - kAttackStep < target ? target : gain_ - kAttackStep;
    } else if (gain_ < target) {
      gain_ = gain_ + kReleaseStep > target ? target : gain_ + kReleaseStep;
    }
    gain[i] = gain_;
    voice[i] = 0;
    if (mix_ && used_) {
      voice[i] = ring_[head_];
      head_ = (head_ + 1) % kRingSamples;
      --used_;
    }
  }
  if (mix_) taken_ms_ = monotonic_ms();
  pthread_mutex_unlock(&mutex_);
  return true;
}

void MixPrompter::run() {
  pthread_mutex_lock(&mutex_);
  while (!stop_) {
    if (!pending_) {
      pthread_cond_wait(&wake_, &mutex_);
      continue;
    }
    pending_ = false;
    active_ = true;  // everything else is lowered from now on
    pthread_mutex_unlock(&mutex_);
    finish(play_one());
    pthread_mutex_lock(&mutex_);
  }
  pthread_mutex_unlock(&mutex_);
}

bool MixPrompter::ended_locked(uint64_t now) const {
  return ended_ || now - last_audio_ms_ >= static_cast<uint64_t>(kQuietEndMs);
}

void MixPrompter::finish(int outcome) {
  pthread_mutex_lock(&mutex_);
  active_ = false;
  push_event_locked('D', outcome);
  // Audio that came during the release: another prompt.
  if (used_ || !ended_locked(monotonic_ms())) pending_ = true;
  pthread_mutex_unlock(&mutex_);
}

// One prompt: on the navigation prompter once its focus is granted, else in
// the mix. Its outcome.
int MixPrompter::play_one() {
  const unsigned number = ++prompts_;
  const uint64_t asked = monotonic_ms();
  if (!endpoint_[0] || asked < backoff_until_) return play_in_mix();
  if (!open_endpoint()) {
    backoff_until_ = asked + kBackoffMs;
    log_info("mixer: prompt %u: the navigation prompter does not open: in the mix (for %u s)",
             number, kBackoffMs / 1000u);
    return play_in_mix();
  }
  note_focus(kMixFocusAsking);
  FocusJob* build = focus_start(audioconn_, source_, sink_, true);
  int status = -1;
  bool granted = false, alive = true;
  while (build) {
    if (focus_done(build, &status)) {
      granted = status == 0;
      break;
    }
    if (stop_ || !alive || monotonic_ms() - asked >= static_cast<uint64_t>(kGrantTimeoutMs)) {
      focus_abandon(build);
      break;
    }
    alive = write_silence();
  }
  if (granted && !alive) {  // the endpoint stopped meanwhile: the focus goes back
    release_focus(number);
  } else if (!granted) {
    note_focus(kMixFocusNone);
  }
  if (!granted || !alive) {
    out_.close();
    backoff_until_ = monotonic_ms() + kBackoffMs;
    log_info("mixer: prompt %u: the navigation focus was not granted (%d): in the mix (for %u s)",
             number, status, kBackoffMs / 1000u);
    return play_in_mix();
  }
  note_focus(kMixFocusHeld);
  log_info("mixer: prompt %u on the navigation prompter, focus after %u ms", number,
           static_cast<unsigned>(monotonic_ms() - asked));
  const bool played = play_on_endpoint();
  release_focus(number);
  out_.close();
  if (!played) {
    log_info("mixer: prompt %u: the navigation prompter stopped taking sound: the rest dropped",
             number);
    return kMixPromptDropped;
  }
  return kMixPromptPrompter;
}

// Gives the focus back, feeding the endpoint silence meanwhile.
void MixPrompter::release_focus(unsigned number) {
  note_focus(kMixFocusReturning);
  FocusJob* release = focus_start(audioconn_, source_, sink_, false);
  const uint64_t releasing = monotonic_ms();
  int status = -1;
  while (release && !focus_done(release, &status)) {
    if (monotonic_ms() - releasing >= static_cast<uint64_t>(kReleaseWaitMs)) {
      focus_abandon(release);
      log_info("mixer: prompt %u: the focus was not given back in time", number);
      break;
    }
    if (!out_.is_open() || !write_silence()) usleep(5000);
  }
  note_focus(kMixFocusNone);
}

// The endpoint in the format it took last time, else each one in turn.
bool MixPrompter::open_endpoint() {
  carry_count_ = carry_at_ = 0;
  for (size_t r = 0; r < sizeof(kPromptRates) / sizeof(kPromptRates[0]); ++r) {
    for (size_t c = 0; c < sizeof(kPromptCookies) / sizeof(kPromptCookies[0]); ++c) {
      const int rate = rate_ ? rate_ : kPromptRates[r];
      const uint32_t cookie = rate_ ? cookie_ : kPromptCookies[c];
      const A2iFormat format = {1, rate, kPromptBufferBytes, kPromptBuffers, cookie, 2000};
      if (out_.open(endpoint_, format)) {
        rate_ = rate;
        cookie_ = cookie;
        to_endpoint_.reset(kMixRate, static_cast<uint32_t>(rate));
        return true;
      }
      if (rate_) return false;  // what worked before no longer does
    }
  }
  return false;
}

bool MixPrompter::write_silence() {
  int16_t silence[kPromptSamples];
  memset(silence, 0, sizeof(silence));
  return out_.write(silence, kPromptSamples);
}

// Up to `count` samples at the endpoint's rate.
int MixPrompter::take(int16_t* out, int count) {
  int n = 0;
  pthread_mutex_lock(&mutex_);
  while (n < count) {
    if (carry_at_ < carry_count_) {
      out[n++] = carry_[carry_at_++];
      continue;
    }
    if (!used_) break;
    const int16_t sample = ring_[head_];
    head_ = (head_ + 1) % kRingSamples;
    --used_;
    carry_count_ = to_endpoint_.feed(sample, carry_);
    carry_at_ = 0;
  }
  pthread_mutex_unlock(&mutex_);
  return n;
}

// Plays the ring as it fills, until the prompt ended and kHoldMs passed
// after its last sound. False when the endpoint stopped taking buffers (the
// car's own prompt took it): the rest is dropped.
bool MixPrompter::play_on_endpoint() {
  uint64_t quiet_since = 0;
  int16_t buffer[kPromptSamples];
  while (!stop_) {
    const int n = take(buffer, kPromptSamples);
    const uint64_t now = monotonic_ms();
    if (n > 0) {
      quiet_since = 0;
    } else {
      pthread_mutex_lock(&mutex_);
      const bool ended = ended_locked(now) && !used_;
      pthread_mutex_unlock(&mutex_);
      if (ended && !quiet_since) quiet_since = now;
      if (ended && now - quiet_since >= static_cast<uint64_t>(kHoldMs)) return true;
    }
    if (n < kPromptSamples)
      memset(buffer + n, 0, sizeof(int16_t) * static_cast<size_t>(kPromptSamples - n));
    if (!out_.write(buffer, kPromptSamples)) {
      pthread_mutex_lock(&mutex_);
      head_ = used_ = 0;
      ended_ = true;
      pthread_mutex_unlock(&mutex_);
      return false;
    }
  }
  return true;
}

// The render thread takes the prompt from the ring; over once it ended and
// kHoldMs passed after its last sound.
int MixPrompter::play_in_mix() {
  pthread_mutex_lock(&mutex_);
  mix_ = true;
  taken_ms_ = monotonic_ms();
  pthread_mutex_unlock(&mutex_);
  uint64_t quiet_since = 0;
  int outcome = kMixPromptMix;
  while (!stop_) {
    usleep(10000);
    const uint64_t now = monotonic_ms();
    pthread_mutex_lock(&mutex_);
    const bool empty = !used_, ended = ended_locked(now);
    const bool stuck = !empty && now - taken_ms_ >= static_cast<uint64_t>(kMixStuckMs);
    if (stuck) head_ = used_ = 0;
    pthread_mutex_unlock(&mutex_);
    if (stuck) {
      log_info("mixer: a prompt in the mix found no output: dropped");
      outcome = kMixPromptDropped;
      break;
    }
    if (!empty || !ended) {
      quiet_since = 0;
      continue;
    }
    if (!quiet_since) quiet_since = now;
    if (now - quiet_since >= static_cast<uint64_t>(kHoldMs)) break;
  }
  pthread_mutex_lock(&mutex_);
  mix_ = false;
  pthread_mutex_unlock(&mutex_);
  return outcome;
}

// --- The microphone ---

MixMic::MixMic() : live_(false), joinable_(false), stop_(false), rate_(0) {
  pthread_mutex_init(&mutex_, NULL);
  for (int i = 0; i < kClients; ++i) {
    fds_[i] = -1;
    answered_[i] = broken_[i] = false;
  }
}

MixMic::~MixMic() {
  stop();
  pthread_mutex_destroy(&mutex_);
}

bool MixMic::add(int fd) {
  const int buffer = kMicSocketBuffer;  // a few seconds of it: a part sent breaks the stream
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
  pthread_mutex_lock(&mutex_);
  int slot = -1;
  for (int i = 0; i < kClients && slot < 0; ++i) {
    if (fds_[i] < 0) slot = i;
  }
  if (slot >= 0) {
    fds_[slot] = fd;
    answered_[slot] = broken_[slot] = false;
  }
  const bool start = slot >= 0 && !live_;
  if (slot >= 0 && live_ && rate_) answer_locked(rate_);  // already recording
  pthread_mutex_unlock(&mutex_);
  if (slot < 0) return false;
  if (!start) return true;
  if (joinable_) {  // the last recording, still closing the microphone
    pthread_join(thread_, NULL);
    joinable_ = false;
  }
  pthread_mutex_lock(&mutex_);
  stop_ = false;
  rate_ = 0;
  live_ = pthread_create(&thread_, NULL, &MixMic::entry, this) == 0;
  joinable_ = live_;
  if (!live_) answer_locked(-1);
  pthread_mutex_unlock(&mutex_);
  return true;
}

void MixMic::remove(int fd) {
  pthread_mutex_lock(&mutex_);
  for (int i = 0; i < kClients; ++i) {
    if (fds_[i] == fd) fds_[i] = -1;
  }
  pthread_mutex_unlock(&mutex_);
}

int MixMic::take_broken() {
  pthread_mutex_lock(&mutex_);
  int fd = -1;
  for (int i = 0; i < kClients && fd < 0; ++i) {
    if (fds_[i] >= 0 && broken_[i]) {
      fd = fds_[i];
      broken_[i] = false;
    }
  }
  pthread_mutex_unlock(&mutex_);
  return fd;
}

void MixMic::stop() {
  pthread_mutex_lock(&mutex_);
  stop_ = true;
  pthread_mutex_unlock(&mutex_);
  if (joinable_) {
    pthread_join(thread_, NULL);
    joinable_ = false;
  }
}

void* MixMic::entry(void* self) {
  static_cast<MixMic*>(self)->run();
  return NULL;
}

// "NBTMIXM <rate>\n" to each client not answered yet ("0" when it does not
// record).
void MixMic::answer_locked(int rate) {
  char reply[32];
  const int length = snprintf(reply, sizeof(reply), "NBTMIXM %d\n", rate > 0 ? rate : 0);
  for (int i = 0; i < kClients; ++i) {
    if (fds_[i] < 0 || answered_[i]) continue;
    answered_[i] = true;
    if (send(fds_[i], reply, static_cast<size_t>(length), MSG_NOSIGNAL | MSG_DONTWAIT) != length) {
      broken_[i] = true;
    }
  }
}

void MixMic::send_locked(const uint8_t* record, size_t size) {
  for (int i = 0; i < kClients; ++i) {
    if (fds_[i] < 0 || !answered_[i] || broken_[i]) continue;
    const ssize_t n = send(fds_[i], record, size, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n == static_cast<ssize_t>(size)) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
      continue;  // late: skipped
    broken_[i] = true;
  }
}

// Records while a client is there, then closes the microphone.
void MixMic::run() {
  char endpoint[32];
  endpoint_from("NBT_MIC_EP", kMicEndpoint, endpoint, sizeof(endpoint));
  A2iInput mic;
  const A2iFormat format = {1, kMixMicRate, kMicBufferBytes, kMicBuffers, 0, kMicTimeoutMs};
  const bool open = endpoint[0] && mic.open(endpoint, format, kMicCookies,
                                            sizeof(kMicCookies) / sizeof(kMicCookies[0]));
  pthread_mutex_lock(&mutex_);
  rate_ = open ? kMixMicRate : -1;
  answer_locked(rate_);
  pthread_mutex_unlock(&mutex_);
  if (open) log_info("mixer: microphone on (%s)", endpoint);
  unsigned buffers = 0;
  while (open) {
    pthread_mutex_lock(&mutex_);
    bool anyone = false;
    for (int i = 0; i < kClients; ++i) anyone = anyone || fds_[i] >= 0;
    if (!anyone || stop_) live_ = false;  // the next client starts another recording
    const bool go_on = live_;
    pthread_mutex_unlock(&mutex_);
    if (!go_on) break;
    const uint8_t* data = NULL;
    const int bytes = mic.read(&data);
    if (bytes < 0) {
      log_info("mixer: the microphone failed");
      break;
    }
    if (bytes == 0) continue;
    ++buffers;
    uint8_t record[4 + kMixRecordMax];
    const size_t size = static_cast<size_t>(bytes > kMixRecordMax ? kMixRecordMax : bytes) &
                        ~static_cast<size_t>(1);
    record[0] = 'M';
    record[1] = 0;
    record[2] = static_cast<uint8_t>(size);
    record[3] = static_cast<uint8_t>(size >> 8);
    memcpy(record + 4, data, size);
    pthread_mutex_lock(&mutex_);
    send_locked(record, 4 + size);
    pthread_mutex_unlock(&mutex_);
  }
  pthread_mutex_lock(&mutex_);
  live_ = false;
  for (int i = 0; i < kClients; ++i) {  // without a microphone: done with them
    if (fds_[i] >= 0 && answered_[i]) broken_[i] = true;
  }
  pthread_mutex_unlock(&mutex_);
  mic.close();
  if (open) log_info("mixer: microphone off (%u buffers)", buffers);
}

}  // namespace app
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
// The mixer's voice (nbt/app/audio_mix.hpp): applications' prompts on the
// head unit's navigation prompter or in the mix, and the car's microphone for
// NBT Manager's hosts. Part of `nbt-runner --mixer` only (module/module.mk).
#ifndef NBT_SRC_AUDIO_VOICE_HPP
#define NBT_SRC_AUDIO_VOICE_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "nbt/app/audio_a2i.hpp"

namespace nbt {
namespace app {

// Linear interpolation from one rate to another, one sample in at a time.
class Resampler {
 public:
  enum { kMaxOut = 8 };  // 6 from 8000 Hz to 48000 Hz
  Resampler() : step_(65536), phase_(0), prev_(0), primed_(false) {}
  void reset(uint32_t in_rate, uint32_t out_rate);
  // The output samples `sample` completes, into `out` (kMaxOut at most).
  int feed(int32_t sample, int16_t* out);

 private:
  uint32_t step_;   // input samples per output sample, 16.16
  uint32_t phase_;  // the next output's place after prev_, 16.16
  int32_t prev_;
  bool primed_;
};

// Prompts ("NBTMIXP"): each one on the navigation prompter (its A2I input
// with the audio focus of eSRC_NAV_AUTO, as iDrive's own navigation speaks),
// else in the mix; everything else in the mix is lowered meanwhile. The
// serving loop feeds it, the render thread takes the gain and what plays in
// the mix, its own thread drives the prompter.
class MixPrompter {
 public:
  MixPrompter();
  ~MixPrompter();

  // Its thread, at the first prompt client. False when it cannot run.
  bool start();
  void stop();

  // The serving loop: a prompt in `rate` Hz with `channels` (1 or 2), its
  // S16LE frames (any alignment), and the end of its audio.
  void begin(uint32_t rate, int channels);
  void push(const uint8_t* pcm, size_t bytes);
  void end();
  // A prompt plays in the mix: the output must be open and its connection
  // wanted.
  bool in_mix() const;
  // What the prompt clients are told, oldest first: a prompt's outcome
  // ('D', kMixPrompt*) or the navigation focus ('F', kMixFocus*). False when
  // nothing waits.
  bool take_event(char* type, int* value);

  // The render thread: for `frames` frames (kMixFragFrames at most), the
  // prompt's sample that plays in the mix and the gain of everything else
  // (16.16). False when there is neither (gain 1, no voice).
  bool render(int32_t* voice, int32_t* gain, int frames);

 private:
  MixPrompter(const MixPrompter&);
  MixPrompter& operator=(const MixPrompter&);

  static void* entry(void* self);
  void run();
  int play_one();
  bool open_endpoint();
  bool play_on_endpoint();
  void release_focus(unsigned number);
  int play_in_mix();
  bool write_silence();
  int take(int16_t* out, int count);
  bool ended_locked(uint64_t now) const;
  void finish(int outcome);
  void note_focus(int focus);
  void push_event_locked(char type, int value);

  mutable pthread_mutex_t mutex_;
  pthread_cond_t wake_;
  pthread_t thread_;
  bool running_;
  volatile bool stop_;
  // Under mutex_.
  int16_t* ring_;  // mono at the mixer's rate
  size_t head_, used_;
  Resampler in_;  // the client's format to the ring's
  int in_channels_;
  bool pending_, active_, ended_, mix_;
  uint64_t last_audio_ms_, taken_ms_;
  int32_t gain_;
  enum { kEvents = 32 };
  uint16_t events_[kEvents];  // type << 8 | value
  unsigned event_head_, event_count_;
  // The prompter thread's.
  A2iOutput out_;
  Resampler to_endpoint_;
  int16_t carry_[Resampler::kMaxOut];
  int carry_count_, carry_at_;
  char endpoint_[32];
  char audioconn_[128];
  uint32_t source_, sink_;
  int rate_;  // the endpoint's, once it opened (0: not yet)
  uint32_t cookie_;
  uint64_t backoff_until_;
  unsigned prompts_;
};

// The microphone ("NBTMIXM"): recorded while at least one client is there,
// each recorded buffer sent to every client.
class MixMic {
 public:
  MixMic();
  ~MixMic();
  // The serving loop: a client greeted. It gets the answer and the samples
  // from now on. False when there is no room.
  bool add(int fd);
  // The serving loop, before it closes `fd`.
  void remove(int fd);
  // Clients whose stream broke (a record sent in part): the serving loop
  // drops them. -1 when none.
  int take_broken();
  void stop();

 private:
  MixMic(const MixMic&);
  MixMic& operator=(const MixMic&);

  enum { kClients = 4 };
  static void* entry(void* self);
  void run();
  void answer_locked(int rate);
  void send_locked(const uint8_t* record, size_t size);

  pthread_mutex_t mutex_;
  pthread_t thread_;
  bool live_;      // records, or is about to (under mutex_)
  bool joinable_;  // a thread not joined yet (the serving loop's)
  bool stop_;      // under mutex_
  int fds_[kClients];
  bool answered_[kClients];
  bool broken_[kClients];
  int rate_;  // answered so far: 0 not yet, -1 failed
};

}  // namespace app
}  // namespace nbt

#endif

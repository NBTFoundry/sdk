// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_ASOUND_QUEUE_HPP
#define NBT_ASOUND_QUEUE_HPP

/* The parts of nbt-asound.so (asound_front.cpp) that need no output, for its
 * test: the queue between the program's writes and the output's render, the
 * linear rate conversion, and when the audio connection is wanted. */

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace asound {

/* A sample above this level (about -54 dBFS) is sound; below, silence. */
const int kAudible = 64;
/* The audio connection is let go this long after the last sound. */
const unsigned kQuietMs = 10000;

/* Whether the audio connection is wanted: from the first sound until
 * kQuietMs after the last one. */
class QuietRoute {
 public:
  QuietRoute() : wanted_(false), last_sound_ms_(0) {}
  /* `audible`: the samples just written held sound. True when the wish
   * changed; wanted() then says which way. */
  bool update(bool audible, uint64_t now_ms);
  bool wanted() const { return wanted_; }

 private:
  bool wanted_;
  uint64_t last_sound_ms_;
};

/* Whether 16-bit little-endian samples hold sound (any alignment). */
bool audible(const uint8_t* samples, size_t bytes);

/* Program frames (16-bit, 1 or 2 voices, at `in_rate`) into the output's
 * stereo frames at `out_rate`, by linear interpolation; the same rate copies.
 * The program writes bytes, the output pulls frames. */
class FrameQueue {
 public:
  FrameQueue();
  ~FrameQueue();
  /* An empty queue of `bytes` for frames of `voices` voices at `in_rate`,
   * played at `out_rate`. False when it cannot be had. */
  bool reset(size_t bytes, int voices, int in_rate, int out_rate);
  void clear();
  /* Copies as many of `size` bytes as fit, whole frames only. */
  size_t put(const uint8_t* data, size_t size);
  /* Fills `frames` stereo frames; what the queue lacks is silence. The
   * frames filled from the queue. */
  int take(int16_t* out_lr, int frames);
  size_t used() const { return used_; }
  size_t capacity() const { return cap_; }
  size_t room() const { return cap_ - used_; }
  size_t frame_bytes() const { return frame_; }

 private:
  FrameQueue(const FrameQueue&);
  FrameQueue& operator=(const FrameQueue&);
  bool pop(int16_t lr[2]);

  uint8_t* ring_;
  size_t cap_, head_, used_, frame_;
  int voices_;
  uint32_t step_; /* program frames per output frame, 16.16 */
  uint32_t pos_;  /* between cur_ and next_, 16.16 */
  int16_t cur_[2], next_[2];
  bool primed_;
};

}  // namespace asound
}  // namespace nbt

#endif

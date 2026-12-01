// SPDX-License-Identifier: MPL-2.0
#include "asound_queue.hpp"

#include <stdlib.h>
#include <string.h>

namespace nbt {
namespace asound {

bool QuietRoute::update(bool sound, uint64_t now_ms) {
  if (sound) {
    last_sound_ms_ = now_ms;
    if (wanted_) return false;
    wanted_ = true;
    return true;
  }
  if (!wanted_ || now_ms - last_sound_ms_ < kQuietMs) return false;
  wanted_ = false;
  return true;
}

bool audible(const uint8_t* samples, size_t bytes) {
  for (size_t i = 0; i + 1 < bytes; i += 2) {
    const int v = static_cast<int16_t>(static_cast<uint16_t>(samples[i] | (samples[i + 1] << 8)));
    if (v > kAudible || v < -kAudible) return true;
  }
  return false;
}

FrameQueue::FrameQueue()
    : ring_(NULL),
      cap_(0),
      head_(0),
      used_(0),
      frame_(4),
      voices_(2),
      step_(1u << 16),
      pos_(0),
      primed_(false) {
  cur_[0] = cur_[1] = next_[0] = next_[1] = 0;
}

FrameQueue::~FrameQueue() {
  free(ring_);
}

bool FrameQueue::reset(size_t bytes, int voices, int in_rate, int out_rate) {
  if ((voices != 1 && voices != 2) || in_rate <= 0 || out_rate <= 0) return false;
  frame_ = static_cast<size_t>(voices) * 2u;
  bytes -= bytes % frame_;
  if (!bytes) return false;
  if (bytes != cap_) {
    uint8_t* ring = static_cast<uint8_t*>(realloc(ring_, bytes));
    if (!ring) return false;
    ring_ = ring;
    cap_ = bytes;
  }
  voices_ = voices;
  step_ = static_cast<uint32_t>((static_cast<uint64_t>(in_rate) << 16) /
                                static_cast<uint64_t>(out_rate));
  if (!step_) step_ = 1;
  clear();
  return true;
}

void FrameQueue::clear() {
  head_ = used_ = 0;
  pos_ = 0;
  primed_ = false;
}

size_t FrameQueue::put(const uint8_t* data, size_t size) {
  size_t n = size < room() ? size : room();
  n -= n % frame_;
  size_t tail = (head_ + used_) % (cap_ ? cap_ : 1);
  for (size_t done = 0; done < n;) {
    const size_t chunk = n - done < cap_ - tail ? n - done : cap_ - tail;
    memcpy(ring_ + tail, data + done, chunk);
    done += chunk;
    tail = (tail + chunk) % cap_;
  }
  used_ += n;
  return n;
}

bool FrameQueue::pop(int16_t lr[2]) {
  if (used_ < frame_) return false;
  uint8_t bytes[4];
  for (size_t i = 0; i < frame_; ++i) bytes[i] = ring_[(head_ + i) % cap_];
  head_ = (head_ + frame_) % cap_;
  used_ -= frame_;
  /* Little-endian bytes, assembled: the car faults on unaligned 16-bit loads. */
  lr[0] = static_cast<int16_t>(static_cast<uint16_t>(bytes[0] | (bytes[1] << 8)));
  lr[1] = voices_ == 2 ? static_cast<int16_t>(static_cast<uint16_t>(bytes[2] | (bytes[3] << 8)))
                       : lr[0];
  return true;
}

int FrameQueue::take(int16_t* out_lr, int frames) {
  int got = 0;
  int i = 0;
  if (step_ == (1u << 16)) {
    for (; i < frames && pop(out_lr + 2 * i); ++i) ++got;
  } else {
    for (; i < frames; ++i) {
      if (!primed_) {
        if (!pop(cur_)) break;
        if (!pop(next_)) {
          next_[0] = cur_[0];
          next_[1] = cur_[1];
        }
        primed_ = true;
        pos_ = 0;
      }
      for (int c = 0; c < 2; ++c) {
        const int32_t a = cur_[c], b = next_[c];
        out_lr[2 * i + c] = static_cast<int16_t>(
            a + static_cast<int32_t>(((b - a) * static_cast<int64_t>(pos_)) >> 16));
      }
      ++got;
      pos_ += step_;
      while (pos_ >= (1u << 16) && primed_) {
        pos_ -= 1u << 16;
        cur_[0] = next_[0];
        cur_[1] = next_[1];
        if (!pop(next_)) primed_ = false; /* the queue ran dry: start afresh */
      }
    }
  }
  if (i < frames) memset(out_lr + 2 * i, 0, static_cast<size_t>(frames - i) * 4u);
  return got;
}

}  // namespace asound
}  // namespace nbt

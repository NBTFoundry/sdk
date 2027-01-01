// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_KD_TIMES_HPP
#define NBT_APP_SRC_VIDEO_KD_TIMES_HPP

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace nbt {
namespace app {

// Where a picture's time goes on its way through GLES, said only when pictures are late: on an
// NBT_L15184A games reached 5 a second with an emulator that needed 2 ms
// (https://github.com/NBTFoundry/manager/issues/21).
class KdTimes {
 public:
  enum Step { kConvert, kUpload, kDraw, kSwap, kSteps };

  explicit KdTimes(unsigned every_ms = 10000) : every_ms_(every_ms) { clear(0); }
  void every(unsigned ms) { every_ms_ = ms; }

  // One picture: its start and the end of each step, in microseconds. True: `line` is due.
  bool add(const uint64_t (&at)[kSteps + 1], char* line, size_t size) {
    const uint64_t whole = at[kSteps] - at[0];
    if (!frames_) since_ = at[0];
    ++frames_;
    for (int i = 0; i < kSteps; ++i) sum_[i] += at[i + 1] - at[i];
    if (whole >= worst_) {
      worst_ = whole;
      for (int i = 0; i < kSteps; ++i) worst_of_[i] = at[i + 1] - at[i];
    }
    const uint64_t time = at[kSteps] - since_;
    if (time < every_ms_ * uint64_t(1000)) return false;
    const uint64_t each = (sum_[0] + sum_[1] + sum_[2] + sum_[3]) / frames_;
    const bool late = each > kLateUs;
    if (late) {
      snprintf(line, size,
               "%u pictures in %u s, %u ms each: converting %u, uploading %u, drawing %u, "
               "swapping %u; slowest %u ms (%u, %u, %u, %u)",
               frames_, static_cast<unsigned>((time + 500000) / 1000000), ms(each), ms(sum_[kConvert] / frames_),
               ms(sum_[kUpload] / frames_), ms(sum_[kDraw] / frames_), ms(sum_[kSwap] / frames_),
               ms(worst_), ms(worst_of_[0]), ms(worst_of_[1]), ms(worst_of_[2]), ms(worst_of_[3]));
    }
    clear(at[kSteps]);
    return late;
  }

 private:
  static const uint64_t kLateUs = 20000;  // a picture of 60 a second waits up to 17 ms for its turn
  static unsigned ms(uint64_t us) { return static_cast<unsigned>((us + 500) / 1000); }
  void clear(uint64_t now) {
    since_ = now;
    frames_ = 0;
    worst_ = 0;
    memset(sum_, 0, sizeof(sum_));
    memset(worst_of_, 0, sizeof(worst_of_));
  }

  unsigned every_ms_, frames_;
  uint64_t since_, worst_, sum_[kSteps], worst_of_[kSteps];
};

}  // namespace app
}  // namespace nbt
#endif

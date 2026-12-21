// SPDX-License-Identifier: MPL-2.0
// Whether a stream fits the head unit's memory (nbt/app/video_decoder.hpp).
#include <stdlib.h>
#include <sys/stat.h>

#include "nbt/app/video_decoder.hpp"
#include "nbt/app/projection.hpp"

namespace nbt {
namespace app {

uint64_t video_memory_needed(const VideoStream& stream) {
  if (stream.width <= 0 || stream.height <= 0) return 0;
  // A 4:2:0 picture, kVideoPictures of them (the reference pictures, the
  // one decoded and the one shown), and room for the rest of the process.
  const uint64_t picture = static_cast<uint64_t>(stream.width) * stream.height * 3 / 2;
  return picture * kVideoPictures + (16ull << 20);
}

int64_t video_free_memory() {
  // Tests: NBT_VIDEO_FREE_MB. On QNX the size of /proc is the free memory;
  // a desktop's is 0, so unknown.
  const char* test = getenv("NBT_VIDEO_FREE_MB");
  if (test && *test) return static_cast<int64_t>(strtoll(test, NULL, 10)) << 20;
#ifdef __QNX__
  struct stat st;
  if (stat("/proc", &st) == 0 && st.st_size > 0) return static_cast<int64_t>(st.st_size);
#endif
  return -1;
}

bool video_fits(const VideoStream& stream) {
  if (stream.width <= 0 || stream.height <= 0 || stream.width > kVideoMaxWidth ||
      stream.height > kVideoMaxHeight)
    return false;
  if (stream.width > projection.max_width || stream.height > projection.max_height ||
      stream.fps > projection.max_fps)
    return false;
  const int64_t free = video_free_memory();
  return free < 0 || static_cast<uint64_t>(free) >= video_memory_needed(stream);
}

}  // namespace app
}  // namespace nbt

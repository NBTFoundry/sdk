// SPDX-License-Identifier: MPL-2.0
#include "video_h264.hpp"

#include <string.h>

namespace nbt {
namespace app {
namespace {

/* The offset just past the next start code at or after `from`, or `size`. */
size_t after_start_code(const uint8_t* p, size_t size, size_t from) {
  for (size_t i = from; i + 3 <= size;) {
    if (p[i + 2] > 1) {
      i += 3; /* no start code ends at i+2 or before */
    } else if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
      return i + 3;
    } else {
      ++i;
    }
  }
  return size;
}

}  // namespace

bool h264_next_nal(const uint8_t* au, size_t size, size_t* at, H264Nal* nal) {
  if (!au || !at || !nal) return false;
  const size_t begin = after_start_code(au, size, *at);
  if (begin >= size) return false;
  size_t end = after_start_code(au, size, begin);
  size_t next = end;
  if (end < size || (end == size && size >= 3 && au[size - 3] == 0 && au[size - 2] == 0 &&
                     au[size - 1] == 1)) {
    end -= 3; /* back to the next start code */
    while (end > begin && au[end - 1] == 0) --end; /* its leading zero byte(s) */
  }
  nal->data = au + begin;
  nal->size = end - begin;
  nal->type = au[begin] & 0x1F;
  *at = next == size ? size : next - 3;
  return nal->size > 0;
}

H264Unit h264_classify(const uint8_t* au, size_t size) {
  H264Unit unit = {false, false, false};
  bool sps = false, pps = false;
  size_t at = 0;
  H264Nal nal;
  /* A slice's start is enough: its data may be most of the unit, and holds
   * no other unit's start before the next picture's. */
  while (!unit.slice) {
    const size_t begin = after_start_code(au, size, at);
    if (!au || begin >= size) break;
    const int type = au[begin] & 0x1F;
    if (type == kNalSlice || type == kNalIdr) {
      unit.slice = true;
      unit.idr = type == kNalIdr;
      break;
    }
    if (!h264_next_nal(au, size, &at, &nal)) break;
    sps = sps || nal.type == kNalSps;
    pps = pps || nal.type == kNalPps;
  }
  unit.sets = sps && pps;
  return unit;
}

size_t h264_parameter_sets(const uint8_t* au, size_t size, uint8_t* out, size_t capacity) {
  size_t used = 0, at = 0;
  bool sps = false, pps = false;
  H264Nal nal;
  static const uint8_t kStart[4] = {0, 0, 0, 1};
  while (h264_next_nal(au, size, &at, &nal)) {
    if (nal.type == kNalSlice || nal.type == kNalIdr) break;
    if (nal.type != kNalSps && nal.type != kNalPps) continue;
    if (used + 4 + nal.size > capacity) return 0;
    memcpy(out + used, kStart, 4);
    memcpy(out + used + 4, nal.data, nal.size);
    used += 4 + nal.size;
    sps = sps || nal.type == kNalSps;
    pps = pps || nal.type == kNalPps;
  }
  return sps && pps ? used : 0;
}

}  // namespace app
}  // namespace nbt

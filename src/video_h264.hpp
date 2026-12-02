// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_H264_HPP
#define NBT_APP_SRC_VIDEO_H264_HPP

/* What the decoder needs to know of an H.264 access unit (Annex B: NAL units
 * after 00 00 01 or 00 00 00 01 start codes), without decoding it. Pure. */

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

enum {
  kNalSlice = 1,
  kNalIdr = 5,
  kNalSps = 7,
  kNalPps = 8,
};

/* One NAL unit: its payload (header byte first) and its type. */
struct H264Nal {
  const uint8_t* data;
  size_t size;
  int type;
};

/* NAL units in order: `*at` starts at 0; false after the last. */
bool h264_next_nal(const uint8_t* au, size_t size, size_t* at, H264Nal* nal);

struct H264Unit {
  bool slice;   /* holds a picture */
  bool idr;     /* an IDR picture: decodable on its own */
  bool sets;    /* holds a sequence and a picture parameter set */
};

/* Reads the NAL headers up to the first slice (its data is not scanned). */
H264Unit h264_classify(const uint8_t* au, size_t size);

/* The SPS and PPS units of `au`, each after a 4-byte start code, into `out`.
 * Their size, or 0 when `au` has not both or they do not fit. */
size_t h264_parameter_sets(const uint8_t* au, size_t size, uint8_t* out, size_t capacity);

}  // namespace app
}  // namespace nbt

#endif

// SPDX-License-Identifier: MPL-2.0
#include "nbt/frontend/pixel_convert.hpp"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

namespace nbt {
namespace frontend {

void rgb1555_to_565(const uint16_t* in, uint16_t* out, size_t count) {
  size_t i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
  const uint16x8_t high = vdupq_n_u16(0x7fe0), bit = vdupq_n_u16(0x0020);
  const uint16x8_t blue = vdupq_n_u16(0x001f);
  for (; i + 8 <= count; i += 8) {
    const uint16x8_t v = vld1q_u16(in + i);
    const uint16x8_t wide =
        vorrq_u16(vshlq_n_u16(vandq_u16(v, high), 1), vandq_u16(vshrq_n_u16(v, 4), bit));
    vst1q_u16(out + i, vorrq_u16(wide, vandq_u16(v, blue)));
  }
#endif
  for (; i < count; ++i) {
    const unsigned v = in[i];
    out[i] = static_cast<uint16_t>((v & 0x7fe0u) << 1 | ((v >> 4) & 0x20u) | (v & 0x1fu));
  }
}

}  // namespace frontend
}  // namespace nbt

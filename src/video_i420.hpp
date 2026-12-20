// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "codec_api.h"
/* I420 to XRGB8888, BT.601 limited range, as a CPU presentation converts. */
inline void to_xrgb(const SBufferInfo& info, uint8_t* const planes[3], uint32_t* out) {
  const int w = info.UsrData.sSystemBuffer.iWidth, h = info.UsrData.sSystemBuffer.iHeight;
  const int ys = info.UsrData.sSystemBuffer.iStride[0], cs = info.UsrData.sSystemBuffer.iStride[1];
  for (int y = 0; y < h; ++y) {
    const uint8_t* yr = planes[0] + y * ys;
    const uint8_t* ur = planes[1] + (y / 2) * cs;
    const uint8_t* vr = planes[2] + (y / 2) * cs;
    uint32_t* o = out + y * w;
    for (int x = 0; x < w; ++x) {
      const int c = 298 * (yr[x] - 16), d = ur[x / 2] - 128, e = vr[x / 2] - 128;
      int r = (c + 409 * e + 128) >> 8, g = (c - 100 * d - 208 * e + 128) >> 8,
          b = (c + 516 * d + 128) >> 8;
      r = r < 0 ? 0 : r > 255 ? 255 : r;
      g = g < 0 ? 0 : g > 255 ? 255 : g;
      b = b < 0 ? 0 : b > 255 ? 255 : b;
      o[x] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) |
             static_cast<uint32_t>(b);
    }
  }
}

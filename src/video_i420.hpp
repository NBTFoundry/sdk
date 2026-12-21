// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "codec_api.h"
inline uint32_t video_rgb_bias(int c, int red, int green, int blue) {
  int r = (c + red) >> 8, g = (c + green) >> 8, b = (c + blue) >> 8;
  r = r < 0 ? 0 : r > 255 ? 255 : r;
  g = g < 0 ? 0 : g > 255 ? 255 : g;
  b = b < 0 ? 0 : b > 255 ? 255 : b;
  return 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) |
         static_cast<uint32_t>(b);
}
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
      o[x] = video_rgb_bias(c, 409 * e + 128, 128 - 100 * d - 208 * e, 516 * d + 128);
    }
  }
}

// One chroma pair covers four pixels. Convert directly from GPU readback.
inline void nv12_to_xrgb(const uint8_t* y, const uint8_t* uv, uint32_t* dst, unsigned w,
                         unsigned h) {
  for (unsigned row = 0; row < h; row += 2) {
    for (unsigned x = 0; x < w; x += 2) {
      int d = uv[x] - 128, e = uv[x + 1] - 128;
      int red = 409 * e + 128, green = 128 - 100 * d - 208 * e, blue = 516 * d + 128;
      for (unsigned j = 0; j < 2; ++j) {
        unsigned i = x + j * w;
        dst[i] = video_rgb_bias(298 * (y[i] - 16), red, green, blue);
        dst[i + 1] = video_rgb_bias(298 * (y[i + 1] - 16), red, green, blue);
      }
    }
    y += 2 * w;
    uv += w;
    dst += 2 * w;
  }
}

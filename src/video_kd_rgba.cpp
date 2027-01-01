// SPDX-License-Identifier: MPL-2.0
// kd::blit does this for any pair of formats, a call and some hundred cycles a pixel: an
// NBT_L15184A converted a full picture in 147 ms (NBTFoundry/manager#21).
#include "video_kd_rgba.hpp"

#include <string.h>

#if defined(__i386__) || defined(__x86_64__)
#include <cpuid.h>
#include <emmintrin.h>
#define NBT_RGBA_SSE2 1
#endif

namespace nbt {
namespace app {
namespace {

inline uint32_t from_xrgb(uint32_t v) {
  return 0xff000000u | (v & 0xff00u) | (v >> 16 & 0xffu) | (v & 0xffu) << 16;
}

// Components of 5 and 6 bits as kd::blit's: v * 255 / 31 and v * 255 / 63, exactly.
inline uint32_t from_565(uint32_t v) {
  return 0xff000000u | ((v & 31u) * 1053u >> 7) << 16 | (((v >> 5 & 63u) * 259u + 3u) >> 6) << 8 |
         (v >> 11) * 1053u >> 7;
}

void plain_row(uint32_t* out, const unsigned char* in, kd::Source source, int from, int w) {
  for (int x = from; x < w; ++x) {
    if (source == kd::kXrgb8888) {
      uint32_t v;
      memcpy(&v, in + x * 4, 4);
      out[x] = from_xrgb(v);
    } else {
      uint16_t v;
      memcpy(&v, in + x * 2, 2);
      out[x] = from_565(v);
    }
  }
}

#ifdef NBT_RGBA_SSE2
bool sse2() {
  unsigned a = 0, b = 0, c = 0, d = 0;
  return __get_cpuid(1, &a, &b, &c, &d) && (d >> 26 & 1u);
}

// The pixels done. A thread of QNX's may start with a stack SSE cannot use as it is.
__attribute__((target("sse2"), force_align_arg_pointer, noinline)) int sse2_row(
    uint32_t* out, const unsigned char* in, kd::Source source, int w) {
  const __m128i opaque = _mm_set1_epi32(static_cast<int>(0xff000000u));
  int x = 0;
  if (source == kd::kXrgb8888) {
    const __m128i green = _mm_set1_epi32(0xff00), low = _mm_set1_epi32(0xff);
    for (; x + 4 <= w; x += 4) {
      const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + x * 4));
      const __m128i red = _mm_and_si128(_mm_srli_epi32(v, 16), low);
      const __m128i blue = _mm_slli_epi32(_mm_and_si128(v, low), 16);
      const __m128i rgba = _mm_or_si128(_mm_or_si128(red, blue),
                                        _mm_or_si128(_mm_and_si128(v, green), opaque));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), rgba);
    }
    return x;
  }
  const __m128i five = _mm_set1_epi16(31), six = _mm_set1_epi16(63), by31 = _mm_set1_epi16(1053),
                by63 = _mm_set1_epi16(259), three = _mm_set1_epi16(3),
                alpha = _mm_set1_epi16(static_cast<short>(0xff00));
  for (; x + 8 <= w; x += 8) {
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + x * 2));
    const __m128i red = _mm_srli_epi16(_mm_mullo_epi16(_mm_srli_epi16(v, 11), by31), 7);
    const __m128i green = _mm_srli_epi16(
        _mm_add_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(v, 5), six), by63), three), 6);
    const __m128i blue = _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(v, five), by31), 7);
    const __m128i rg = _mm_or_si128(red, _mm_slli_epi16(green, 8)), ba = _mm_or_si128(blue, alpha);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), _mm_unpacklo_epi16(rg, ba));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x + 4), _mm_unpackhi_epi16(rg, ba));
  }
  return x;
}
#endif

}  // namespace

void to_rgba(uint32_t* out, const void* pixels, kd::Source source, int w, int h, size_t pitch) {
  const unsigned char* in = static_cast<const unsigned char*>(pixels);
#ifdef NBT_RGBA_SSE2
  static const bool fast = sse2();
#endif
  for (int y = 0; y < h; ++y, in += pitch, out += w) {
    int done = 0;
#ifdef NBT_RGBA_SSE2
    if (fast) done = sse2_row(out, in, source, w);
#endif
    plain_row(out, in, source, done, w);
  }
}

}  // namespace app
}  // namespace nbt

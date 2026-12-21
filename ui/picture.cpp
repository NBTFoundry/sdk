// SPDX-License-Identifier: MPL-2.0
/* A picture drawn by the CPU with the kit's pages over it (nbt/ui/picture.hpp).
 * The original NBT's Atom pays every pixel: no call or branch per pixel
 * beyond the copy, rows that repeat a source row copied whole, the black
 * around the picture left to the display where it can be. */
#include "nbt/ui/picture.hpp"

#include <string.h>

namespace nbt {
namespace ui {
namespace {

/* The source index a target pixel `k` of `count` takes, of `extent`: the
 * one under its centre. */
inline int32_t nearest(int64_t k, int64_t count, int64_t extent) {
  return static_cast<int32_t>(((2 * k + 1) * extent) / (2 * count));
}

inline uint32_t from_565(uint32_t v) {
  const uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
  return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

inline uint16_t to_565(uint32_t v) {
  return static_cast<uint16_t>((v >> 8 & 0xf800u) | (v >> 5 & 0x07e0u) | (v >> 3 & 0x001fu));
}

/* `over` at `a` (1 to 254) over `under`, each component rounded as
 * (t + (t >> 8)) >> 8 of t = over * a + under * (255 - a) + 128: red and
 * blue side by side in one multiply, green in another. */
inline uint32_t mix(uint32_t over, uint32_t under, uint32_t a) {
  const uint32_t na = 255u - a;
  uint32_t rb = (over & 0xff00ffu) * a + (under & 0xff00ffu) * na + 0x800080u;
  rb = ((rb + ((rb >> 8) & 0xff00ffu)) >> 8) & 0xff00ffu;
  uint32_t g = (over & 0xff00u) * a + (under & 0xff00u) * na + 0x8000u;
  g = ((g + ((g >> 8) & 0xff00u)) >> 8) & 0xff00u;
  return 0xff000000u | rb | g;
}

template <typename Pixel>
void gather(const unsigned char* line, const int32_t* across, int x0, int x1, Pixel* row) {
  for (int i = x0; i < x1; ++i) {
    Pixel v;
    memcpy(&v, line + across[i], sizeof(v));
    row[i] = v;
  }
}

template <typename Pixel>
void blend_rows(const Frame& over, size_t x0, size_t y0, size_t x1, size_t y1, Canvas& canvas) {
  for (size_t y = y0; y < y1; ++y) {
    const uint32_t* top = reinterpret_cast<const uint32_t*>(over.pixels + y * over.stride);
    Pixel* row =
        reinterpret_cast<Pixel*>(canvas.pixels + (y - canvas.y) * canvas.stride) - canvas.x;
    for (size_t x = x0; x < x1; ++x) {
      const uint32_t v = top[x], a = v >> 24;
      if (!a) continue;
      if (sizeof(Pixel) == 4) {
        row[x] = static_cast<Pixel>(a == 255u ? v : mix(v, static_cast<uint32_t>(row[x]), a));
      } else {
        const uint32_t under = from_565(static_cast<uint32_t>(row[x]));
        row[x] = static_cast<Pixel>(to_565(a == 255u ? v : mix(v, under, a)));
      }
    }
  }
}

}  // namespace

Picture picture(const void* pixels, int width, int height, size_t pitch, app::PixelLayout layout) {
  Picture p;
  memset(&p, 0, sizeof(p));
  p.pixels = pixels;
  p.width = width;
  p.height = height;
  p.pitch = pitch;
  p.layout = layout;
  return p;
}

bool whole_place(int window_w, int window_h, int width, int height, int* x, int* y, int* w, int* h) {
  if (width <= 0 || height <= 0 || width > window_w || height > window_h) return false;
  const int k = window_w / width < window_h / height ? window_w / width : window_h / height;
  *w = width * k;
  *h = height * k;
  *x = (window_w - *w) / 2;
  *y = (window_h - *h) / 2;
  return true;
}

bool place(const Picture& picture, int window_w, int window_h, Picture* out) {
  *out = picture;
  const size_t bpp = picture.layout == app::kPixelsRgb565 ? 2 : 4;
  if (!picture.pixels || picture.width <= 0 || picture.height <= 0 ||
      picture.pitch < static_cast<size_t>(picture.width) * bpp) {
    return false;
  }
  out->rotation &= 3u;
  if (picture.w <= 0 || picture.h <= 0) {
    const bool side = out->rotation & 1u;
    if (!whole_place(window_w, window_h, side ? picture.height : picture.width,
                     side ? picture.width : picture.height, &out->x, &out->y, &out->w, &out->h)) {
      return false;
    }
  }
  return out->x < window_w && out->y < window_h && out->x + out->w > 0 && out->y + out->h > 0;
}

Area centred(int window_w, int window_h, const Area& bounds) {
  Area all = {0, 0, static_cast<size_t>(window_w), static_cast<size_t>(window_h)};
  const size_t w = all.width, h = all.height;
  if (bounds.empty() || bounds.x >= w || bounds.y >= h) return all;
  const size_t right = bounds.x + bounds.width < w ? w - bounds.x - bounds.width : 0;
  const size_t bottom = bounds.y + bounds.height < h ? h - bounds.y - bounds.height : 0;
  const size_t mx = bounds.x < right ? bounds.x : right, my = bounds.y < bottom ? bounds.y : bottom;
  Area c = {mx, my, w - 2 * mx, h - 2 * my};
  // Half the window or less both ways: present_pixels() would scale it up.
  if (2 * c.width <= w && 2 * c.height <= h) return all;
  return c;
}

void draw_picture(const Picture& p, Canvas& canvas, int32_t* offsets) {
  const int bpp = p.layout == app::kPixelsRgb565 ? 2 : 4;
  const size_t row_bytes = static_cast<size_t>(canvas.width) * static_cast<size_t>(bpp);
  // The picture's rectangle in the canvas, clipped to it.
  const int px = p.x - canvas.x, py = p.y - canvas.y;
  const int x0 = px > 0 ? px : 0, y0 = py > 0 ? py : 0;
  const int x1 = px + p.w < canvas.width ? px + p.w : canvas.width;
  const int y1 = py + p.h < canvas.height ? py + p.h : canvas.height;
  // Each canvas column's and row's share of the source offset: the picture
  // upright, or on its side (a column then runs along a source row).
  int32_t* across = offsets;
  int32_t* down = offsets + canvas.width;
  const bool side = p.rotation & 1u;
  const int along_x = side ? p.height : p.width, along_y = side ? p.width : p.height;
  for (int i = x0; i < x1; ++i) {
    int32_t n = nearest(i - px, p.w, along_x);
    if (p.rotation == 2 || p.rotation == 3) n = along_x - 1 - n;
    across[i] = side ? static_cast<int32_t>(n * static_cast<int64_t>(p.pitch)) : n * bpp;
  }
  for (int j = y0; j < y1; ++j) {
    int32_t n = nearest(j - py, p.h, along_y);
    if (p.rotation == 1 || p.rotation == 2) n = along_y - 1 - n;
    down[j] = side ? n * bpp : static_cast<int32_t>(n * static_cast<int64_t>(p.pitch));
  }
  // Upright and unscaled across: each row a copy of a source row's part.
  const bool straight = !side && p.rotation == 0 && p.w == p.width;
  const unsigned char* in = static_cast<const unsigned char*>(p.pixels);
  const size_t left = static_cast<size_t>(x0) * bpp;
  const size_t inside = x1 > x0 ? static_cast<size_t>(x1 - x0) * bpp : 0;
  for (int j = 0; j < canvas.height; ++j) {
    unsigned char* row = canvas.pixels + static_cast<size_t>(j) * canvas.stride;
    if (j < y0 || j >= y1 || !inside) {
      memset(row, 0, row_bytes);
      continue;
    }
    memset(row, 0, left);
    memset(row + left + inside, 0, row_bytes - left - inside);
    if (j > y0 && down[j] == down[j - 1]) {  // the same source line as the row above
      memcpy(row + left, row + left - canvas.stride, inside);
      continue;
    }
    const unsigned char* line = in + down[j];
    if (straight) {
      memcpy(row + left, line + across[x0], inside);
    } else if (bpp == 2) {
      gather(line, across, x0, x1, reinterpret_cast<uint16_t*>(row));
    } else {
      gather(line, across, x0, x1, reinterpret_cast<uint32_t*>(row));
    }
  }
}

void blend(const Frame& over, const Area& area, Canvas& canvas) {
  // The area within `over` and the canvas, in the window's pixels.
  const size_t cx = static_cast<size_t>(canvas.x), cy = static_cast<size_t>(canvas.y);
  const size_t cr = cx + static_cast<size_t>(canvas.width);
  const size_t cb = cy + static_cast<size_t>(canvas.height);
  const size_t x0 = area.x > cx ? area.x : cx, y0 = area.y > cy ? area.y : cy;
  size_t x1 = area.x + area.width < over.width ? area.x + area.width : over.width;
  size_t y1 = area.y + area.height < over.height ? area.y + area.height : over.height;
  x1 = x1 < cr ? x1 : cr;
  y1 = y1 < cb ? y1 : cb;
  if (x0 >= x1 || y0 >= y1) return;
  if (canvas.layout == app::kPixelsRgb565) {
    blend_rows<uint16_t>(over, x0, y0, x1, y1, canvas);
  } else {
    blend_rows<uint32_t>(over, x0, y0, x1, y1, canvas);
  }
}

}  // namespace ui
}  // namespace nbt

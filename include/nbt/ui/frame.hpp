// SPDX-License-Identifier: MPL-2.0
/* The pixels the kit draws into: 32-bit pixels, B, G, R, X (or A) in memory
 * (LVGL's XRGB8888 and ARGB8888), rows `stride` bytes apart. No LVGL. */
#ifndef NBT_UI_FRAME_HPP
#define NBT_UI_FRAME_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace ui {

/* A rectangle of a frame's pixels; empty when width or height is 0. */
struct Area {
  size_t x, y, width, height;

  bool empty() const { return !width || !height; }
  /* Grows to cover `other` too. */
  void add(const Area& other);
};

struct Frame {
  unsigned char* pixels;  // 4-byte aligned
  size_t width, height;
  size_t stride;  // bytes, a multiple of 4

  bool valid() const;
  /* FNV-1a over the visible pixels (each row's width * 4 bytes): the same on
   * the desktop and the car for the same drawing (docs/ui.md, "Testing"). */
  uint32_t digest() const;
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_FRAME_HPP

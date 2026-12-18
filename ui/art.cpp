// SPDX-License-Identifier: MPL-2.0
/* The kit's pictures (nbt/ui/art.hpp): a frame's masks read into pixels
 * LVGL draws in the theme's colours. */
#include "nbt/ui/art.hpp"

#include <stdlib.h>
#include <string.h>

#include "nbt/ui/draw.hpp"

namespace nbt {
namespace ui {
namespace draw {
namespace {

const size_t kSlots = 4;

/* A picture on the screen: its two masks, kept while LVGL may draw them. */
struct Slot {
  lv_image_dsc_t image[2];
  uint8_t* pixels[2];
  size_t room[2];
};
Slot slots[kSlots];
size_t next_slot;

/* A mask's runs (tools/make_ui_art.py) into `count` pixels; false when they
 * are not `count`. */
bool read(const uint8_t* in, const uint8_t* end, uint8_t* out, size_t count) {
  size_t done = 0;
  while (in < end) {
    const uint8_t token = *in++;
    size_t run = (token & 15u) + 1u;
    if (run == 16) {
      if (in == end) return false;
      run = 16u + *in++;
    }
    if (run > count - done) return false;
    memset(out + done, (token >> 4) * 17, run);
    done += run;
  }
  return done == count;
}

}  // namespace

unsigned art_frame_ms(const Art& art) {
  return art.fps ? 1000u / art.fps : 1000u;
}

unsigned art_frame(const Art& art, uint64_t ms) {
  if (!art.frames) return 0;
  const uint64_t frame = ms * art.fps / 1000u;
  if (art.loop) return static_cast<unsigned>(frame % art.frames);
  return frame < art.frames ? static_cast<unsigned>(frame) : art.frames - 1u;
}

int picture(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, const Art& art, unsigned frame) {
  if (!art.frames) return 0;
  if (frame >= art.frames) frame = art.frames - 1u;
  const size_t density = px(1) >= 2 ? 1 : 0;
  const size_t side = static_cast<size_t>(art.size) * (density + 1), count = side * side;
  const int32_t shown = px(art.size);
  const int32_t inset = (shown - static_cast<int32_t>(side)) / 2;  // a density it was not drawn at
  Slot& slot = slots[next_slot];
  next_slot = (next_slot + 1) % kSlots;
  const uint32_t colors[2] = {c.foreground, c.accent};
  for (size_t plane = 0; plane < 2; ++plane) {
    const uint32_t* at = art.at[density] + frame * 2 + plane;
    if (at[0] == at[1]) continue;  // nothing in this colour
    if (slot.room[plane] < count) {
      uint8_t* more = static_cast<uint8_t*>(realloc(slot.pixels[plane], count));
      if (!more) return -1;
      slot.pixels[plane] = more;
      slot.room[plane] = count;
    }
    if (!read(art.data[density] + at[0], art.data[density] + at[1], slot.pixels[plane], count)) return -1;
    lv_image_dsc_t& image = slot.image[plane];
    memset(&image, 0, sizeof(image));
    image.header.magic = LV_IMAGE_HEADER_MAGIC;
    image.header.cf = LV_COLOR_FORMAT_A8;
    image.header.w = image.header.h = static_cast<uint16_t>(side);
    image.header.stride = static_cast<uint16_t>(side);
    image.data_size = static_cast<uint32_t>(count);
    image.data = slot.pixels[plane];
    lv_obj_t* object = lv_image_create(parent);
    if (!object) return -1;
    lv_image_set_src(object, &image);
    lv_obj_set_pos(object, x + inset, y + inset);
    lv_obj_set_style_image_recolor(object, lv_color_hex(colors[plane]), 0);
    lv_obj_set_style_image_recolor_opa(object, LV_OPA_COVER, 0);
  }
  return 0;
}

}  // namespace draw
}  // namespace ui
}  // namespace nbt

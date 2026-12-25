// SPDX-License-Identifier: MPL-2.0
// Missing-artwork pictograms only. The application's own images take precedence.
#include "sport_icons.hpp"

#include <string.h>

namespace nbt {
namespace ui {
namespace draw {
namespace {

#include "sport_icon_masks.inc"
enum Glyph { Apps, Game, Arcade, Gauge, Diagnostics, Phone, Terminal, Media, Car, Settings, Count };
static_assert(Count == sizeof(kSportMasks) / sizeof(kSportMasks[0]), "mask count");
const unsigned kSide = 72;

char lower(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same(const char* a, const char* b) {
  if (!a) return false;
  while (*a && *b && lower(*a) == *b) {
    ++a;
    ++b;
  }
  return !*a && !*b;
}

Glyph glyph(const char* name) {
  // Match a small list of familiar English labels and application IDs only.
  // Never infer an unknown app's purpose from arbitrary or translated text.
  if (same(name, "arcade") || same(name, "fbneo")) return Arcade;
  if (same(name, "doom") || same(name, "snes9x") || same(name, "pcsx") ||
      same(name, "picodrive") || same(name, "emulator")) return Game;
  if (same(name, "gauges") || same(name, "gauge")) return Gauge;
  if (same(name, "diagnostics")) return Diagnostics;
  if (same(name, "phone")) return Phone;
  if (same(name, "console") || same(name, "terminal")) return Terminal;
  if (same(name, "media-player") || same(name, "player")) return Media;
  if (same(name, "android-auto") || same(name, "carplay")) return Car;
  if (same(name, "settings")) return Settings;
  return Apps;
}

const lv_image_dsc_t* mask(Glyph kind) {
  // Static masks keep their storage for LVGL; no per-frame decoding or
  // additional allocation. Only the image object itself uses LVGL's heap.
  static lv_image_dsc_t images[Count];
  lv_image_dsc_t& image = images[kind];
  if (!image.data) {
    memset(&image, 0, sizeof(image));
    image.header.magic = LV_IMAGE_HEADER_MAGIC;
    image.header.cf = LV_COLOR_FORMAT_A8;
    image.header.w = image.header.h = kSide;
    image.header.stride = kSide;
    image.data_size = kSide * kSide;
    image.data = kSportMasks[kind];
  }
  return &image;
}

}  // namespace

bool sport_icon(lv_obj_t* parent, int32_t size, const char* name, uint32_t color) {
  if (size <= 0) return true;
  lv_obj_t* image = lv_image_create(parent);
  if (!image) return false;
  lv_image_set_src(image, mask(glyph(name)));
  const int32_t shown = size * 3 / 4;
  lv_image_set_pivot(image, 0, 0);
  lv_image_set_scale(image, static_cast<uint32_t>(shown * 256 / kSide));
  lv_obj_set_pos(image, (size - shown) / 2, (size - shown) / 2);
  lv_obj_set_style_image_recolor(image, lv_color_hex(color), 0);
  lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
  return true;
}

}  // namespace draw
}  // namespace ui
}  // namespace nbt

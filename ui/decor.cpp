// SPDX-License-Identifier: MPL-2.0
/* What a theme draws around the text (nbt/ui/draw.hpp): the page, its header
 * strip and emblem, and the mark of the focused row. */
#include "nbt/ui/draw.hpp"

namespace nbt {
namespace ui {
namespace draw {
namespace {

const int32_t kKnob = 10, kDot = 6, kSquare = 5, kRail = 6;

/* A circle's outline, centred on (cx, cy). */
lv_obj_t* ring(lv_obj_t* parent, int32_t cx, int32_t cy, int32_t r, uint32_t color, lv_opa_t opa,
               int32_t width) {
  lv_obj_t* o = box(parent, cx - r, cy - r, 2 * r, 2 * r, 0, LV_OPA_TRANSP, 0);
  if (o) {
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_border_width(o, width, 0);
    lv_obj_set_style_border_opa(o, opa, 0);
  }
  return o;
}

/* Tiles: the header strip, and four squares before the title, one lit. */
int tiles_page(const Palette& c, lv_obj_t* screen, int32_t w, int32_t header) {
  lv_obj_t* strip = box(screen, 0, 0, w, header, c.track, LV_OPA_COVER, 0);
  if (!strip || !box(screen, 0, header, w, px(1), c.rule, LV_OPA_COVER, 0)) return -1;
  lv_obj_set_style_bg_grad_color(strip, lv_color_hex(c.panel), 0);
  lv_obj_set_style_bg_grad_dir(strip, LV_GRAD_DIR_VER, 0);
  const int32_t square = px(kSquare), step = square + px(2), y = (header - square - step) / 2;
  for (int i = 0; i < 4; ++i) {
    if (!box(screen, px(kMargin) + (i % 2) * step, y + (i / 2) * step, square, square,
             i == 1 ? c.accent : c.foreground, LV_OPA_COVER, px(1))) {
      return -1;
    }
  }
  return 0;
}

/* Bars: the round display's rings off the right edge, under a status strip. */
int bars_page(const Palette& c, lv_obj_t* screen, int32_t w, int32_t h, int32_t header) {
  const int32_t cx = w - px(70), cy = h / 2 + px(46);
  return ring(screen, cx, cy, px(168), c.highlight, LV_OPA_50, px(2)) &&
                 ring(screen, cx, cy, px(128), c.accent, LV_OPA_20, px(1)) &&
                 ring(screen, cx, cy, px(84), c.highlight, LV_OPA_30, px(1)) &&
                 box(screen, 0, 0, w, header, c.panel, LV_OPA_COVER, 0) &&
                 box(screen, 0, header, w, px(1), c.highlight, LV_OPA_COVER, 0)
             ? 0
             : -1;
}

/* Glow: the rail, from the line under the title down the left of the page. */
int glow_page(const Palette& c, lv_obj_t* screen, int32_t h, int32_t header) {
  lv_obj_t* rail =
      box(screen, px(kRail), header, px(1), h - header - px(6), c.accent, LV_OPA_COVER, 0);
  if (!rail ||
      !box(screen, px(kRail), header, px(kMargin - kRail), px(1), c.accent, LV_OPA_COVER, 0)) {
    return -1;
  }
  lv_obj_set_style_bg_grad_color(rail, lv_color_hex(c.background), 0);  // fades downwards
  lv_obj_set_style_bg_grad_dir(rail, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_main_stop(rail, 120, 0);
  return 0;
}

/* Sport signature: three restrained colour segments below the title.
 * A motorsport-inspired detail, not a marque badge or logo. */
int flat_page(const Palette& c, lv_obj_t* screen, int32_t w, int32_t header) {
  return box(screen, 0, 0, w, header, c.panel, LV_OPA_COVER, 0) &&
                 box(screen, 0, header, w, px(1), c.rule, LV_OPA_COVER, 0) &&
                 box(screen, px(kMargin), header, px(18), px(3), 0x72c6ff, LV_OPA_COVER, 0) &&
                 box(screen, px(kMargin + 20), header, px(18), px(3), 0x296bd0, LV_OPA_COVER, 0) &&
                 box(screen, px(kMargin + 40), header, px(18), px(3), 0xd94e66, LV_OPA_COVER, 0)
             ? 0
             : -1;
}

}  // namespace

int backdrop(const Palette& c, lv_obj_t* screen, int32_t w, int32_t h, int32_t header) {
  lv_obj_set_style_bg_color(screen, lv_color_hex(c.background), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_grad_color(screen, lv_color_hex(c.deep), 0);
  lv_obj_set_style_bg_grad_dir(screen, c.deep == c.background ? LV_GRAD_DIR_NONE : LV_GRAD_DIR_VER,
                               0);
  switch (c.look) {
    case kLookTiles:
      return tiles_page(c, screen, w, header);
    case kLookBars:
      return bars_page(c, screen, w, h, header);
    case kLookFlat:
      return flat_page(c, screen, w, header);
    default:
      return glow_page(c, screen, h, header);
  }
}

int32_t title_inset(const Palette& c) {
  return c.look == kLookTiles ? px(2 * kSquare + 10) : 0;
}

int32_t gutter(const Palette& c) {
  return px(kMargin / 2 + (c.look == kLookGlow ? kRail : 0));
}

int mark(const Palette& c, lv_obj_t* line, lv_obj_t* body, int32_t w, int32_t h) {
  if (c.look == kLookBars) {
    const int32_t side = px(kDot);
    lv_obj_t* dot = box(line, px(1), (h - side) / 2, side, side, c.accent, LV_OPA_COVER, side / 2);
    return dot ? 0 : -1;
  }
  if (c.look == kLookGlow) {  // the knob, on the rail, and the glow over the underline
    lv_obj_t* knob = ring(line, px(kRail), h / 2, px(kKnob / 2), c.accent, LV_OPA_COVER, px(1));
    lv_obj_t* glow =
        box(body, c.edge, h - c.underline - px(5), w - c.edge, px(5), c.accent, LV_OPA_30, 0);
    if (!knob || !glow) return -1;
    lv_obj_set_style_bg_color(knob, lv_color_hex(c.track), 0);
    lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_color(glow, lv_color_hex(c.highlight_fade), 0);
    lv_obj_set_style_bg_grad_dir(glow, LV_GRAD_DIR_HOR, 0);
    return 0;
  }
  return 0;
}

}  // namespace draw
}  // namespace ui
}  // namespace nbt

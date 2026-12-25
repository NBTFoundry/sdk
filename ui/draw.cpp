// SPDX-License-Identifier: MPL-2.0
/* The pieces pages are drawn with (nbt/ui/draw.hpp): NBT Manager's own screen
 * is drawn with them too. */
#include "nbt/ui/draw.hpp"

#include <stdio.h>

#include "nbt/ui/art.hpp"
#include "sport_icons.hpp"

namespace nbt {
namespace ui {
namespace draw {
namespace {

const int32_t kDialogWidth = 440, kToastRise = 10;
const uint32_t kMoving = 0x55391d, kMoveEdge = 0xe7ac68;
// lv_line keeps the points: one array per density and direction.
const lv_point_precise_t kChevronR[] = {{0, 0}, {5, 6}, {0, 12}};
const lv_point_precise_t kChevronR2[] = {{0, 0}, {10, 12}, {0, 24}};
const lv_point_precise_t kChevronL[] = {{5, 0}, {0, 6}, {5, 12}};
const lv_point_precise_t kChevronL2[] = {{10, 0}, {0, 12}, {10, 24}};
int32_t current = 1;

uint32_t active_color(const Palette& c) {
  return c.look == kLookFlat ? 0x122a29 : c.look == kLookBars ? 0x0d333c
                             : c.look == kLookGlow ? 0x1a3028 : 0x16332c;
}

uint32_t fallback_color(const char* name) {
  static const uint32_t kPalette[] = {0x2b3e50, 0x3b354a, 0x26413c,
                                      0x4a382c, 0x2d3a4b, 0x3c3c44};
  uint32_t h = 2166136261u;
  for (const char* p = name ? name : ""; *p; ++p) {
    h = (h ^ static_cast<unsigned char>(*p)) * 16777619u;
  }
  return kPalette[h % (sizeof(kPalette) / sizeof(kPalette[0]))];
}

lv_area_t rect(int32_t x, int32_t y, int32_t w, int32_t h) {
  lv_area_t a;
  a.x1 = x;
  a.y1 = y;
  a.x2 = x + w - 1;
  a.y2 = y + h - 1;
  return a;
}

}  // namespace

int32_t density_for(size_t width, size_t height) {
  return width >= 800 && height >= 480 ? 2 : 1;
}

void set_density(int32_t value) {
  current = value >= 2 ? 2 : 1;
}

int32_t density() {
  return current;
}

Palette scaled(const Palette& palette) {
  Palette p = palette;
  p.radius = p.radius < 0 ? p.radius : px(p.radius);
  p.edge = px(p.edge);
  p.underline = px(p.underline);
  return p;
}

lv_obj_t* box(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
              lv_opa_t opa, int32_t radius) {
  lv_obj_t* obj = lv_obj_create(parent);
  if (!obj) return NULL;
  lv_obj_remove_style_all(obj);
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_size(obj, w, h);
  if (opa != LV_OPA_TRANSP) {
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
    lv_obj_set_style_radius(obj, radius, 0);
  }
  return obj;
}

lv_obj_t* label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color,
                int32_t x, int32_t y, int32_t width) {
  lv_obj_t* l = (width > 0 && text && text[0]) ? lv_label_create(parent) : NULL;
  if (!l) return NULL;
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_size(l, width, lv_font_get_line_height(font));
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, text);
  lv_obj_set_pos(l, x, y);
  return l;
}

lv_obj_t* paragraph(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color,
                    int32_t x, int32_t y, int32_t width, int lines) {
  lv_obj_t* l = label(parent, text, font, color, x, y, width);
  if (l && lines > 1) {
    lv_obj_set_height(l, lines * lv_font_get_line_height(font));
  }
  return l;
}

int32_t text_width(const char* text, const lv_font_t* font) {
  lv_point_t size;
  lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return size.x;
}

int32_t corner(const Palette& c, int32_t height) {
  return c.radius < 0 || c.radius > height / 2 ? height / 2 : c.radius;
}

int32_t inset(const Palette& c) {
  return px(kMargin / 2) + c.edge + (c.radius < 0 ? px(8) : 0);
}

int spinner(const Palette& c, lv_obj_t* parent, int32_t cx, int32_t cy, int32_t size, int angle) {
  lv_obj_t* arc = lv_arc_create(parent);
  if (!arc) return -1;
  lv_obj_remove_style_all(arc);  // no knob, no background: the two arcs only
  lv_obj_set_pos(arc, cx - size / 2, cy - size / 2);
  lv_obj_set_size(arc, size, size);
  lv_arc_set_bg_angles(arc, 0, 360);
  lv_arc_set_angles(arc, static_cast<lv_value_precise_t>(angle),
                    static_cast<lv_value_precise_t>((angle + 100) % 360));
  const int32_t width = size / 9 > 1 ? size / 9 : 2;
  const lv_part_t parts[] = {LV_PART_MAIN, LV_PART_INDICATOR};
  for (size_t i = 0; i < 2; ++i) {
    lv_obj_set_style_arc_width(arc, width, parts[i]);
    lv_obj_set_style_arc_color(arc, lv_color_hex(i ? c.accent : c.track), parts[i]);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, parts[i]);
    lv_obj_set_style_arc_rounded(arc, true, parts[i]);
  }
  return 0;
}

int bar(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width, int progress) {
  return bar_to(c, parent, x, y, width, (progress < 0 ? 0 : progress > 100 ? 100 : progress) * 10);
}

int bar_to(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width,
           int32_t permille) {
  permille = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
  const int32_t height = px(kBarHeight), filled = width * permille / 1000, r = corner(c, height);
  lv_obj_t* track = box(parent, x, y, width, height, c.track, LV_OPA_COVER, r);
  if (!track) return -1;
  if (filled <= 0) return 0;
  const lv_color_t accent = lv_color_hex(c.accent);
  lv_obj_t* fill = box(track, 0, 0, filled, height, c.accent, LV_OPA_COVER, r);
  if (!fill) return -1;
  if (c.look == kLookFlat) return 0;
  lv_obj_set_style_bg_color(fill, lv_color_mix(accent, lv_color_black(), 165),
                            0);  // deeper at its start
  lv_obj_set_style_bg_grad_color(fill, accent, 0);
  lv_obj_set_style_bg_grad_dir(fill, LV_GRAD_DIR_HOR, 0);
  lv_obj_set_style_bg_grad_stop(fill, 140, 0);  // the plain accent over its second half
  const int32_t cap = px(2);
  if (filled >= 3 * cap) {
    lv_obj_t* end = box(track, filled - cap, 0, cap, height, 0, LV_OPA_COVER, 0);
    if (!end) return -1;
    lv_obj_set_style_bg_color(end, lv_color_mix(lv_color_white(), accent, 120), 0);
  }
  return 0;
}

int progress_bar(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width,
                 int32_t permille, int32_t sheen, int parts) {
  parts = parts < 1 ? 1 : parts > 16 ? 16 : parts;
  permille = permille < 0 ? 0 : permille > 1000 ? 1000 : permille;
  const int32_t height = px(kBarHeight), filled = width * permille / 1000, r = corner(c, height);
  lv_obj_t* track = box(parent, x, y, width, height, c.track, LV_OPA_COVER, r);
  if (!track) return -1;
  lv_obj_set_scrollable(track, false);
  for (int32_t q = 1; q < parts; ++q) {  // the marks between its parts
    if (!box(track, width * q / parts, 0, px(1), height, 0xffffff, LV_OPA_20, 0)) return -1;
  }
  if (filled <= 0) return 0;
  const lv_color_t accent = lv_color_hex(c.accent);
  lv_obj_t* fill = box(track, 0, 0, filled, height, c.accent, LV_OPA_COVER, r);
  if (!fill) return -1;
  lv_obj_set_scrollable(fill, false);
  if (r > 0) lv_obj_set_style_clip_corner(fill, true, 0);
  if (c.look != kLookFlat) {
    lv_obj_set_style_bg_color(fill, lv_color_mix(accent, lv_color_black(), 165), 0);
    lv_obj_set_style_bg_grad_color(fill, accent, 0);
    lv_obj_set_style_bg_grad_dir(fill, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_grad_stop(fill, 140, 0);
  }
  const int32_t cap = px(2);
  for (int32_t q = 1; q < parts; ++q) {  // the marks it passed: notches
    if (width * q / parts < filled - 4 * cap &&
        !box(fill, width * q / parts, 0, px(1), height, 0x000000, LV_OPA_40, 0)) {
      return -1;
    }
  }
  if (c.look == kLookFlat) return 0;
  if (sheen >= 0 && permille < 1000) {  // a band of light, brightest in its middle
    static const lv_opa_t kLight[6] = {18, 38, 64, 64, 38, 18};
    const int32_t part = px(8), band = 6 * part;
    const int32_t at = (filled + band) * (sheen > 1000 ? 1000 : sheen) / 1000 - band;
    for (int32_t i = 0; i < 6; ++i) {
      if (!box(fill, at + i * part, 0, part, height, 0xffffff, kLight[i], 0)) return -1;
    }
  }
  if (filled >= 5 * cap) {  // its head: lit, a short glow behind it
    static const uint8_t kGlow[3] = {40, 85, 150};
    for (int32_t i = 0; i < 3; ++i) {
      lv_obj_t* part = box(track, filled - (3 - i) * cap, 0, cap, height, 0, LV_OPA_COVER, 0);
      if (!part) return -1;
      lv_obj_set_style_bg_color(part, lv_color_mix(lv_color_white(), accent, kGlow[i]), 0);
    }
  }
  return 0;
}

lv_obj_t* row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h,
              bool focus, bool action) {
  const bool tiles = c.look == kLookTiles;
  lv_obj_t* body = box(parent, x, y, w, h,
                       !focus   ? c.panel
                       : action ? c.action_highlight
                                : c.highlight,
                       focus || tiles ? LV_OPA_COVER : LV_OPA_TRANSP, corner(c, h));
  if (!body) return NULL;
  lv_obj_set_scrollable(body, false);
  if (!focus) return body;
  lv_obj_set_style_clip_corner(body, true, 0);
  if (c.look == kLookFlat) {
    lv_obj_set_style_border_width(body, px(1), 0);
    lv_obj_set_style_border_color(body, lv_color_hex(action ? c.action : c.accent), 0);
    lv_obj_set_style_border_opa(body, LV_OPA_70, 0);
    // Focus shape is visible without colour: a vertical strip, inset from the
    // corners so the border and its radius remain readable.
    if (!action) {
      lv_obj_set_style_bg_grad_color(body, lv_color_hex(c.highlight_fade), 0);
      lv_obj_set_style_bg_grad_dir(body, LV_GRAD_DIR_VER, 0);
    }
    const int32_t pad = px(4);
    if (h > 2 * pad &&
        !box(body, px(2), pad, c.edge, h - 2 * pad, action ? c.action : c.accent,
             LV_OPA_COVER, c.edge / 2)) return NULL;
    return body;
  }
  lv_obj_set_style_bg_grad_color(body, lv_color_hex(c.highlight_fade), 0);  // a tile: downwards
  lv_obj_set_style_bg_grad_dir(body, tiles ? LV_GRAD_DIR_VER : LV_GRAD_DIR_HOR, 0);
  if ((tiles && !box(body, 0, 0, w, px(1), 0xffffff, LV_OPA_30, 0)) ||  // light on its top edge
      (c.edge && !box(body, 0, 0, c.edge, h, c.accent, LV_OPA_COVER, 0)) ||
      (c.underline && !box(body, 0, h - c.underline, w, c.underline, c.accent, LV_OPA_COVER, 0))) {
    return NULL;
  }
  if (c.look == kLookGlow && h > px(40)) {  // define the tile's fading right/top edge
    lv_obj_set_style_border_color(body, lv_color_hex(c.rule), 0);
    lv_obj_set_style_border_width(body, px(1), 0);
    lv_obj_set_style_border_opa(body, LV_OPA_40, 0);
    lv_obj_set_style_border_side(body, static_cast<lv_border_side_t>(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_RIGHT), 0);
  }
  return body;
}

int32_t mark_room(const Palette&) {
  return 0;  // kItemNav reserves its own room in list.cpp
}

int hold_line(const Palette& c, lv_obj_t* body, int32_t w, int32_t h, int32_t at, bool warn) {
  const int32_t thick = px(4), length = w * (at > 256 ? 256 : at) / 256;
  if (at <= 0 || length <= 0) return 0;
  return box(body, 0, h - thick, length, thick, warn ? c.action : 0xffffff, LV_OPA_COVER, 0) ? 0
                                                                                              : -1;
}

int chevron(lv_obj_t* parent, int32_t x, int32_t y, uint32_t color, bool left) {
  lv_obj_t* line = lv_line_create(parent);
  if (!line) return -1;
  const lv_point_precise_t* pts =
      left ? (density() >= 2 ? kChevronL2 : kChevronL) : (density() >= 2 ? kChevronR2 : kChevronR);
  lv_line_set_points(line, pts, 3);
  lv_obj_set_pos(line, x, y);
  lv_obj_set_style_line_width(line, px(2), 0);
  lv_obj_set_style_line_color(line, lv_color_hex(color), 0);
  lv_obj_set_style_line_rounded(line, true, 0);
  return 0;
}

lv_obj_t* fallback_icon(lv_obj_t* parent, const Palette& c, const lv_font_t* font, int32_t x,
                        int32_t y, int32_t size, const char* name) {
  if (c.look == kLookFlat) {
    // Packaged application artwork is drawn by the caller instead; this is
    // only the missing-artwork path. Use pictograms rather than initials.
    lv_obj_t* icon = box(parent, x, y, size, size, 0, LV_OPA_TRANSP, 0);
    if (!icon) return NULL;
    lv_obj_set_scrollable(icon, false);
    if (!sport_icon(icon, size, name, c.foreground)) return NULL;
    return icon;
  }
  const char first = name ? name[0] : 0;
  const char upper = first >= 'a' && first <= 'z' ? static_cast<char>(first - 'a' + 'A') : first;
  const char initial[] = {upper, 0};
  const int32_t radius = size >= px(40) ? px(7) : px(5);
  lv_obj_t* tile = box(parent, x, y, size, size, fallback_color(name), LV_OPA_COVER, radius);
  if (!tile) return NULL;
  lv_obj_set_scrollable(tile, false);
  lv_obj_set_style_border_color(tile, lv_color_white(), 0);
  lv_obj_set_style_border_width(tile, px(1), 0);
  lv_obj_set_style_border_opa(tile, LV_OPA_20, 0);
  if (initial[0]) {
    const int32_t letter_h = lv_font_get_line_height(font);
    lv_obj_t* mark = label(tile, initial, font, c.foreground, 0, (size - letter_h) / 2, size);
    if (!mark) return NULL;
    lv_obj_set_style_text_align(mark, LV_TEXT_ALIGN_CENTER, 0);
  }
  return tile;
}

lv_obj_t* accented_card(lv_obj_t* parent, const Palette& c, int32_t x, int32_t y, int32_t w,
                        int32_t h, uint32_t fill, int32_t radius, int32_t accent_h,
                        uint32_t accent_color) {
  lv_obj_t* panel = box(parent, x, y, w, h, fill, LV_OPA_COVER, radius);
  if (!panel) return NULL;
  lv_obj_set_scrollable(panel, false);
  if (radius > 0) lv_obj_set_style_clip_corner(panel, true, 0);
  if (accent_h > 0 && !box(panel, 0, 0, w, accent_h, accent_color, LV_OPA_COVER, 0)) {
    return NULL;
  }
  lv_obj_t* border = box(parent, x, y, w, h, 0, LV_OPA_TRANSP, radius);
  if (!border) return NULL;
  lv_obj_set_scrollable(border, false);
  if (c.look == kLookFlat) lv_obj_set_style_radius(border, radius, 0);
  lv_obj_set_style_border_color(border, lv_color_hex(c.rule), 0);
  lv_obj_set_style_border_width(border, px(1), 0);
  lv_obj_set_style_border_opa(border, LV_OPA_COVER, 0);
  if (accent_h > 0) {
    lv_obj_set_style_border_side(
        border,
        static_cast<lv_border_side_t>(LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT |
                                      LV_BORDER_SIDE_BOTTOM),
        0);
  }
  return panel;
}

lv_obj_t* live_mark(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, bool focus) {
  return box(parent, x, y, w, h, focus ? 0xffffff : kLive, LV_OPA_COVER, h / 2);
}

lv_obj_t* active_row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h,
                     bool focus, bool moving) {
  lv_obj_t* body =
      box(parent, x, y, w, h, moving ? kMoving : active_color(c), LV_OPA_COVER, corner(c, h));
  if (body && focus) {
    lv_obj_set_style_outline_width(body, px(1), 0);
    lv_obj_set_style_outline_pad(body, -px(1), 0);
    lv_obj_set_style_outline_color(body, lv_color_hex(moving ? kMoveEdge : c.accent), 0);
    lv_obj_set_style_outline_opa(body, LV_OPA_COVER, 0);
  }
  return body;
}

int rule(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width, bool rows) {
  if (c.ruled < (rows ? 2 : 1) || width <= 0) return 0;
  lv_obj_t* line = box(parent, x, y, width, px(1), c.rule,
                       c.look == kLookFlat ? LV_OPA_50 : LV_OPA_COVER, 0);
  if (!line) return -1;
  if (c.look == kLookFlat) return 0;
  lv_obj_set_style_bg_grad_color(line, lv_color_hex(c.background), 0);  // fades to the right
  lv_obj_set_style_bg_grad_dir(line, LV_GRAD_DIR_HOR, 0);
  lv_obj_set_style_bg_main_stop(line, 150, 0);
  return 0;
}

namespace {

/* A dark frame `reach` around a box: two steps, lifting it off the page. */
bool soft_edge(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius) {
  for (int32_t step = 2; step >= 1; --step) {
    const int32_t out = px(2) * step;
    lv_obj_t* frame = box(parent, x - out, y - out, w + 2 * out, h + 2 * out, 0, LV_OPA_TRANSP, 0);
    if (!frame) return false;
    lv_obj_set_style_radius(frame, radius ? radius + out : 0, 0);
    lv_obj_set_style_border_color(frame, lv_color_black(), 0);
    lv_obj_set_style_border_width(frame, px(2), 0);
    lv_obj_set_style_border_opa(frame, step == 2 ? LV_OPA_20 : LV_OPA_50, 0);
  }
  return true;
}

}  // namespace

int32_t percent_room(const lv_font_t* font) {
  return text_width("100%", font) + px(8);
}

lv_obj_t* percent(const Palette& c, lv_obj_t* parent, const lv_font_t* font, int32_t x, int32_t y,
                  int32_t width, int32_t bar_h, int32_t permille) {
  char text[8];
  const int32_t shown = permille < 0 ? 0 : permille > 1000 ? 100 : permille / 10;
  snprintf(text, sizeof(text), "%d%%", static_cast<int>(shown));
  lv_obj_t* l = label(parent, text, font, c.muted, x, y + (bar_h - lv_font_get_line_height(font)) / 2,
                      width);
  if (l) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
  return l;
}

int dialog(const Palette& c, lv_obj_t* screen, const Dialog& d, const lv_font_t* title_font,
           const lv_font_t* line_font, const lv_font_t* item_font, int32_t width, int32_t height,
           lv_area_t* panel_area, lv_area_t* item_areas, lv_area_t* bar_area, int32_t permille,
           int32_t rise, int32_t cursor, int art_frame, lv_area_t* art_area, int32_t sheen) {
  const int32_t margin = px(kMargin), bar_h = px(kBarHeight);
  const int32_t box_w = width - 2 * margin > px(kDialogWidth) ? px(kDialogWidth) : width - 2 * margin;
  const int32_t row_h = lv_font_get_line_height(item_font) + px(8);
  const int32_t title_h = lv_font_get_line_height(title_font);
  const int32_t line_h = lv_font_get_line_height(line_font);
  const size_t count = d.item_count < kDialogItems ? d.item_count : kDialogItems;
  if (art_area) *art_area = rect(0, 0, 0, 0);
  if (!box(screen, 0, 0, width, height, 0x000000, LV_OPA_70, 0)) return -1;
  if (box_w < 4 * margin) return 0;
  // A picture stands left of the title and the text.
  const int32_t pic = d.art ? px(d.art->size) : 0, shift = pic ? pic + px(12) : 0;
  const int32_t text_w = box_w - 2 * margin - shift;
  // As many lines as the text takes, of those it may (0 when empty).
  const bool has_text = d.text && d.text[0];
  int lines = !has_text ? 0 : d.lines > 1 ? d.lines : 1;
  if (lines > 1) {
    lv_point_t size;
    lv_text_get_size(&size, d.text, line_font, 0, 0, text_w, LV_TEXT_FLAG_NONE);
    const int needed = static_cast<int>((size.y + line_h - 1) / line_h);
    lines = needed < 1 ? 1 : needed < lines ? needed : lines;
  }
  const int32_t head = title_h + (lines ? (c.ruled ? px(14) : px(6)) : 0);
  const int32_t text_h = head + lines * line_h, body_h = pic > text_h ? pic : text_h;
  const int32_t box_h = margin + body_h + margin + (d.progress >= 0 ? bar_h + margin : 0) +
                        static_cast<int32_t>(count) * row_h + (count ? margin : 0);
  const int32_t box_x = (width - box_w) / 2, rest_y = height > box_h ? (height - box_h) / 2 : 0;
  const int32_t box_y = rest_y + (256 - (rise < 0     ? 0
                                         : rise > 256 ? 256
                                                      : rise)) *
                                     px(kDialogRise) / 256;
  const int32_t radius = c.radius < 0 ? px(18) : c.radius * 2;
  if (c.look != kLookFlat && !soft_edge(screen, box_x, box_y, box_w, box_h, radius)) return -1;
  lv_obj_t* panel = accented_card(screen, c, box_x, box_y, box_w, box_h, c.dialog, radius,
                                  c.look == kLookGlow || c.look == kLookFlat ? 0 : px(3), c.accent);
  if (!panel) return -1;
  // Where it rests: touches, and what its way there covers.
  if (panel_area) *panel_area = rect(box_x, rest_y, box_w, box_h);
  int32_t y = margin + (body_h - text_h) / 2;
  if (d.art) {
    const int32_t pic_y = margin + (body_h - pic) / 2;
    const unsigned frame = art_frame >= 0 ? static_cast<unsigned>(art_frame) : d.art->rest;
    if (picture(c, panel, margin, pic_y, *d.art, frame)) return -1;
    if (art_area) *art_area = rect(box_x + margin, box_y + pic_y, pic, pic);
  }
  const int32_t spin = d.spinner ? title_h : 0;
  label(panel, d.title, title_font, c.foreground, margin + shift, y,
        text_w - (spin ? spin + px(8) : 0));
  if (spin && spinner(c, panel, box_w - margin - spin / 2, y + spin / 2, spin, d.spin_angle)) {
    return -1;
  }
  if (lines) {
    if (rule(c, panel, margin + shift, y + title_h + px(6), text_w, false)) return -1;
    y += head;
    paragraph(panel, d.text, line_font, c.muted, margin + shift, y, text_w, lines);
  }
  y = margin + body_h + margin;
  if (bar_area) *bar_area = rect(0, 0, 0, 0);
  if (d.progress >= 0) {
    // The bar, and how far it is at its right end.
    const int32_t at = permille >= 0 ? permille : d.progress * 10;
    const int32_t room = percent_room(line_font), over = (line_h - bar_h + 1) / 2;
    if (progress_bar(c, panel, margin, y, box_w - 2 * margin - room, at, sheen) ||
        !percent(c, panel, line_font, box_w - margin - room, y, room, bar_h, at)) {
      return -1;
    }
    if (bar_area) {
      *bar_area = rect(box_x + margin, box_y + y - (over > 0 ? over : 0), box_w - 2 * margin,
                       bar_h + (over > 0 ? 2 * over : 0));
    }
    y += bar_h + margin;
  }
  // The answers: visible container on all themes, the cursor on its way, their texts.
  const int32_t row_w = box_w - margin, body = row_h - px(2);
  for (size_t i = 0; i < count; ++i) {
    lv_obj_t* btn = box(panel, margin / 2, y + static_cast<int32_t>(i) * row_h, row_w, body,
                        c.panel, LV_OPA_COVER, corner(c, body));
    if (!btn) return -1;
    lv_obj_set_scrollable(btn, false);
    // Each answer stays on its own surface. Sport reserves the stronger
    // outline for the focused answer rather than outlining every button.
    if (c.look != kLookFlat) {
      lv_obj_set_style_border_color(btn, lv_color_hex(c.rule), 0);
      lv_obj_set_style_border_width(btn, px(1), 0);
      lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
    }
  }
  if (d.focus < count) {
    const int32_t rest = static_cast<int32_t>(d.focus) * 256;
    const int32_t at = cursor >= 0 && cursor <= static_cast<int32_t>(count - 1) * 256 ? cursor : rest;
    if (!row(c, panel, margin / 2, y + at * row_h / 256, row_w, body, true, false)) return -1;
  }
  for (size_t i = 0; i < count; ++i, y += row_h) {
    label(panel, d.items[i], item_font, c.foreground, margin / 2 + inset(c), y + px(3),
          row_w - 2 * inset(c));
    if (item_areas) {
      item_areas[i] = rect(box_x + margin / 2, rest_y + y, row_w, body);
    }
  }
  return 0;
}

int toast(const Palette& c, lv_obj_t* screen, const char* text, const lv_font_t* font,
          int32_t width, int32_t height, int32_t shown, lv_area_t* area) {
  if (area) *area = rect(0, 0, 0, 0);
  if (!text || !text[0]) return 0;
  shown = shown < 0 ? 0 : shown > 256 ? 256 : shown;
  const int32_t margin = px(kMargin), line = lv_font_get_line_height(font);
  const int32_t strip = px(3), edge = px(2), travel = px(kToastRise);
  const int32_t room = width - 4 * margin, w0 = text_width(text, font) + 2 * margin + strip;
  const int32_t w = w0 < room ? w0 : room, h = line + px(14);
  if (w <= 2 * margin + strip) return 0;
  const int32_t x = (width - w) / 2, rest_y = height - h - margin;
  const int32_t y = rest_y + (256 - shown) * travel / 256;
  if (area) *area = rect(x - edge, rest_y - edge, w + 2 * edge, h + 2 * edge + travel);
  // A dark frame around it lifts it off the rows it covers; all of it fades as one.
  lv_obj_t* holder =
      box(screen, x - edge, y - edge, w + 2 * edge, h + 2 * edge, 0, LV_OPA_TRANSP, 0);
  if (!holder) return -1;
  lv_obj_set_style_border_color(holder, lv_color_black(), 0);
  lv_obj_set_style_border_width(holder, edge, 0);
  lv_obj_set_style_border_opa(holder, LV_OPA_50, 0);
  lv_obj_set_style_opa(holder, static_cast<lv_opa_t>(shown * 255 / 256), 0);
  lv_obj_set_scrollable(holder, false);
  lv_obj_t* panel =
      box(holder, 0, 0, w, h, c.dialog, LV_OPA_COVER, c.radius < 0 ? h / 2 : c.radius * 2);
  if (!panel) return -1;
  lv_obj_set_style_border_color(panel, lv_color_hex(c.rule), 0);
  lv_obj_set_style_border_width(panel, px(1), 0);
  lv_obj_set_style_clip_corner(panel, true, 0);
  lv_obj_set_scrollable(panel, false);
  const int32_t inner_h = h - 2 * px(1);
  if (!box(panel, 0, 0, strip, inner_h, c.accent, LV_OPA_COVER, 0)) return -1;
  lv_obj_t* l = label(panel, text, font, c.foreground, strip + margin - px(1), (inner_h - line) / 2,
                      w - 2 * margin - strip);
  if (!l) return -1;
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return 0;
}

int badge(const Palette& c, lv_obj_t* screen, const char* text, const lv_font_t* font,
          int32_t width) {
  if (!text || !text[0]) return 0;
  const int32_t pad = px(6), w = text_width(text, font) + 2 * pad;
  const int32_t h = lv_font_get_line_height(font) + px(4);
  lv_obj_t* panel = box(screen, width - w - px(kMargin / 2), px(kMargin / 2), w, h, 0x000000,
                        LV_OPA_60, px(4));
  if (!panel) return -1;
  lv_obj_set_scrollable(panel, false);
  return label(panel, text, font, c.foreground, pad, px(2), w - 2 * pad + px(1)) ? 0 : -1;
}

}  // namespace draw
}  // namespace ui
}  // namespace nbt

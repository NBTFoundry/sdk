// SPDX-License-Identifier: MPL-2.0
/* The pieces pages are drawn with (nbt/ui/draw.hpp), as NBT Manager draws its
 * own screen (its src/gui/ui_draw.cpp): the same shapes for the same input. */
#include "nbt/ui/draw.hpp"

namespace nbt {
namespace ui {
namespace draw {
namespace {

const int32_t kDialogWidth = 440;
const uint32_t kActive = 0x203a36, kMoving = 0x55391d, kMoveEdge = 0xe7ac68;
int32_t current = 1;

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
  return width >= 1280 && height >= 480 ? 2 : 1;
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
  progress = progress < 0 ? 0 : progress > 100 ? 100 : progress;
  const int32_t height = px(kBarHeight), filled = width * progress / 100, r = corner(c, height);
  lv_obj_t* track = box(parent, x, y, width, height, c.track, LV_OPA_COVER, r);
  if (!track || (filled > 0 && !box(track, 0, 0, filled, height, c.accent, LV_OPA_COVER, r))) {
    return -1;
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
  lv_obj_set_style_bg_grad_color(body, lv_color_hex(c.highlight_fade), 0);  // a tile: downwards
  lv_obj_set_style_bg_grad_dir(body, tiles ? LV_GRAD_DIR_VER : LV_GRAD_DIR_HOR, 0);
  if ((tiles && !box(body, 0, 0, w, px(1), 0xffffff, LV_OPA_30, 0)) ||  // light on its top edge
      (c.edge && !box(body, 0, 0, c.edge, h, c.accent, LV_OPA_COVER, 0)) ||
      (c.underline && !box(body, 0, h - c.underline, w, c.underline, c.accent, LV_OPA_COVER, 0))) {
    return NULL;
  }
  return body;
}

lv_obj_t* active_row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w,
                     int32_t h, bool focus, bool moving) {
  lv_obj_t* body =
      box(parent, x, y, w, h, moving ? kMoving : kActive, LV_OPA_COVER, corner(c, h));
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
  lv_obj_t* line = box(parent, x, y, width, px(1), c.rule, LV_OPA_COVER, 0);
  if (!line) return -1;
  lv_obj_set_style_bg_grad_color(line, lv_color_hex(c.background), 0);  // fades to the right
  lv_obj_set_style_bg_grad_dir(line, LV_GRAD_DIR_HOR, 0);
  lv_obj_set_style_bg_main_stop(line, 150, 0);
  return 0;
}

int dialog(const Palette& c, lv_obj_t* screen, const Dialog& d, const lv_font_t* title_font,
           const lv_font_t* line_font, const lv_font_t* item_font, int32_t width, int32_t height,
           lv_area_t* panel_area, lv_area_t* item_areas) {
  const int32_t margin = px(kMargin), bar_h = px(kBarHeight);
  const int32_t box_w = width - 2 * margin > px(kDialogWidth) ? px(kDialogWidth) : width - 2 * margin;
  const int32_t row_h = lv_font_get_line_height(item_font) + px(8);
  const int32_t title_h = lv_font_get_line_height(title_font);
  const int lines = d.lines > 1 ? d.lines : 1;
  const size_t count = d.item_count < kDialogItems ? d.item_count : kDialogItems;
  if (!box(screen, 0, 0, width, height, 0x000000, LV_OPA_60, 0)) return -1;
  if (box_w < 4 * margin) return 0;
  const int32_t box_h = margin + title_h + px(6) + lines * lv_font_get_line_height(line_font) +
                        margin + (d.progress >= 0 ? bar_h + margin : 0) +
                        static_cast<int32_t>(count) * row_h + (count ? margin : 0);
  const int32_t box_x = (width - box_w) / 2, box_y = height > box_h ? (height - box_h) / 2 : 0;
  lv_obj_t* panel = box(screen, box_x, box_y, box_w, box_h, c.dialog, LV_OPA_COVER,
                        c.radius < 0 ? px(18) : c.radius * 2);
  if (!panel) return -1;
  if (panel_area) *panel_area = rect(box_x, box_y, box_w, box_h);
  lv_obj_set_style_border_color(panel, lv_color_hex(c.rule), 0);
  lv_obj_set_style_border_width(panel, px(1), 0);
  lv_obj_set_scrollable(panel, false);
  if (c.look != kLookGlow && !box(panel, 0, 0, box_w, px(3), c.accent, LV_OPA_COVER, 0)) {
    return -1;
  }
  int32_t y = margin;
  const int32_t spin = d.spinner ? title_h : 0;
  label(panel, d.title, title_font, c.foreground, margin, y,
        box_w - 2 * margin - (spin ? spin + px(8) : 0));
  if (spin && spinner(c, panel, box_w - margin - spin / 2, y + spin / 2, spin, d.spin_angle)) {
    return -1;
  }
  y += title_h + px(6);
  if (rule(c, panel, margin, y - px(4), box_w - 2 * margin, false)) return -1;
  paragraph(panel, d.text, line_font, c.muted, margin, y, box_w - 2 * margin, lines);
  y += lines * lv_font_get_line_height(line_font) + margin;
  if (d.progress >= 0) {
    if (bar(c, panel, margin, y, box_w - 2 * margin, d.progress)) return -1;
    y += bar_h + margin;
  }
  for (size_t i = 0; i < count; ++i, y += row_h) {
    lv_obj_t* item = row(c, panel, margin / 2, y, box_w - margin, row_h - px(2), i == d.focus, false);
    if (!item) return -1;
    label(item, d.items[i], item_font, c.foreground, inset(c), px(3), box_w - margin - 2 * inset(c));
    if (item_areas) {
      // In screen pixels: the panel's border moves its children by its width.
      item_areas[i] = rect(box_x + px(1) + margin / 2, box_y + px(1) + y, box_w - margin,
                           row_h - px(2));
    }
  }
  return 0;
}

int toast(const Palette& c, lv_obj_t* screen, const char* text, const lv_font_t* font,
          int32_t width, int32_t height) {
  if (!text || !text[0]) return 0;
  const int32_t margin = px(kMargin), line = lv_font_get_line_height(font);
  const int32_t room = width - 4 * margin, w0 = text_width(text, font) + 2 * margin;
  const int32_t w = w0 < room ? w0 : room, h = line + px(12);
  if (w <= 2 * margin) return 0;
  lv_obj_t* panel = box(screen, (width - w) / 2, height - h - margin, w, h, c.dialog, LV_OPA_COVER,
                        c.radius < 0 ? h / 2 : c.radius * 2);
  if (!panel) return -1;
  lv_obj_set_style_border_color(panel, lv_color_hex(c.accent), 0);
  lv_obj_set_style_border_width(panel, px(1), 0);
  lv_obj_set_scrollable(panel, false);
  lv_obj_t* l = label(panel, text, font, c.foreground, margin - px(1), px(6) - px(1), w - 2 * margin);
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

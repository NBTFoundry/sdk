// SPDX-License-Identifier: MPL-2.0
/* The pieces pages are drawn with (nbt/ui/draw.hpp): NBT Manager's own screen
 * is drawn with them too. */
#include "nbt/ui/draw.hpp"

namespace nbt {
namespace ui {
namespace draw {
namespace {

const int32_t kDialogWidth = 440, kToastRise = 10;
const uint32_t kActive = 0x203a36, kMoving = 0x55391d, kMoveEdge = 0xe7ac68, kLive = 0x4fd6a0;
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

int32_t mark_room(const Palette& c) {
  return c.look == kLookTiles ? px(10) : 0;  // the chevron
}

lv_obj_t* live_mark(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, bool focus) {
  return box(parent, x, y, w, h, focus ? 0xffffff : kLive, LV_OPA_COVER, h / 2);
}

lv_obj_t* active_row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h,
                     bool focus, bool moving) {
  lv_obj_t* body = box(parent, x, y, w, h, moving ? kMoving : kActive, LV_OPA_COVER, corner(c, h));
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

int dialog(const Palette& c, lv_obj_t* screen, const Dialog& d, const lv_font_t* title_font,
           const lv_font_t* line_font, const lv_font_t* item_font, int32_t width, int32_t height,
           lv_area_t* panel_area, lv_area_t* item_areas, lv_area_t* bar_area, int32_t permille,
           int32_t rise) {
  const int32_t margin = px(kMargin), bar_h = px(kBarHeight);
  const int32_t box_w = width - 2 * margin > px(kDialogWidth) ? px(kDialogWidth) : width - 2 * margin;
  const int32_t row_h = lv_font_get_line_height(item_font) + px(8);
  const int32_t title_h = lv_font_get_line_height(title_font);
  const int32_t line_h = lv_font_get_line_height(line_font);
  const size_t count = d.item_count < kDialogItems ? d.item_count : kDialogItems;
  if (!box(screen, 0, 0, width, height, 0x000000, LV_OPA_70, 0)) return -1;
  if (box_w < 4 * margin) return 0;
  // As many lines as the text takes, of those it may.
  int lines = d.lines > 1 ? d.lines : 1;
  if (lines > 1) {
    lv_point_t size;
    lv_text_get_size(&size, d.text ? d.text : "", line_font, 0, 0, box_w - 2 * margin,
                     LV_TEXT_FLAG_NONE);
    const int needed = static_cast<int>((size.y + line_h - 1) / line_h);
    lines = needed < 1 ? 1 : needed < lines ? needed : lines;
  }
  const int32_t head = title_h + (c.ruled ? px(14) : px(6));  // a rule: room on both its sides
  const int32_t box_h = margin + head + lines * line_h + margin +
                        (d.progress >= 0 ? bar_h + margin : 0) +
                        static_cast<int32_t>(count) * row_h + (count ? margin : 0);
  const int32_t box_x = (width - box_w) / 2, rest_y = height > box_h ? (height - box_h) / 2 : 0;
  const int32_t box_y = rest_y + (256 - (rise < 0     ? 0
                                         : rise > 256 ? 256
                                                      : rise)) *
                                     px(kDialogRise) / 256;
  const int32_t radius = c.radius < 0 ? px(18) : c.radius * 2;
  if (!soft_edge(screen, box_x, box_y, box_w, box_h, radius)) return -1;
  lv_obj_t* panel = box(screen, box_x, box_y, box_w, box_h, c.dialog, LV_OPA_COVER, radius);
  if (!panel) return -1;
  // Where it rests: touches, and what its way there covers.
  if (panel_area) *panel_area = rect(box_x, rest_y, box_w, box_h);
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
  if (rule(c, panel, margin, y + title_h + px(6), box_w - 2 * margin, false)) return -1;
  y += head;
  paragraph(panel, d.text, line_font, c.muted, margin, y, box_w - 2 * margin, lines);
  y += lines * line_h + margin;
  if (bar_area) *bar_area = rect(0, 0, 0, 0);
  if (d.progress >= 0) {
    if (bar_to(c, panel, margin, y, box_w - 2 * margin,
               permille >= 0 ? permille : d.progress * 10)) {
      return -1;
    }
    if (bar_area)
      *bar_area = rect(box_x + px(1) + margin, box_y + px(1) + y, box_w - 2 * margin, bar_h);
    y += bar_h + margin;
  }
  for (size_t i = 0; i < count; ++i, y += row_h) {
    lv_obj_t* item = row(c, panel, margin / 2, y, box_w - margin, row_h - px(2), i == d.focus, false);
    if (!item) return -1;
    label(item, d.items[i], item_font, c.foreground, inset(c), px(3), box_w - margin - 2 * inset(c));
    if (item_areas) {
      // In screen pixels: the panel's border moves its children by its width.
      item_areas[i] =
          rect(box_x + px(1) + margin / 2, rest_y + px(1) + y, box_w - margin, row_h - px(2));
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

// SPDX-License-Identifier: MPL-2.0
/* Draws a Page with LVGL into a Frame (nbt/ui/renderer.hpp). LVGL draws
 * straight into the frame's pixels (direct mode), which keep the last page: a
 * page with the same digest is left as it is; else the object tree is built
 * again with invalidation off, then only what changed is invalidated
 * (ui/redraw.cpp), so moving the focus redraws two rows instead of the panel.
 * NBT Manager draws its own screen with it. */
#include "nbt/ui/renderer.hpp"

#include <string.h>

#include "nbt/ui/draw.hpp"
#include "nbt/ui/qr.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {

using draw::box;
using draw::label;
using draw::px;
using page::area;
using page::none;

namespace {

const size_t kMaxSide = 4096u;

/* Invalidation off while the tree is built, back on for any return. */
struct Building {
  lv_display_t* display;
  explicit Building(lv_display_t* d) : display(d) { lv_display_enable_invalidation(display, false); }
  ~Building() { on(); }
  void on() {
    if (display) lv_display_enable_invalidation(display, true);
    display = NULL;
  }
};

/* The room around the QR code for its frame (density 1 pixels). */
const int32_t kQrFrame = 6;

/* The QR code's place and scale on a frame: at its right below the header
 * rule, as large as fits in half its width with its frame around it; scale 0
 * when too small. */
size_t qr_place(const QrCode* qr, const Frame& frame, int32_t header_bottom, size_t* qx,
                size_t* qy) {
  if (!qr || qr->empty()) return 0;
  const size_t side = qr->size() + 2 * kQrQuiet;
  const size_t pad = static_cast<size_t>(px(kQrFrame));
  const size_t around = 2 * pad;
  const size_t top_edge = static_cast<size_t>(header_bottom > 0 ? header_bottom : 0) +
                          static_cast<size_t>(px(draw::kMargin) / 2);
  const size_t bottom_pad = static_cast<size_t>(px(draw::kMargin) / 2);
  if (frame.height <= top_edge + bottom_pad + around || frame.width / 2 <= around) return 0;
  const size_t room_h = frame.height - top_edge - bottom_pad;
  const size_t max_scale = (frame.width / 2 - around) / side;
  const size_t fits = (room_h - around) / side;
  const size_t scale = fits < max_scale ? fits : max_scale;
  if (scale < 2) return 0;
  *qx = frame.width - side * scale - static_cast<size_t>(px(draw::kMargin) / 2) - pad;
  *qy = top_edge + (room_h - side * scale) / 2;
  return scale;
}

/* The frame the code stands in: a panel under the accent's line, as a card. */
int qr_frame(const Palette& c, lv_obj_t* screen, int32_t x, int32_t y, int32_t side) {
  const int32_t pad = px(kQrFrame);
  return draw::accented_card(screen, c, x - pad, y - pad, side + 2 * pad, side + 2 * pad, c.panel,
                             c.radius < 0 ? px(8) : c.radius, px(2), c.accent)
             ? 0
             : -1;
}

/* The thin bar that drains under the lines; where the page goes on, or -1. */
int32_t countdown(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y) {
  const Palette& c = s.colors;
  const int32_t margin = px(draw::kMargin), h = px(3), top = y + px(8), width = right - margin;
  const int32_t left = width * page::countdown_at(s) / 1000;
  if (!box(screen, margin, top, width, h, c.track, LV_OPA_COVER, draw::corner(c, h)) ||
      (left >= h && !box(screen, margin, top, left, h, c.accent, LV_OPA_COVER, draw::corner(c, h)))) {
    return -1;
  }
  s.next.countdown.area = area(margin, top, width, h);
  return top + h + px(8);
}

/* The page's picture at its frame, its top left corner at (x, y). */
int picture(PageRenderer::State& s, lv_obj_t* screen, const Art& art, int32_t x, int32_t y) {
  s.next.art.area = area(x, y, px(art.size), px(art.size));
  return draw::picture(s.colors, screen, x, y, art, page::art_frame(s, art));
}

/* A wait's lines, centred in the title's font, and its mark under them,
 * below the header (top `y`): where the page goes on, or -1. */
int32_t wait_lines(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y, int32_t height) {
  const Page& p = *s.p;
  const lv_font_t* font = s.fonts.title;
  const int32_t margin = px(draw::kMargin), line_h = lv_font_get_line_height(font) + px(4);
  const Art& mark = *page::art_of(p);
  const int32_t size = px(mark.size), gap = px(20);
  const int32_t lines_h = static_cast<int32_t>(p.line_count) * line_h;
  const lv_image_dsc_t* still = static_cast<const lv_image_dsc_t*>(p.picture);
  const int32_t still_h = still ? static_cast<int32_t>(still->header.h) + px(14) : 0;
  const int32_t room = height - y - still_h - lines_h - gap - size;
  int32_t top = y + (room > 0 ? room / 2 : 0);
  if (still) {
    lv_obj_t* image = lv_image_create(screen);
    if (!image) return -1;
    lv_image_set_src(image, still);
    lv_obj_set_pos(image, (margin + right - static_cast<int32_t>(still->header.w)) / 2, top);
    top += still_h;
  }
  s.next.lines.area = area(margin, top - still_h, right - margin, lines_h + still_h);
  for (size_t i = 0; i < p.line_count && i < kPageLines; ++i, top += line_h) {
    lv_obj_t* line = label(screen, p.lines[i], font, s.colors.foreground, margin, top, right - margin);
    if (line) lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
  }
  const int32_t cx = (margin + right) / 2, cy = top + gap + size / 2;
  if (picture(s, screen, mark, cx - size / 2, cy - size / 2)) return -1;
  return cy + size / 2 + px(6);
}

/* The title row: the title, "..." when busy, the status, the tabs and gear. */
int title_row(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const lv_font_t* title_font = s.fonts.title;
  const int32_t title_x = px(draw::kMargin) + draw::title_inset(c);
  const int32_t controls = page::header_controls(s, screen, right, top);
  if (controls < 0) return -1;
  int32_t title_right = right - controls;
  if (p.status && p.status[0]) {
    const int32_t limit = (title_right - title_x) / 3;
    const int32_t measured = draw::text_width(p.status, s.fonts.line) + px(2);
    const int32_t width = measured < limit ? measured : limit;
    const int32_t y = top + (lv_font_get_line_height(title_font) - lv_font_get_line_height(s.fonts.line)) / 2;
    lv_obj_t* status = label(screen, p.status, s.fonts.line, c.muted, title_right - width, y, width);
    if (status) lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_RIGHT, 0);
    title_right -= width + px(10);
  }
  const int32_t dots_room = p.busy ? px(36) : 0;
  const int32_t title_max = title_right - title_x - dots_room;
  const bool title_fits =
      !p.title || title_max <= 0 || draw::text_width(p.title, s.fonts.title) <= title_max;
  const lv_font_t* shown_font = title_fits ? s.fonts.title : s.fonts.item;
  const int32_t title_y =
      title_fits
          ? top
          : top + (lv_font_get_line_height(s.fonts.title) - lv_font_get_line_height(shown_font)) / 2;
  label(screen, p.title, shown_font, c.foreground, title_x, title_y, title_max);
  if (p.busy) {  // right after the title text: one after the other while moving, all three at rest
    const int32_t measured = p.title ? draw::text_width(p.title, shown_font) : 0;
    const int32_t shown_w = measured < title_max ? measured : (title_max > 0 ? title_max : 0);
    const unsigned dots = page::busy_dots(s);
    label(screen,
          dots == 1   ? "."
          : dots == 2 ? ".."
                      : "...",
          shown_font, c.muted, title_x + shown_w + px(4), title_y, px(32));
  }
  s.next.header.area = area(title_x, top, right - title_x, lv_font_get_line_height(title_font));
  return 0;
}

/* The lines under the title, the aside right of the first. */
int32_t text_lines(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const lv_font_t* font = s.fonts.line;
  const int32_t margin = px(draw::kMargin), line_h = lv_font_get_line_height(font) + px(2);
  const int32_t start_y = y;
  int32_t text_right = right;
  if (p.aside && p.aside[0]) {
    const int32_t room = right - margin;
    const int32_t need_line = p.line_count ? draw::text_width(p.lines[0], font) + px(4) : 0;
    const int32_t reserved = need_line < room / 2 ? need_line : room / 2;
    const int32_t limit = room - reserved - px(10);
    if (limit > px(40)) {
      const int32_t measured = draw::text_width(p.aside, font) + px(2);
      const int32_t width = measured < limit ? measured : limit;
      text_right -= width + px(10);
      label(screen, p.aside, font, c.muted, right - width, y, width);
    }
  }
  const bool wrap = p.qr && !p.aside;
  for (size_t i = 0; i < p.line_count && i < kPageLines; ++i) {
    lv_obj_t* l = label(screen, p.lines[i], font, p.aside ? c.foreground : c.muted, margin, y,
                        text_right - margin);
    if (wrap && l) {
      lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
      lv_obj_set_size(l, text_right - margin, LV_SIZE_CONTENT);
      lv_obj_update_layout(l);
      y += lv_obj_get_height(l) + px(3);
    } else {
      y += line_h;
    }
  }
  s.next.lines.area = area(margin, start_y, right - margin, y > start_y ? y - start_y : 0);
  return y;
}

/* A cell of the code: a panel under the accent's line, as the QR code's
 * frame, `text` centred below the stripe. */
bool code_cell(PageRenderer::State& s, lv_obj_t* screen, int32_t x, int32_t y, int32_t w, int32_t h,
               const char* text) {
  const Palette& c = s.colors;
  const int32_t stripe = px(2);
  lv_obj_t* cell = draw::accented_card(screen, c, x, y, w, h, c.panel, c.radius < 0 ? px(6) : c.radius,
                                       stripe, c.accent);
  if (!cell) return false;
  const int32_t font_h = lv_font_get_line_height(s.fonts.code);
  const int32_t digit_y = stripe + (h - stripe - font_h) / 2;
  lv_obj_t* digits = label(cell, text, s.fonts.code, c.foreground, 0, digit_y, w);
  if (!digits) return false;
  lv_obj_set_style_text_align(digits, LV_TEXT_ALIGN_CENTER, 0);
  return true;
}

/* The large code in the middle of the page, each character in a cell of its
 * own and a space parting two groups: something to read, not to press. One
 * cell holds a code too long for that. Where the page goes on, or -1. */
int32_t code_panel(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y) {
  const char* code = s.p->code;
  const int32_t margin = px(draw::kMargin), room = right - 2 * margin, top = y + px(6);
  const int32_t cell_h = lv_font_get_line_height(s.fonts.code) + px(12);
  const int32_t cell_w = draw::text_width("0", s.fonts.code) + px(14), gap = px(4), part = px(14);
  int32_t width = -gap;
  bool cells = false, plain = true;
  for (const char* at = code; *at; ++at) {
    width += *at == ' ' ? part : cell_w + gap;
    cells = cells || *at != ' ';
    plain = plain && static_cast<unsigned char>(*at) < 0x80;
  }
  if (!cells) return y;
  if (!plain || width > room) {
    if (!code_cell(s, screen, margin, top, room, cell_h, code)) return -1;
    return top + cell_h + px(12);
  }
  int32_t x = margin + (room - width) / 2;
  for (const char* at = code; *at; ++at) {
    const char one[2] = {*at, 0};
    if (*at != ' ' && !code_cell(s, screen, x, top, cell_w, cell_h, one)) return -1;
    x += *at == ' ' ? part : cell_w + gap;
  }
  return top + cell_h + px(12);
}

/* The progress bar, and the named step's under it; where the page goes on. */
int32_t bars(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y) {
  const Page& p = *s.p;
  const int32_t margin = px(draw::kMargin);
  const int32_t line_h = lv_font_get_line_height(s.fonts.line) + px(2);
  const int32_t bar_top = y + px(2);
  int32_t bar_bottom = bar_top + px(draw::kBarHeight);
  y += px(draw::kBarHeight) + px(6);
  const int32_t step_y = y + px(6);
  // The bar, and how far it is at its right end.
  const int32_t at = page::permille(s, s.m.progress, p.progress);
  const int32_t room = draw::percent_room(s.fonts.line);
  const int32_t over = (lv_font_get_line_height(s.fonts.line) - px(draw::kBarHeight) + 1) / 2;
  if (draw::progress_bar(s.colors, screen, margin, bar_top, right - margin - room, at,
                         page::sheen_at(s, at)) ||
      !draw::percent(s.colors, screen, s.fonts.line, right - room, bar_top, room,
                     px(draw::kBarHeight), at) ||
      (p.step_label && (!label(screen, p.step_label, s.fonts.line, s.colors.muted, margin, step_y,
                               right - margin) ||
                        draw::bar_to(s.colors, screen, margin, step_y + line_h, right - margin,
                                     page::permille(s, s.m.step, p.step_progress))))) {
    return -1;
  }
  if (p.step_label) {
    bar_bottom = step_y + line_h + px(draw::kBarHeight);
    y = bar_bottom + px(6);
  }
  const int32_t area_top = bar_top - (over > 0 ? over : 0);  // the percentage is higher than the bar
  s.next.bar.area = area(margin, area_top, right - margin, bar_bottom + (over > 0 ? over : 0) - area_top);
  return y;
}

/* The page's parts under the title, from `y` down to `bottom`. */
int body(PageRenderer::State& s, lv_obj_t* screen, int32_t width, int32_t height, int32_t right,
         int32_t y) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const int32_t margin = px(draw::kMargin);
  const Art* inline_art =
      !p.spinner && p.art && (p.art == &art::kFailure || p.art == &art::kSuccess) ? p.art : NULL;
  if (p.spinner) {
    y = wait_lines(s, screen, right, y, height);
    if (y < 0) return -1;
  } else if (inline_art) {
    const int32_t size = px(inline_art->size);
    const int32_t line_h = lv_font_get_line_height(s.fonts.line) + px(2);
    const int32_t lines_h = static_cast<int32_t>(p.line_count) * line_h;
    const int32_t block_h = lines_h > size ? lines_h : size;
    const int32_t top = y + px(6);
    if (picture(s, screen, *inline_art, margin, top + (block_h - size) / 2)) return -1;
    const int32_t shift = size + px(14);
    int32_t ly = top + (block_h - lines_h) / 2;
    s.next.lines.area = area(margin + shift, ly, right - margin - shift, lines_h);
    for (size_t i = 0; i < p.line_count && i < kPageLines; ++i, ly += line_h) {
      label(screen, p.lines[i], s.fonts.line, c.muted, margin + shift, ly, right - margin - shift);
    }
    y = top + block_h + px(6);
  } else {
    y = text_lines(s, screen, right, y);
  }
  if (p.code && p.code[0]) {
    y = code_panel(s, screen, right, y);
    if (y < 0) return -1;
  }
  if (p.countdown >= 0 && !p.custom && right > margin) {
    y = countdown(s, screen, right, y);
    if (y < 0) return -1;
  }
  if (p.progress >= 0 && right > margin) {
    y = bars(s, screen, right, y);
    if (y < 0) return -1;
  }
  // A list reaches the frame's bottom (its last row whole), a grid the margin.
  int32_t bottom = height - margin, list_bottom = height;
  if (p.hint && p.hint[0]) {
    const int32_t line_h = lv_font_get_line_height(s.fonts.line);
    const int32_t hint_y = height - margin / 2 - line_h;
    if (!label(screen, p.hint, s.fonts.line, c.muted, margin, hint_y, right - margin)) return -1;
    s.next.hint.area = area(margin, hint_y, right - margin, line_h);
    bottom = list_bottom = hint_y - px(4);
  }
  y += px(6);
  if (p.custom && p.custom->draw) {
    const DrawContext where = {screen, c, s.fonts, margin, y, right, bottom, p.focus, &s};
    s.next.custom.area = area(0, y, width, bottom - y);
    s.custom_hit = p.custom->hit;
    s.custom_context = p.custom->context;
    s.custom_area = s.next.custom.area;
    return p.custom->draw(p.custom->context, where);
  }
  if (p.items && p.list == kListRows && p.code && p.code[0] && p.item_count() <= 2) {
    const int32_t room = right - margin;
    const int32_t compact = room > px(360) ? px(360) : room;
    const int32_t list_x = margin + (room - compact) / 2;
    lv_obj_t* holder = box(screen, list_x, 0, compact + px(draw::kMargin) / 2, height, 0,
                           LV_OPA_TRANSP, 0);
    if (!holder) return -1;
    lv_obj_set_scrollable(holder, false);
    if (page::list(s, holder, compact + px(draw::kMargin) / 2, y, list_bottom)) return -1;
    s.next.list.x1 += list_x;
    s.next.list.x2 += list_x;
    s.next.cursor.area.x1 += list_x;
    s.next.cursor.area.x2 += list_x;
    for (size_t i = 0; i < s.next.rows && i < page::kSightMax; ++i) {
      s.next.row[i].area.x1 += list_x;
      s.next.row[i].area.x2 += list_x;
    }
    for (size_t i = 0; i < s.target_count; ++i) {
      s.targets[i].area.x1 += list_x;
      s.targets[i].area.x2 += list_x;
    }
    return 0;
  }
  if (p.items && (p.list == kListGrid ? page::grid(s, screen, right, y, bottom)
                                     : page::list(s, screen, right, y, list_bottom))) {
    return -1;
  }
  // The page's picture: where the list would be, or in the room under its rows.
  const Art* art = p.spinner || inline_art ? NULL : page::art_of(p);
  if (art) {
    const int32_t size = px(art->size);
    const int32_t rows = static_cast<int32_t>(p.item_count());
    const int32_t top = y + (rows ? rows * (lv_font_get_line_height(s.fonts.item) + px(8)) + px(6) : 0);
    if (bottom - top >= size && right - margin >= size &&
        picture(s, screen, *art, (margin + right - size) / 2, (top + bottom - size) / 2)) {
      return -1;
    }
  }
  return 0;
}

/* How far a page starts from its place when it comes in (density 1 pixels). */
const int32_t kEnterShift = 56;

/* The title row, then the page under it: on its way in from a side, what is
 * under the title slides in clipped clear of the left rail and fades up. */
int parts(PageRenderer::State& s, lv_obj_t* screen, int32_t width, int32_t height,
          int32_t title_right, int32_t body_right, int32_t top, int32_t y) {
  if (title_row(s, screen, title_right, top)) return -1;
  int side = 0;
  const int32_t at = page::enter_at(s, &side);
  s.shifted = at < 256;
  s.slide_at = at;
  if (!s.shifted) return body(s, screen, width, height, body_right, y);
  const int32_t clip_x = s.colors.look == kLookGlow ? px(8) : 0;
  s.slide = area(0, y - px(4), width, height - (y - px(4)));  // at rest it is not clipped
  lv_obj_t* clip = box(screen, clip_x, y - px(4), width - clip_x, height - (y - px(4)), 0,
                       LV_OPA_TRANSP, 0);
  lv_obj_t* inner = clip ? box(clip, -clip_x, -(y - px(4)), width, height, 0, LV_OPA_TRANSP, 0) : NULL;
  if (!inner) return -1;
  lv_obj_set_scrollable(clip, false);
  lv_obj_set_scrollable(inner, false);
  if (body(s, inner, width, height, body_right, y)) return -1;
  const int32_t off = side * px(kEnterShift) * (256 - at) / 256;
  lv_obj_set_style_translate_x(inner, off, 0);
  lv_obj_set_style_opa(inner, static_cast<lv_opa_t>(80 + at * 175 / 256), 0);
  return 0;
}

/* `a` and `more` around it, within the frame. */
lv_area_t grown(const lv_area_t& a, int32_t more, int32_t below, int32_t width, int32_t height) {
  lv_area_t g = a;
  g.x1 = a.x1 > more ? a.x1 - more : 0;
  g.y1 = a.y1 > more ? a.y1 - more : 0;
  g.x2 = a.x2 + more < width ? a.x2 + more : width - 1;
  g.y2 = a.y2 + more + below < height ? a.y2 + more + below : height - 1;
  return g;
}

/* Over the page: the dialog, its answers the only touch targets. */
int over(PageRenderer::State& s, lv_obj_t* screen, int32_t width, int32_t height) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  if (p.dialog) {
    lv_area_t panel = none(), bar = none(), art = none(), items[kDialogItems];
    for (size_t i = 0; i < kDialogItems; ++i) items[i] = none();
    const Dialog& d = *p.dialog;
    if (draw::dialog(c, screen, d, s.fonts.title, s.fonts.line, s.fonts.item, width, height, &panel,
                     items, &bar, page::permille(s, s.m.dialog_progress, d.progress),
                     page::rise_at(s), page::answer_at(s),
                     d.art ? static_cast<int>(page::dialog_art_frame(s, *d.art)) : -1, &art,
                     page::sheen_at(s, page::permille(s, s.m.dialog_progress, d.progress)))) {
      return -1;
    }
    if (d.art) s.next.dialog_art.area = art;
    s.target_count = 0;
    for (size_t i = 0; i < p.dialog->item_count && i < kDialogItems; ++i) {
      s.target(items[i], Hit::kDialogItem, i);
    }
    s.dialog_shown = true;
    s.dialog_panel = panel;
    // With its dark frame, and its way up into place.
    s.next.dialog.area = grown(panel, px(draw::kSoftEdge), px(draw::kDialogRise), width, height);
    s.next.dialog_bar.area = bar;
  }
  if (page::toast_text(s)) {
    if (draw::toast(c, screen, page::toast_text(s), s.fonts.line, width, height, page::toast_at(s),
                    &s.next.toast.area)) {
      return -1;
    }
  }
  if (p.badge && p.badge[0]) {
    if (draw::badge(c, screen, p.badge, s.fonts.line, width)) return -1;
    s.next.badge.area = area(width / 2, 0, width / 2, lv_font_get_line_height(s.fonts.line) + px(12));
  }
  return 0;
}

}  // namespace

void PageRenderer::State::target(const lv_area_t& a, Hit::Kind kind, size_t index) {
  if (target_count == page::kTargetsMax) return;
  page::Target& t = targets[target_count++];
  t.area = a;
  t.hit.kind = kind;
  t.hit.index = index;
}

PageRenderer::PageRenderer() : s_(new State()) {
  memset(s_, 0, sizeof(*s_));
  s_->forget = true;
}

PageRenderer::~PageRenderer() {
  delete s_;
}

void PageRenderer::invalidate() {
  s_->forget = true;
}

void PageRenderer::release() {
  surface_.release();
  s_->forget = true;
}

int PageRenderer::row_height() const {
  return s_->row_height > 0 ? s_->row_height : static_cast<int>(px(30));
}

size_t PageRenderer::rows_in_sight() const {
  return s_->rows_in_sight;
}

Hit PageRenderer::hit(int x, int y) const {
  const State& s = *s_;
  for (size_t i = 0; i < s.target_count; ++i) {
    if (page::inside(s.targets[i].area, x, y)) return s.targets[i].hit;
  }
  Hit found = {s.dialog_shown ? Hit::kDialogOutside : Hit::kNone, 0};
  if (!s.dialog_shown && s.custom_hit && page::inside(s.custom_area, x, y)) {
    const int slot = s.custom_hit(s.custom_context, x, y);
    if (slot >= 0) {
      found.kind = Hit::kSlot;
      found.index = static_cast<size_t>(slot);
    }
  }
  return found;
}

size_t PageRenderer::floating(Area* out) const {
  const page::Drawn& last = s_->last;
  const lv_area_t* const parts[] = {&last.dialog.area, &last.toast.area, &last.badge.area};
  size_t n = 0;
  for (size_t i = 0; last.valid && i < sizeof(parts) / sizeof(parts[0]); ++i) {
    const lv_area_t& a = *parts[i];
    if (a.x2 < a.x1 || a.y2 < a.y1 || a.x2 < 0 || a.y2 < 0) continue;
    const int32_t x = a.x1 > 0 ? a.x1 : 0, y = a.y1 > 0 ? a.y1 : 0;
    out[n].x = static_cast<size_t>(x);
    out[n].y = static_cast<size_t>(y);
    out[n].width = static_cast<size_t>(a.x2 - x + 1);
    out[n].height = static_cast<size_t>(a.y2 - y + 1);
    ++n;
  }
  return n;
}

bool PageRenderer::render(const Page& p, Frame& frame, Area* changed) {
  State& s = *s_;
  if (changed) *changed = Area();
  // On its way only when animate() ran for this page; else everything arrived.
  s.moving = s.m.live;
  s.m.live = false;
  if (!frame.valid() || frame.width > kMaxSide || frame.height > kMaxSide) return false;
  bool rebound = false;
  lv_display_t* display = surface_.bind(frame, p.backdrop != kBackdropPage, &rebound);
  if (!display) return false;
  // A car's panel at its full size: every size twice, fonts drawn for it.
  draw::set_density(draw::density_for(frame.width, frame.height));
  const int theme = p.theme >= 0 ? p.theme : static_cast<int>(ui::theme());
  s.p = &p;
  s.colors = draw::scaled(palette(static_cast<Theme>(theme)));
  s.fonts = fonts(language(), draw::density());
  const int32_t top = px(10);
  const int32_t body_top = top + lv_font_get_line_height(s.fonts.title) + px(6);
  size_t qx = 0, qy = 0;
  const size_t qr_scale = qr_place(p.qr, frame, body_top - px(4), &qx, &qy);
  // The page's digest: the same as last time, nothing is built or drawn.
  page::Drawn& next = s.next;
  next = page::Drawn();
  next.valid = true;
  next.layout = page::layout_key(p, frame, s.fonts, theme, qr_scale);
  size_t tab_from = 0;
  const int32_t tab_at = page::tab_slide(s, &tab_from);
  next.header.key = page::hash_value(page::hash_value(page::header_key(p), page::busy_dots(s)), tab_at);
  next.lines.key = page::lines_key(p);
  const int32_t bars_at[] = {page::permille(s, s.m.progress, p.progress),
                             page::permille(s, s.m.step, p.step_progress),
                             page::sheen_at(s, page::permille(s, s.m.progress, p.progress))};
  next.bar.key = page::hash_value(page::bar_key(p), bars_at);
  next.hint.key = page::hash_text(page::kSeed, p.hint);
  next.dialog.key = page::hash_value(page::hash_value(page::dialog_key(p), page::rise_at(s)),
                                     page::answer_at(s));
  next.dialog_art.key =
      p.dialog && p.dialog->art
          ? page::hash_value(page::kSeed, page::dialog_art_frame(s, *p.dialog->art))
          : page::kSeed;
  next.dialog_bar.key =
      p.dialog ? page::hash_value(
                     page::hash_value(page::kSeed,
                                      page::permille(s, s.m.dialog_progress, p.dialog->progress)),
                     page::sheen_at(s, page::permille(s, s.m.dialog_progress, p.dialog->progress)))
               : page::kSeed;
  next.toast.key =
      page::hash_value(page::hash_text(page::kSeed, page::toast_text(s)), page::toast_at(s));
  next.badge.key = page::hash_text(page::kSeed, p.badge);
  next.countdown.key = p.countdown >= 0 ? page::hash_value(page::kSeed, page::countdown_at(s))
                                        : page::kSeed;
  next.custom.key = p.custom ? p.custom->key : page::kSeed;
  const Art* art = page::art_of(p);
  next.art.key = art ? page::hash_value(page::hash_value(page::kSeed, art), page::art_frame(s, *art))
                     : page::kSeed;
  const uint32_t keys[] = {next.header.key, next.lines.key,  next.bar.key,
                           next.hint.key,   next.dialog.key, next.toast.key,
                           next.badge.key,  next.custom.key, qr_scale ? p.qr->key() : 0u,
                           next.art.key,    next.countdown.key};
  uint32_t digest = page::hash_value(next.layout, p.focus);
  digest = page::hash_value(digest, keys);
  digest = page::hash_value(digest, p.name_tick);
  digest = page::hash_value(digest, page::motion_key(s));
  digest = page::hash_value(digest, next.dialog_bar.key);
  next.page = page::sight_key(s, digest);
  if (!s.forget && !rebound && s.last.valid && s.last.page == next.page) return true;
  next.header.area = next.lines.area = next.bar.area = next.hint.area = none();
  next.dialog.area = next.toast.area = next.badge.area = next.custom.area = none();
  next.dialog_bar.area = next.dialog_art.area = next.cursor.area = next.art.area = none();
  next.countdown.area = none();
  for (size_t i = 0; i < page::kPlayed; ++i) {
    next.played[i].area = next.live[i].area = none();
    next.played[i].key = next.live[i].key = page::kSeed;
  }
  s.played_count = s.bar_count = 0;
  next.cursor.key = page::kSeed;
  next.list = none();
  s.target_count = 0;
  s.dialog_shown = false;
  s.dialog_panel = none();
  s.custom_hit = NULL;
  s.custom_context = NULL;
  s.custom_area = none();
  s.name_overflows = false;
  s.rows_in_sight = 0;
  page::cursor_gone(s);
  lv_obj_t* screen = lv_display_get_screen_active(display);
  const Palette& c = s.colors;
  const int32_t width = static_cast<int32_t>(frame.width);
  const int32_t height = static_cast<int32_t>(frame.height);
  const int32_t margin = px(draw::kMargin);
  const int32_t title_right = width - margin;
  const int32_t right =
      qr_scale ? static_cast<int32_t>(qx) - px(kQrFrame) - margin / 2 : title_right;
  const bool was_shifted = s.shifted;
  const int32_t slid_at = s.slide_at;
  s.shifted = false;
  s.slide_at = 256;
  {
    Building building(display);
    lv_obj_clean(screen);
    lv_obj_set_scrollable(screen, false);
    const int32_t y = body_top;
    bool error = false;
    switch (p.backdrop) {
      case kBackdropPage:
        lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
        error = draw::backdrop(c, screen, width, height, y - px(4)) ||
                draw::rule(c, screen, margin, y - px(4), title_right - margin, false) ||
                (qr_scale &&
                 qr_frame(c, screen, static_cast<int32_t>(qx), static_cast<int32_t>(qy),
                          static_cast<int32_t>((p.qr->size() + 2 * kQrQuiet) * qr_scale))) ||
                parts(s, screen, width, height, title_right, right, top, y);
        break;
      case kBackdropDim:  // over the application's own picture
        lv_obj_set_style_bg_opa(screen, LV_OPA_TRANSP, 0);
        error = !box(screen, 0, 0, width, height, 0x000000, LV_OPA_70, 0) ||
                parts(s, screen, width, height, title_right, right, top, y);
        break;
      case kBackdropNone:  // only what is over the page
        lv_obj_set_style_bg_opa(screen, LV_OPA_TRANSP, 0);
        break;
    }
    if (error || over(s, screen, width, height)) {
      s.forget = true;
      s.target_count = 0;
      return false;
    }
    lv_obj_update_layout(screen);  // positions settle before invalidation is back on
  }
  page::played_end(s);
  // A page on its way in is drawn whole when it sets off; then only what
  // slides (all that is under its title) at each step, and once more when
  // it has arrived. The title row and what is over the page have their own
  // parts.
  // Another page that sets off while one is on its way is whole as well.
  const bool whole =
      s.forget || rebound || (s.shifted && (!was_shifted || s.m.entries != s.slide_entry));
  if (s.shifted) s.slide_entry = s.m.entries;
  page::invalidate(screen, s.last, next, whole);
  if (!whole && (s.shifted || was_shifted) && s.slide_at != slid_at) {
    (void)lv_obj_invalidate_area(screen, &s.slide);
  }
  Area drawn = Area();
  surface_.refresh(&drawn);
  s.last = next;
  s.forget = false;
  if (qr_scale) {  // drawn over LVGL's pixels: again wherever LVGL drew
    const size_t side = (p.qr->size() + 2 * kQrQuiet) * qr_scale;
    const Area code = {qx, qy, side, side};
    if (whole || (!drawn.empty() && drawn.x < qx + side && qx < drawn.x + drawn.width &&
                  drawn.y < qy + side && qy < drawn.y + drawn.height)) {
      if (!p.qr->render(frame, qx, qy, qr_scale)) {
        s.forget = true;
        return false;
      }
      drawn.add(code);
    }
  }
  if (changed) *changed = drawn;
  return true;
}

}  // namespace ui
}  // namespace nbt

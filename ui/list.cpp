// SPDX-License-Identifier: MPL-2.0
/* A page's list (ui/page_state.hpp): rows under each other, the focused one
 * under the theme's cursor, a scroll bar when they do not all fit. Only the
 * rows in sight are made: a list of a thousand games costs what one of ten
 * does. The cursor is one object between the rows' bodies and their texts:
 * it slides from row to row (ui/motion.cpp). */
#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace page {
namespace {

using draw::box;
using draw::label;
using draw::px;

const int32_t kScrollbarWidth = 6, kScrollbarGap = 6, kThumbMin = 18, kLiveDot = 6, kSlideRows = 4;

/* The texts of one row in `body` (w x h): the text, its detail at the page's
 * detail column, its value at the right end; before the text of a running
 * application, its dot. */
bool row_texts(const PageRenderer::State& s, lv_obj_t* body, const Item& item, bool focus,
               int32_t w, int32_t h) {
  const Palette& c = s.colors;
  const Fonts& f = s.fonts;
  const int32_t margin = px(draw::kMargin);
  int32_t inset = draw::inset(c);
  // Where the text area ends: the same with and without the focus's mark.
  const int32_t right = w - margin / 2 - draw::inset(c) - draw::mark_room(c);
  const int32_t small_y = (h - lv_font_get_line_height(f.line)) / 2;
  int32_t text_right = right;
  if (item.flags & kItemActive) {
    const int32_t dot = px(kLiveDot);
    if (!draw::live_mark(body, inset, (h - dot) / 2, dot, dot, focus)) return false;
    inset += dot + px(8);
  }
  if (item.value && item.value[0]) {
    const int32_t limit = (right - inset) / 3, measured = draw::text_width(item.value, f.line) + px(2);
    const int32_t width = measured < limit ? measured : limit;
    lv_obj_t* value = label(body, item.value, f.line,
                            focus                         ? c.foreground
                            : (item.flags & kItemWarn) != 0 ? c.action
                                                            : c.muted,
                            right - width, small_y, width);
    if (!value) return false;
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    text_right = right - width - px(8);
  }
  if (item.detail && item.detail[0]) {
    const int32_t x = draw::inset(c) + px(s.p->detail_x);
    if (x < text_right && !label(body, item.detail, f.line, focus ? c.foreground : c.muted, x,
                                 small_y, text_right - x)) {
      return false;
    }
    text_right = x - px(8);
  }
  const bool small = (item.flags & kItemSmall) != 0;
  const uint32_t color = (!focus && item.style == kItemAction) ? c.action : c.foreground;
  label(body, item.text, small ? f.line : f.item, color, inset, small ? small_y : px(3),
        text_right - inset);
  return true;
}

/* The scroll bar's thumb in its track: never shorter than a finger's width. */
bool thumb(const Palette& c, lv_obj_t* screen, int32_t x, int32_t y, int32_t width, int32_t list_h,
           int32_t total, int32_t scroll) {
  const int32_t least = px(kThumbMin) < list_h ? px(kThumbMin) : list_h;
  const int32_t fair = static_cast<int32_t>(static_cast<int64_t>(list_h) * list_h / total);
  const int32_t length = fair > least ? fair : least;
  const int32_t travel = list_h - length, range = total - list_h;
  const int32_t at =
      range > 0 ? static_cast<int32_t>(static_cast<int64_t>(travel) * scroll / range) : 0;
  return box(screen, x, y + at, width, length, c.muted, LV_OPA_COVER, draw::corner(c, width)) !=
         NULL;
}

}  // namespace

int list(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y, int32_t bottom) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const size_t count = p.item_count();
  const int32_t row_h = lv_font_get_line_height(s.fonts.item) + px(8), body_h = row_h - px(2);
  const int32_t margin = px(draw::kMargin), bar = px(kScrollbarWidth), gap = px(kScrollbarGap);
  s.row_height = row_h;
  size_t rows = y < bottom ? static_cast<size_t>((bottom - y) / row_h) : 0;
  rows = rows > count ? count : rows;
  s.rows_in_sight = rows;
  if (!rows || right <= margin / 2 + 2 * margin + bar + gap) return 0;
  const bool overflow = rows < count, tiles = c.look == kLookTiles;
  const int32_t gutter = draw::gutter(c);  // left of the rows: the focused one's mark
  const int32_t row_w = right - gutter - (overflow ? bar + gap : 0);
  const int32_t list_h = static_cast<int32_t>(rows) * row_h;
  const int32_t total = static_cast<int32_t>(count) * row_h;
  // The scroll: kept while it is the same list, then just enough to show the focus.
  const uint32_t title = hash_text(kSeed, p.title);
  int32_t scroll = overflow && title == s.list_title && count == s.list_count && rows == s.list_rows
                       ? s.list_scroll
                       : 0;
  if (p.focus < count) {
    const int32_t top = static_cast<int32_t>(p.focus) * row_h;
    if (top < scroll) scroll = top;
    if (top + row_h > scroll + list_h) scroll = top + row_h - list_h;
  }
  scroll = scroll > total - list_h ? total - list_h : scroll < 0 ? 0 : scroll;
  if (overflow &&
      (!box(screen, right - bar, y, bar, list_h, c.track, LV_OPA_COVER, draw::corner(c, bar)) ||
       !thumb(c, screen, right - bar, y, bar, list_h, total, scroll))) {
    return -1;
  }
  // The rows' box cuts what is out of sight; they stand in it where the
  // scroll puts them, the cursor between their bodies and their texts.
  lv_obj_t* list = box(screen, 0, y, right, list_h, 0, LV_OPA_TRANSP, 0);
  if (!list) return -1;
  lv_obj_set_scrollable(list, false);
  const size_t first = static_cast<size_t>(scroll / row_h);
  size_t last = static_cast<size_t>((scroll + list_h + row_h - 1) / row_h);
  last = last > count ? count : last;
  Drawn& d = s.next;
  d.list = area(0, y, right, list_h);
  d.scroll = scroll;
  d.first = first;
  d.rows = last - first < kSightMax ? last - first : kSightMax;
  bool picked = false, action = false;
  for (size_t i = first; i < first + d.rows; ++i) {  // the bodies: a tile, a running or moving row
    Item item = Item();
    p.items->get(i, item);
    const bool moving = i == p.focus && (item.flags & kItemPicked);
    const int32_t top = static_cast<int32_t>(i) * row_h - scroll;
    if (i == p.focus) {
      picked = moving;
      action = item.style == kItemAction;
    }
    if (moving || (item.flags & kItemActive)) {
      if (!draw::active_row(c, list, gutter, top, row_w, body_h, moving, moving)) return -1;
    } else if (tiles && !draw::row(c, list, gutter, top, row_w, body_h, false, false)) {
      return -1;
    }
    if (i != p.focus && i + 1 != p.focus &&
        draw::rule(c, list, gutter + margin / 2, top + row_h - px(1), row_w - margin, true)) {
      return -1;
    }
  }
  if (p.focus >= first && p.focus < first + d.rows && !picked) {
    // In the list's own coordinates, so that it slides on while the rows scroll.
    lv_opa_t opa = LV_OPA_COVER;
    const lv_area_t to = area(0, static_cast<int32_t>(p.focus) * row_h, gutter + row_w, row_h);
    const lv_area_t at = cursor_place(s, hash_value(title, count), to, kSlideRows * row_h, &opa);
    lv_obj_t* line = box(list, at.x1, at.y1 - scroll, gutter + row_w, row_h, 0, LV_OPA_TRANSP, 0);
    lv_obj_t* body = line ? draw::row(c, line, gutter, 0, row_w, body_h, true, action) : NULL;
    if (!body || draw::mark(c, line, body, row_w, body_h) ||
        draw::hold_line(c, body, row_w, body_h, hold_at(s))) {
      return -1;
    }
    lv_obj_set_scrollable(line, false);
    lv_obj_set_style_opa(line, opa, 0);
    d.cursor.area = area(0, y + at.y1 - scroll, right, row_h);
    if (d.cursor.area.y1 < d.list.y1) d.cursor.area.y1 = d.list.y1;
    if (d.cursor.area.y2 > d.list.y2) d.cursor.area.y2 = d.list.y2;
    d.cursor.key =
        hash_value(hash_value(hash_value(hash_value(kSeed, at.y1), opa), action), hold_at(s));
  } else {
    cursor_gone(s);
  }
  for (size_t i = first; i < first + d.rows; ++i) {  // the texts, over the cursor
    Item item = Item();
    p.items->get(i, item);
    const int32_t top = static_cast<int32_t>(i) * row_h - scroll;
    lv_obj_t* texts = box(list, gutter, top, row_w, body_h, 0, LV_OPA_TRANSP, 0);
    if (!texts || !row_texts(s, texts, item, i == p.focus, row_w, body_h)) return -1;
    lv_obj_set_scrollable(texts, false);
    Region& r = d.row[i - first];
    r.area = area(0, y + top, right, row_h);
    if (r.area.y1 < d.list.y1) r.area.y1 = d.list.y1;
    if (r.area.y2 > d.list.y2) r.area.y2 = d.list.y2;
    r.key = item_key(p, item, i);
    s.target(r.area, Hit::kSlot, i);
  }
  s.list_scroll = scroll;
  s.list_title = title;
  s.list_count = count;
  s.list_rows = rows;
  return 0;
}

uint32_t sight_key(const PageRenderer::State& s, uint32_t h) {
  const Page& p = *s.p;
  const size_t count = p.item_count();
  for (size_t i = s.last.first; i < s.last.first + s.last.rows && i < count; ++i) {
    Item item = Item();
    p.items->get(i, item);
    h = hash_value(h, item_key(p, item, i));
  }
  return h;
}

}  // namespace page
}  // namespace ui
}  // namespace nbt

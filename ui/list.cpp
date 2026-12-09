// SPDX-License-Identifier: MPL-2.0
/* A page's list (ui/page_state.hpp): rows under each other, the focused one
 * under the theme's cursor, a scroll bar when they do not all fit. Only the
 * rows in sight are made: a list of a thousand games costs what one of ten
 * does. A box as tall as all the rows stands in for those out of sight, so
 * LVGL's scroll bar is that of a list that made every row and scrolled (NBT
 * Manager's before it drew with the kit: the same pixels). */
#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace page {
namespace {

using draw::box;
using draw::label;
using draw::px;

const int32_t kScrollbarWidth = 6, kScrollbarGap = 6;

/* The texts of one row in `body` (w x h): the text, its detail at the page's
 * detail column, its value at the right end. */
bool row_texts(const PageRenderer::State& s, lv_obj_t* body, const Item& item, bool focus,
               int32_t w, int32_t h) {
  const Palette& c = s.colors;
  const Fonts& f = s.fonts;
  const int32_t inset = draw::inset(c), margin = px(draw::kMargin);
  const int32_t right = w - margin / 2 - inset;  // where the text area ends
  const int32_t small_y = (h - lv_font_get_line_height(f.line)) / 2;
  int32_t text_right = right;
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
    const int32_t x = inset + px(s.p->detail_x);
    if (x < text_right &&
        !label(body, item.detail, f.line, focus ? c.foreground : c.muted, x, small_y, text_right - x)) {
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

}  // namespace

int list(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t y, int32_t bottom) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const size_t count = p.item_count();
  const int32_t row_h = lv_font_get_line_height(s.fonts.item) + px(8);
  const int32_t margin = px(draw::kMargin), bar = px(kScrollbarWidth), gap = px(kScrollbarGap);
  s.row_height = row_h;
  size_t rows = y < bottom ? static_cast<size_t>((bottom - y) / row_h) : 0;
  rows = rows > count ? count : rows;
  s.rows_in_sight = rows;
  if (!rows || right <= margin / 2 + 2 * margin + bar + gap) return 0;
  const bool overflow = rows < count;
  const int32_t gutter = draw::gutter(c);  // left of the rows: the focused one's mark
  const int32_t row_w = right - gutter - (overflow ? bar + gap : 0);
  const int32_t list_h = static_cast<int32_t>(rows) * row_h;
  const int32_t total = static_cast<int32_t>(count) * row_h;
  if (overflow && !box(screen, right - bar, y, bar, list_h, c.track, LV_OPA_COVER, draw::corner(c, bar))) {
    return -1;
  }
  lv_obj_t* list = box(screen, 0, y, right, list_h, 0, LV_OPA_TRANSP, 0);
  if (!list) return -1;
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, overflow ? LV_SCROLLBAR_MODE_ON : LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_width(list, bar, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_right(list, 0, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_ver(list, 0, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(list, lv_color_hex(c.muted), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(list, draw::corner(c, bar), LV_PART_SCROLLBAR);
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
  const size_t first = static_cast<size_t>(scroll / row_h);
  size_t last = static_cast<size_t>((scroll + list_h + row_h - 1) / row_h);
  last = last > count ? count : last;
  if (overflow && !box(list, 0, 0, 1, total, 0, LV_OPA_TRANSP, 0)) return -1;  // all the rows' height
  Drawn& d = s.next;
  d.list = area(0, y, right, list_h);
  d.scroll = scroll;
  d.first = first;
  d.rows = last - first < kSightMax ? last - first : kSightMax;
  for (size_t i = first; i < first + d.rows; ++i) {
    Item item = Item();
    p.items->get(i, item);
    const bool focus = i == p.focus, moving = focus && (item.flags & kItemPicked);
    const int32_t top = static_cast<int32_t>(i) * row_h;
    lv_obj_t* line = box(list, 0, top, gutter + row_w, row_h, 0, LV_OPA_TRANSP, 0);
    lv_obj_t* body =
        !line ? NULL
        : moving || (item.flags & kItemActive)
            ? draw::active_row(c, line, gutter, 0, row_w, row_h - px(2), focus, moving)
            : draw::row(c, line, gutter, 0, row_w, row_h - px(2), focus, item.style == kItemAction);
    if (!body || (focus ? draw::mark(c, line, body, row_w, row_h - px(2))
                        : (i + 1 != p.focus && draw::rule(c, line, gutter + margin / 2, row_h - px(1),
                                                          row_w - margin, true)))) {
      return -1;
    }
    lv_obj_set_scrollable(line, false);
    if (!row_texts(s, body, item, focus, row_w, row_h - px(2))) return -1;
    Region& r = d.row[i - first];
    r.area = area(0, y + top - scroll, right, row_h);
    if (r.area.y1 < d.list.y1) r.area.y1 = d.list.y1;
    if (r.area.y2 > d.list.y2) r.area.y2 = d.list.y2;
    r.key = item_key(p, item, i);
    s.target(r.area, Hit::kSlot, i);
  }
  lv_obj_update_layout(list);
  lv_obj_scroll_to_y(list, scroll, LV_ANIM_OFF);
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

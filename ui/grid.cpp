// SPDX-License-Identifier: MPL-2.0
/* A page's grid of tiles and the title row's tabs, gear and link (ui/page_state.hpp),
 * as NBT Manager's application menu shows them: a picture and a name per tile,
 * two rows in sight, the focused tile's name scrolling when too long. */
#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace page {
namespace {

using draw::box;
using draw::label;
using draw::px;

const uint32_t kLetter = 0x353c48, kGear = 0xa9abae;

/* Columns for `count` tiles: all in one row up to five. */
size_t columns_for(size_t count) {
  return count == 0 ? 1u : count < 5 ? count : 5u;
}

bool gear(lv_obj_t* button, int32_t width, int32_t height) {
  const int32_t x = width / 2, y = height / 2;
  const int32_t offsets[][2] = {{0, -6}, {0, 6}, {-6, 0}, {6, 0}, {-4, -4}, {4, -4}, {-4, 4}, {4, 4}};
  for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
    if (!box(button, x + px(offsets[i][0] - 2), y + px(offsets[i][1] - 2), px(4), px(4), kGear,
             LV_OPA_COVER, px(1))) {
      return false;
    }
  }
  lv_obj_t* ring = box(button, x - px(6), y - px(6), px(12), px(12), 0, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
  if (!ring) return false;
  lv_obj_set_style_border_width(ring, px(3), 0);
  lv_obj_set_style_border_color(ring, lv_color_hex(kGear), 0);
  lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
  return true;
}

bool tile_content(PageRenderer::State& s, lv_obj_t* tile, const Item& item, size_t index,
                  int32_t width, int32_t height) {
  const Palette& c = s.colors;
  const Fonts& f = s.fonts;
  const Page& p = *s.p;
  const int32_t art = px(36), inset = px(6), gap = px(4);
  const int32_t line = lv_font_get_line_height(f.item);
  const int32_t top = (height - art - gap - line) / 2, left = (width - art) / 2;
  if (item.icon) {
    lv_obj_t* image = lv_image_create(tile);
    if (!image) return false;
    lv_image_set_src(image, item.icon);
    lv_obj_set_pos(image, left, top);
  } else {
    const char first = item.text ? item.text[0] : 0;  // names start with ASCII
    const char upper = first >= 'a' && first <= 'z' ? static_cast<char>(first - 'a' + 'A') : first;
    const char initial[] = {upper, 0};
    lv_obj_t* fallback = box(tile, left, top, art, art, kLetter, LV_OPA_COVER, px(5));
    lv_obj_t* mark =
        fallback ? label(fallback, initial, f.item, c.foreground, 0, (art - line) / 2, art) : NULL;
    if (!mark && initial[0]) return false;
    if (mark) lv_obj_set_style_text_align(mark, LV_TEXT_ALIGN_CENTER, 0);
  }
  const int32_t room = width - 2 * inset, label_w = draw::text_width(item.text, f.item);
  if (index == p.focus) s.name_overflows = label_w > room;
  lv_obj_t* clip = box(tile, inset, top + art + gap, room, line, 0, LV_OPA_TRANSP, 0);
  if (!clip) return false;
  lv_obj_set_scrollable(clip, false);
  const bool scroll = index == p.focus && label_w > room;
  const int32_t offset = scroll ? (label_w - room) * static_cast<int32_t>(p.name_tick) / 40 : 0;
  lv_obj_t* name = label(clip, item.text, f.item, c.foreground, -offset, 0, scroll ? label_w + 1 : room);
  if (!name) return false;
  if (label_w <= room) lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
  return true;
}

}  // namespace

int32_t header_controls(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const lv_font_t* font = s.fonts.line;
  const Header& hd = p.header;
  if (!hd.gear && !hd.tab_count && !link_width(hd.link)) return 0;
  const int32_t height = lv_font_get_line_height(font) + px(6), side = height + px(2);
  const int32_t y = top + px(1);
  int32_t x = right;
  if (link_width(hd.link)) {
    x -= link_width(hd.link);
    if (link_icon(c, screen, hd.link, x, y, height)) return -1;
    x -= px(12);
  }
  if (hd.gear) {
    x -= side;
    lv_obj_t* cog = draw::row(c, screen, x, y, side, height, p.focus == p.gear_slot(), false);
    if (!cog || !gear(cog, side, height)) return -1;
    s.target(area(x, y, side, height), Hit::kSlot, p.gear_slot());
    x -= px(5);
  }
  const size_t tabs = hd.tab_count < kHeaderTabs ? hd.tab_count : kHeaderTabs;
  const size_t lit = tabs ? (hd.tab + 1) % tabs : 0;
  for (size_t n = tabs; n-- > 0;) {
    const bool current = n == hd.tab;
    const char* name = hd.tabs[n] ? hd.tabs[n] : "";
    const int32_t width = draw::text_width(name, font) + px(12);
    x -= width;
    lv_obj_t* part = draw::row(c, screen, x, y, width, height,
                               !current && n == lit && p.focus == p.tabs_slot(), false);
    lv_obj_t* caption =
        part ? label(part, name, font, current ? c.foreground : c.muted, px(6), px(3), width - px(10))
             : NULL;
    if ((!caption && name[0]) ||
        (current && !box(part, 0, height - px(1), width, px(1), c.accent, LV_OPA_COVER, 0))) {
      return -1;
    }
    if (!current) s.target(area(x, y, width, height), Hit::kTab, n);
  }
  return right - x + px(6);
}

int grid(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top, int32_t bottom) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const size_t count = p.item_count();
  if (!count) return 0;
  const int32_t left = draw::gutter(c), gap = px(2);
  const size_t columns = columns_for(count);
  const size_t rows = (count + columns - 1) / columns, visible = rows < 2 ? rows : 2;
  if (count != s.last_tiles || s.first_row + visible > rows) s.first_row = 0;
  s.last_tiles = count;
  if (p.focus < count) {
    const size_t focus_row = p.focus / columns;
    if (focus_row < s.first_row) {
      s.first_row = focus_row;
    } else if (focus_row >= s.first_row + visible) {
      s.first_row = focus_row - visible + 1;
    }
  }
  s.rows_in_sight = visible;
  const int32_t row_count = static_cast<int32_t>(visible), col_count = static_cast<int32_t>(columns);
  const int32_t height = bottom - top, width = right - left;
  if (height < px(46) * row_count || width <= gap * col_count) return 0;
  s.row_height = height / row_count;
  const int32_t bar = visible < rows ? px(4) : 0;
  const int32_t usable_w = width + gap - (bar ? bar + px(4) : 0), usable_h = height + gap;
  Drawn& d = s.next;
  d.list = area(left, top, width, height);
  d.scroll = static_cast<int32_t>(s.first_row);
  d.first = s.first_row * columns;
  d.rows = visible * columns < kSightMax ? visible * columns : kSightMax;
  for (size_t i = 0; i < d.rows; ++i) d.row[i].area = none();
  if (bar) {
    const int32_t total = static_cast<int32_t>(rows), x = right - bar;
    const int32_t y = top + height * static_cast<int32_t>(s.first_row) / total;
    if (!box(screen, x, top, bar, height, c.track, LV_OPA_COVER, draw::corner(c, bar)) ||
        !box(screen, x, y, bar, height * row_count / total, c.muted, LV_OPA_COVER, draw::corner(c, bar))) {
      return -1;
    }
  }
  for (size_t slot = 0; slot < d.rows; ++slot) {
    const size_t index = slot + d.first;
    const int32_t col = static_cast<int32_t>(slot % columns), row = static_cast<int32_t>(slot / columns);
    const int32_t x = left + usable_w * col / col_count, y = top + usable_h * row / row_count;
    const int32_t w = left + usable_w * (col + 1) / col_count - x - gap;
    const int32_t h = top + usable_h * (row + 1) / row_count - y - gap;
    Item item = Item();
    const bool present = index < count;
    if (present) p.items->get(index, item);
    const bool focus = present && index == p.focus;
    const bool moving = focus && (item.flags & kItemPicked), active = item.flags & kItemActive;
    lv_obj_t* tile = active || moving ? draw::active_row(c, screen, x, y, w, h, focus, moving)
                     : focus          ? draw::row(c, screen, x, y, w, h, true, false)
                                      : box(screen, x, y, w, h, c.panel, LV_OPA_COVER, draw::corner(c, h));
    if (!tile) return -1;
    lv_obj_set_scrollable(tile, false);
    if (present) {
      if (!tile_content(s, tile, item, index, w, h)) return -1;
      d.row[slot].area = area(x, y, w, h);
      d.row[slot].key = item_key(p, item, index);
      s.target(d.row[slot].area, Hit::kSlot, index);
    }
  }
  return 0;
}

}  // namespace page
}  // namespace ui
}  // namespace nbt

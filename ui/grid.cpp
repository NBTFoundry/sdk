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

const int32_t kArt = 48, kLiveDot = 7;

/* Columns for `count` tiles: 5 across on wide panels, 3 on 800x480 / narrow. */
size_t max_columns(int32_t width) {
  return width < px(500) ? 3u : 5u;
}

size_t columns_for(size_t count, int32_t width) {
  const size_t limit = max_columns(width);
  return count == 0 ? 1u : count < limit ? count : limit;
}

/* Any visible tile is picked up for reordering: dim inactive header controls. */
bool any_picked(const Page& p) {
  if (p.focus >= p.item_count()) return false;
  Item item = Item();
  p.items->get(p.focus, item);
  return (item.flags & kItemPicked) != 0;
}

// A cog's eight teeth, from its ring outwards: LVGL keeps a line's points,
// one array per tooth and density.
const lv_point_precise_t kTeeth[8][2] = {
    {{8, 0}, {8, 3}}, {{8, 13}, {8, 16}},   {{0, 8}, {3, 8}},   {{13, 8}, {16, 8}},
    {{2, 2}, {4, 4}}, {{12, 12}, {14, 14}}, {{14, 2}, {12, 4}}, {{4, 12}, {2, 14}}};
const lv_point_precise_t kTeeth2[8][2] = {
    {{16, 0}, {16, 6}}, {{16, 26}, {16, 32}}, {{0, 16}, {6, 16}}, {{26, 16}, {32, 16}},
    {{5, 5}, {9, 9}},   {{23, 23}, {27, 27}}, {{27, 5}, {23, 9}}, {{9, 23}, {5, 27}}};

/* A cog 16 wide in the middle of `button`: a ring and its teeth. */
bool gear(lv_obj_t* button, int32_t width, int32_t height, uint32_t color) {
  const int32_t side = px(16), x = (width - side) / 2, y = (height - side) / 2;
  for (size_t i = 0; i < 8; ++i) {
    lv_obj_t* tooth = lv_line_create(button);
    if (!tooth) return false;
    lv_line_set_points(tooth, draw::density() >= 2 ? kTeeth2[i] : kTeeth[i], 2);
    lv_obj_set_pos(tooth, x, y);
    lv_obj_set_style_line_width(tooth, px(3), 0);
    lv_obj_set_style_line_color(tooth, lv_color_hex(color), 0);
  }
  lv_obj_t* ring =
      box(button, x + px(3), y + px(3), px(10), px(10), 0, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
  if (!ring) return false;
  lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(ring, px(3), 0);
  lv_obj_set_style_border_color(ring, lv_color_hex(color), 0);
  lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
  return true;
}

/* A tile's picture and name in `tile` (width x height), over its body or the
 * cursor: the picture or the name's first letter, the name in the smaller
 * font when the larger does not fit; a running application's bar under it. */
bool tile_content(PageRenderer::State& s, lv_obj_t* tile, const Item& item, size_t index,
                  int32_t width, int32_t height) {
  const Palette& c = s.colors;
  const Fonts& f = s.fonts;
  const Page& p = *s.p;
  const bool focus = index == p.focus;
  const int32_t art = px(kArt), inset = px(6), gap = px(4);
  const int32_t line = lv_font_get_line_height(f.item);
  const int32_t top = (height - art - gap - line) / 2, left = (width - art) / 2;
  if (item.icon) {
    const lv_image_dsc_t* picture = static_cast<const lv_image_dsc_t*>(item.icon);
    lv_obj_t* image = lv_image_create(tile);
    if (!image) return false;
    lv_image_set_src(image, picture);  // any size: in the middle of its place
    lv_obj_set_pos(image, left + (art - static_cast<int32_t>(picture->header.w)) / 2,
                   top + (art - static_cast<int32_t>(picture->header.h)) / 2);
  } else {
    if (!draw::fallback_icon(tile, c, f.title, left, top, art, item.text)) return false;
  }
  const int32_t room = width - 2 * inset;
  const bool fits = draw::text_width(item.text, f.item) <= room;
  const lv_font_t* font = fits || draw::text_width(item.text, f.line) > room ? f.item : f.line;
  const int32_t label_w = draw::text_width(item.text, font), font_h = lv_font_get_line_height(font);
  if (focus) s.name_overflows = label_w > room;
  lv_obj_t* clip = box(tile, inset, top + art + gap, room, line, 0, LV_OPA_TRANSP, 0);
  if (!clip) return false;
  lv_obj_set_scrollable(clip, false);
  const bool scroll = focus && label_w > room;
  const int32_t offset = scroll ? (label_w - room) * static_cast<int32_t>(p.name_tick) / 40 : 0;
  lv_obj_t* name = label(clip, item.text, font, c.foreground, -offset, (line - font_h) / 2,
                         scroll ? label_w + 1 : room);
  if (!name) return false;
  if (label_w <= room) lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
  if (item.flags & kItemActive) {
    const int32_t dot = px(kLiveDot);
    lv_obj_t* badge =
        box(tile, width - dot - px(8), px(8), dot, dot, draw::kLive, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    if (!badge) return false;
    if (focus) {
      lv_obj_set_style_border_color(badge, lv_color_white(), 0);
      lv_obj_set_style_border_width(badge, px(1), 0);
      lv_obj_set_style_border_opa(badge, LV_OPA_COVER, 0);
    }
  }
  if (focus && (item.flags & kItemPicked)) {
    const int32_t cy = (height - px(12)) / 2;
    if ((index > 0 && draw::chevron(tile, px(8), cy, c.foreground, true)) ||
        (index + 1 < p.item_count() && draw::chevron(tile, width - px(13), cy, c.foreground, false))) {
      return false;
    }
  }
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
  const int32_t y = top + px(1), radius = draw::corner(c, height);
  const bool dimmed = any_picked(p);
  int32_t x = right;
  if (link_width(hd.link)) {
    x -= link_width(hd.link);
    if (link_icon(c, screen, hd.link, x, y, height)) return -1;
    x -= px(12);
  }
  if (hd.gear) {
    x -= side;
    const bool gear_focus = p.focus == p.gear_slot();
    lv_obj_t* cog = gear_focus ? draw::row(c, screen, x, y, side, height, true, false)
                               : box(screen, x, y, side, height, c.panel, LV_OPA_COVER, radius);
    if (!cog || !gear(cog, side, height, gear_focus ? c.foreground : c.muted)) return -1;
    if (!gear_focus) {
      lv_obj_set_style_border_color(cog, lv_color_hex(c.rule), 0);
      lv_obj_set_style_border_width(cog, px(1), 0);
      lv_obj_set_style_border_opa(cog, LV_OPA_COVER, 0);
    }
    if (dimmed) lv_obj_set_style_opa(cog, LV_OPA_40, 0);
    s.target(area(x, y, side, height), Hit::kSlot, p.gear_slot());
    x -= px(8);
  }
  // The tabs: one box, the current one raised in it over the accent's line;
  // focused, the cursor is on the one a push shows next and the active line hides.
  const size_t tabs = hd.tab_count < kHeaderTabs ? hd.tab_count : kHeaderTabs;
  const size_t lit = tabs ? (hd.tab + 1) % tabs : 0;
  const bool tabs_focus = p.focus == p.tabs_slot();
  const int32_t tabs_right = x;
  int32_t tab_x[kHeaderTabs], tab_w[kHeaderTabs];
  for (size_t n = tabs; n-- > 0;) {
    tab_w[n] = draw::text_width(hd.tabs[n] ? hd.tabs[n] : "", font) + px(16);
    tab_x[n] = x -= tab_w[n];
  }
  lv_obj_t* group = NULL;
  if (tabs) {
    group = box(screen, x, y, tabs_right - x, height, c.panel, LV_OPA_COVER, radius);
    if (!group) return -1;
    lv_obj_set_scrollable(group, false);
    if (radius > 0) lv_obj_set_style_clip_corner(group, true, 0);
    if (dimmed) lv_obj_set_style_opa(group, LV_OPA_40, 0);
  }
  if (tabs && hd.tab < tabs) {  // the current one's box, on its way from the tab it left
    size_t from = 0;
    const int32_t at = tab_slide(s, &from);
    int32_t box_x = tab_x[hd.tab] - x, box_w = tab_w[hd.tab];
    if (at < 256 && from < tabs) {
      box_x = (tab_x[from] - x) + (box_x - (tab_x[from] - x)) * at / 256;
      box_w = tab_w[from] + (box_w - tab_w[from]) * at / 256;
    }
    lv_obj_t* raised = box(group, box_x, 0, box_w, height, c.track, LV_OPA_COVER, 0);
    if (!raised) return -1;
    lv_obj_set_scrollable(raised, false);
    lv_obj_set_style_bg_color(raised, lv_color_mix(lv_color_white(), lv_color_hex(c.track),
                                                 c.look == kLookFlat ? 8 : 26), 0);
    if (c.look == kLookFlat) lv_obj_set_style_radius(raised, radius, 0);
    if (!tabs_focus && !box(raised, 0, height - px(2), box_w, px(2), c.accent, LV_OPA_COVER, 0)) {
      return -1;
    }
  }
  const int32_t caption_y = (height - lv_font_get_line_height(font)) / 2;
  for (size_t n = 0; n < tabs; ++n) {
    const bool current = n == hd.tab, cursor = !current && n == lit && tabs_focus;
    const char* name = hd.tabs[n] ? hd.tabs[n] : "";
    lv_obj_t* part = cursor
                         ? draw::row(c, group, tab_x[n] - x, 0, tab_w[n], height, true, false)
                         : box(group, tab_x[n] - x, 0, tab_w[n], height, 0, LV_OPA_TRANSP, 0);
    if (!part) return -1;
    lv_obj_set_scrollable(part, false);
    lv_obj_t* caption =
        label(part, name, font, current || cursor ? c.foreground : c.muted, 0, caption_y, tab_w[n]);
    if (!caption && name[0]) return -1;
    if (caption) lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    if (!current) s.target(area(tab_x[n], y, tab_w[n], height), Hit::kTab, n);
  }
  // The Sport segmented control already has a rounded surface and a
  // selected segment; a second perimeter competes with the focus marker.
  if (tabs && c.look != kLookFlat) {
    lv_obj_t* frame = box(screen, x, y, tabs_right - x, height, 0, LV_OPA_TRANSP, radius);
    if (!frame) return -1;
    lv_obj_set_style_border_color(frame, lv_color_hex(c.rule), 0);
    lv_obj_set_style_border_width(frame, px(1), 0);
    lv_obj_set_style_border_opa(frame, LV_OPA_COVER, 0);
    if (dimmed) lv_obj_set_style_opa(frame, LV_OPA_40, 0);
  }
  return right - x + px(6);
}

int grid(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top, int32_t bottom) {
  const Page& p = *s.p;
  const Palette& c = s.colors;
  const size_t count = p.item_count();
  if (!count) return 0;
  // Sport aligns the tile edges with its title and right-side controls.
  const int32_t left = c.look == kLookFlat ? px(draw::kMargin) : draw::gutter(c);
  const int32_t gap = px(c.look == kLookFlat ? 5 : 2);
  const int32_t width = right - left, height = bottom - top;
  const size_t limit = max_columns(width), columns = columns_for(count, width);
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
  if (height < px(46) * row_count || width <= gap * col_count) return 0;
  const int32_t bar = visible < rows ? px(4) : 0;
  const int32_t usable_w = width + gap - (bar ? bar + px(4) : 0), usable_h = height + gap;
  // Cap single-row / small-count tiles so 1-3 apps do not stretch into billboards.
  int32_t grid_w = usable_w, grid_h = usable_h, origin_x = left, origin_y = top;
  if (count < limit && !bar) {
    const int32_t min_tile = px(110), cap_col = limit < 4 ? limit : 4;
    const int32_t max_tile_w = usable_w / static_cast<int32_t>(cap_col) > min_tile
                                   ? usable_w / static_cast<int32_t>(cap_col)
                                   : min_tile;
    const int32_t capped_w = col_count * max_tile_w;
    if (capped_w < grid_w) {
      origin_x = left + (grid_w - capped_w) / 2;
      grid_w = capped_w;
    }
  }
  if (visible == 1 && height >= px(100)) {
    const int32_t max_row_h = (usable_h * 58) / 100;
    if (max_row_h < grid_h) {
      origin_y = top + (grid_h - max_row_h) / 2;
      grid_h = max_row_h;
    }
  }
  s.row_height = grid_h / row_count;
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
  // The tiles' bodies, the cursor (or picked tile) sliding under the pictures.
  lv_area_t places[kSightMax];
  lv_area_t focused = none();
  bool cursor = false, picked = false;
  for (size_t slot = 0; slot < d.rows; ++slot) {
    const size_t index = slot + d.first;
    const int32_t col = static_cast<int32_t>(slot % columns), row = static_cast<int32_t>(slot / columns);
    const int32_t x = origin_x + grid_w * col / col_count, y = origin_y + grid_h * row / row_count;
    const int32_t w = origin_x + grid_w * (col + 1) / col_count - x - gap;
    const int32_t h = origin_y + grid_h * (row + 1) / row_count - y - gap;
    places[slot] = area(x, y, w, h);
    Item item = Item();
    const bool present = index < count;
    if (present) p.items->get(index, item);
    const bool focus = present && index == p.focus;
    const bool moving = focus && (item.flags & kItemPicked), active = item.flags & kItemActive;
    if (!present) continue;  // an empty place: nothing there
    if (moving) {
      focused = places[slot];
      cursor = picked = true;
      continue;
    }
    lv_obj_t* tile = active ? draw::active_row(c, screen, x, y, w, h, false, false)
                            : box(screen, x, y, w, h, c.panel, LV_OPA_COVER, draw::corner(c, h));
    if (!tile) return -1;
    lv_obj_set_scrollable(tile, false);
    if (focus) {
      focused = places[slot];
      cursor = true;
    }
  }
  if (cursor) {
    lv_opa_t opa = LV_OPA_COVER;
    const int32_t w = focused.x2 - focused.x1 + 1, h = focused.y2 - focused.y1 + 1;
    uint32_t space = hash_value(hash_text(kSeed, p.title), count);
    space = hash_value(space, s.first_row);
    const lv_area_t at = cursor_place(s, space, focused, (w > h ? w : h) + 2 * gap, &opa);
    lv_obj_t* body = picked ? draw::active_row(c, screen, at.x1, at.y1, w, h, true, true)
                            : draw::row(c, screen, at.x1, at.y1, w, h, true, false);
    if (!body || (!picked && draw::hold_line(c, body, w, h, hold_at(s), p.hold_warn))) return -1;
    lv_obj_set_style_opa(body, opa, 0);
    d.cursor.area = at;
    d.cursor.key =
        hash_value(hash_value(hash_value(hash_value(hash_value(kSeed, at.x1), at.y1), opa), picked),
                   hold_at(s) + (p.hold_warn ? 512 : 0));
  } else {
    cursor_gone(s);
  }
  for (size_t slot = 0; slot < d.rows; ++slot) {
    const size_t index = slot + d.first;
    if (index >= count) continue;
    const lv_area_t& a = places[slot];
    const int32_t w = a.x2 - a.x1 + 1, h = a.y2 - a.y1 + 1;
    Item item = Item();
    p.items->get(index, item);
    lv_obj_t* content = box(screen, a.x1, a.y1, w, h, 0, LV_OPA_TRANSP, 0);
    if (!content) return -1;
    lv_obj_set_scrollable(content, false);
    if (!tile_content(s, content, item, index, w, h)) return -1;
    d.row[slot].area = a;
    d.row[slot].key = item_key(p, item, index);
    s.target(a, Hit::kSlot, index);
  }
  return 0;
}

}  // namespace page
}  // namespace ui
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
/* The digests of a page's parts and what a change of them redraws
 * (ui/page_state.hpp). */
#include <string.h>

#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace page {
namespace {

bool same_area(const lv_area_t& a, const lv_area_t& b) {
  return a.x1 == b.x1 && a.y1 == b.y1 && a.x2 == b.x2 && a.y2 == b.y2;
}

void redraw_area(lv_obj_t* screen, const lv_area_t& a) {
  if (a.x1 <= a.x2 && a.y1 <= a.y2) (void)lv_obj_invalidate_area(screen, &a);
}

void redraw_region(lv_obj_t* screen, const Region& was, const Region& now) {
  if (was.key != now.key || !same_area(was.area, now.area)) {
    redraw_area(screen, was.area);
    redraw_area(screen, now.area);
  }
}

}  // namespace

uint32_t hash_bytes(uint32_t h, const void* data, size_t size) {
  const unsigned char* p = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

uint32_t hash_text(uint32_t h, const char* text) {
  return text ? hash_bytes(h, text, strlen(text) + 1) : hash_value(h, static_cast<unsigned char>(1));
}

lv_area_t area(int32_t x, int32_t y, int32_t w, int32_t h) {
  lv_area_t a;
  a.x1 = x;
  a.y1 = y;
  a.x2 = x + w - 1;
  a.y2 = y + h - 1;
  return a;
}

lv_area_t none() {
  return area(0, 0, 0, 0);
}

bool inside(const lv_area_t& a, int x, int y) {
  return x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2;
}

uint32_t layout_key(const Page& p, const Frame& frame, const Fonts& fonts, int theme,
                    size_t qr_scale) {
  uint32_t h = hash_value(kSeed, frame.pixels);
  h = hash_value(h, frame.width);
  h = hash_value(h, frame.height);
  h = hash_value(h, frame.stride);
  h = hash_value(h, draw::density());
  h = hash_value(h, theme);
  h = hash_value(h, fonts.title);
  h = hash_value(h, fonts.line);
  h = hash_value(h, fonts.item);
  h = hash_value(h, fonts.code);
  h = hash_value(h, p.line_count);
  h = hash_text(h, p.code);
  h = hash_value(h, static_cast<unsigned char>(p.progress >= 0));
  h = hash_value(h, static_cast<unsigned char>(p.countdown >= 0));
  h = hash_value(h, static_cast<unsigned char>(p.step_label != NULL));
  h = hash_value(h, p.spinner);
  h = hash_value(h, p.picture);
  h = hash_value(h, p.item_count());
  h = hash_value(h, p.list);
  h = hash_value(h, p.detail_x);
  h = hash_value(h, p.header.tab_count);
  h = hash_value(h, p.header.gear);
  h = hash_value(h, static_cast<unsigned char>(p.status != NULL));
  h = hash_value(h, static_cast<unsigned char>(p.aside != NULL));
  h = hash_value(h, static_cast<unsigned char>(p.hint != NULL));
  h = hash_value(h, static_cast<unsigned char>(p.dialog != NULL));
  h = hash_value(h, static_cast<unsigned char>(p.custom != NULL));
  h = hash_value(h, p.backdrop);
  h = hash_value(h, p.qr);
  h = hash_value(h, qr_scale);
  return h;
}

uint32_t header_key(const Page& p) {
  uint32_t h = hash_text(hash_value(kSeed, p.busy), p.title);
  h = hash_text(h, p.status);
  for (size_t i = 0; i < p.header.tab_count && i < kHeaderTabs; ++i) h = hash_text(h, p.header.tabs[i]);
  h = hash_value(h, p.header.tab);
  h = hash_value(h, p.header.link);
  bool picked = false;
  if (p.items && p.focus < p.item_count()) {
    Item item = Item();
    p.items->get(p.focus, item);
    picked = (item.flags & kItemPicked) != 0;
  }
  h = hash_value(h, static_cast<unsigned char>(picked));
  // The focus on a header slot, or none (any item).
  return hash_value(h, p.focus >= p.item_count() ? p.focus : p.slots());
}

uint32_t lines_key(const Page& p) {
  uint32_t h = kSeed;
  for (size_t i = 0; i < p.line_count && i < kPageLines; ++i) h = hash_text(h, p.lines[i]);
  return hash_text(h, p.aside);
}

uint32_t bar_key(const Page& p) {
  const uint32_t h = hash_value(kSeed, p.progress);
  return p.step_label ? hash_text(hash_value(h, p.step_progress), p.step_label) : h;
}

uint32_t dialog_key(const Page& p) {
  if (!p.dialog) return kSeed;
  const Dialog& d = *p.dialog;
  uint32_t h = hash_text(hash_text(kSeed, d.title), d.text);
  h = hash_value(h, d.lines);
  h = hash_value(h, static_cast<unsigned char>(d.progress >= 0));  // how far: the bar's own part
  h = hash_value(h, d.spinner);
  h = hash_value(h, d.spinner ? d.spin_angle : 0);
  h = hash_value(h, d.item_count);
  h = hash_value(h, d.focus);
  h = hash_value(h, d.art);  // which one: its frame is its own part
  for (size_t i = 0; i < d.item_count && i < kDialogItems; ++i) h = hash_text(h, d.items[i]);
  return h;
}

uint32_t item_key(const Page& p, const Item& item, size_t i) {
  uint32_t h = hash_text(kSeed, item.text);
  h = hash_text(h, item.detail);
  h = hash_text(h, item.value);
  h = hash_value(h, item.icon);
  h = hash_value(h, item.style);
  h = hash_value(h, item.flags);
  h = hash_value(h, static_cast<unsigned char>(i == p.focus));
  h = hash_value(h, static_cast<unsigned char>(i + 1 == p.focus));  // its rule hidden
  if (i == p.focus && p.list == kListGrid) h = hash_value(h, p.name_tick);
  return h;
}

void invalidate(lv_obj_t* screen, const Drawn& last, const Drawn& next, bool whole) {
  if (whole || !last.valid || last.layout != next.layout) {
    lv_obj_invalidate(screen);
    return;
  }
  redraw_region(screen, last.header, next.header);
  redraw_region(screen, last.lines, next.lines);
  redraw_region(screen, last.bar, next.bar);
  redraw_region(screen, last.countdown, next.countdown);
  redraw_region(screen, last.hint, next.hint);
  redraw_region(screen, last.custom, next.custom);
  redraw_region(screen, last.dialog, next.dialog);
  redraw_region(screen, last.dialog_bar, next.dialog_bar);
  redraw_region(screen, last.dialog_art, next.dialog_art);
  redraw_region(screen, last.cursor, next.cursor);
  redraw_region(screen, last.art, next.art);
  for (size_t i = 0; i < kPlayed; ++i) {
    redraw_region(screen, last.played[i], next.played[i]);
    redraw_region(screen, last.live[i], next.live[i]);
  }
  redraw_region(screen, last.toast, next.toast);
  redraw_region(screen, last.badge, next.badge);
  if (last.rows != next.rows || last.first != next.first || last.scroll != next.scroll ||
      !same_area(last.list, next.list)) {
    redraw_area(screen, last.list);
    redraw_area(screen, next.list);
    return;
  }
  for (size_t i = 0; i < next.rows && i < kSightMax; ++i) {
    redraw_region(screen, last.row[i], next.row[i]);
  }
}

}  // namespace page
}  // namespace ui
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
/* PageRenderer's state between frames (nbt/ui/renderer.hpp): what the last
 * frame drew where, and a digest of each part, so that the next frame draws
 * only what changed (ui/redraw.cpp); where its rows, tiles and buttons were,
 * for touches. Internal to the kit. */
#ifndef NBT_UI_PAGE_STATE_HPP
#define NBT_UI_PAGE_STATE_HPP

#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "nbt/ui/art.hpp"
#include "nbt/ui/fonts.hpp"
#include "nbt/ui/page.hpp"
#include "nbt/ui/renderer.hpp"
#include "nbt/ui/theme.hpp"

namespace nbt {
namespace ui {
namespace page {

/* Rows (or tiles) in sight at most: a 540-pixel frame of the smallest rows. */
static const size_t kSightMax = 64;
/* Pictures a Custom places (draw::play). */
static const size_t kPlayed = 4;

/* A part of the frame and a digest of what it shows. */
struct Region {
  lv_area_t area;  // empty when x2 < x1
  uint32_t key;
};

struct Drawn {
  bool valid;
  uint32_t page;    // all that the page shows: the same, nothing is built again
  uint32_t layout;  // what moves things or reaches across the frame
  Region header, lines, bar, hint, dialog, toast, badge, custom;
  Region countdown;   // the draining bar under the lines
  Region dialog_bar;  // the dialog's bar alone: it fills without the dialog drawn again
  Region dialog_art;  // and its picture
  Region cursor;      // the list's or the grid's cursor, where it is on its way
  Region art;         // the page's picture: its frame
  Region played[kPlayed];  // a Custom's pictures (draw::play)
  Region live[kPlayed];    // and its bars (draw::live_bar)
  lv_area_t list;     // the list's box: its rows and scroll bar, or the grid
  int32_t scroll;
  size_t first, rows;  // items first .. first + rows - 1 are in sight
  Region row[kSightMax];
};

/* FNV-1a. */
static const uint32_t kSeed = 2166136261u;
uint32_t hash_bytes(uint32_t h, const void* data, size_t size);
uint32_t hash_text(uint32_t h, const char* text);
template <class T>
uint32_t hash_value(uint32_t h, const T& value) {
  return hash_bytes(h, &value, sizeof(value));
}

lv_area_t area(int32_t x, int32_t y, int32_t w, int32_t h);
lv_area_t none();
bool inside(const lv_area_t& a, int x, int y);

/* The digests (ui/redraw.cpp). */
uint32_t layout_key(const Page& p, const Frame& frame, const Fonts& fonts, int theme, size_t qr_scale);
uint32_t header_key(const Page& p);
uint32_t lines_key(const Page& p);
uint32_t bar_key(const Page& p);
uint32_t dialog_key(const Page& p);
uint32_t item_key(const Page& p, const Item& item, size_t index);
/* Invalidates on `screen` what differs from `last` to `next`: all of it when
 * `whole`, `last` is not valid or the layout changed. */
void invalidate(lv_obj_t* screen, const Drawn& last, const Drawn& next, bool whole);

/* A number on its way to another (a bar filling): `at` is where it is. */
struct Glide {
  bool set;
  int32_t from, to, at;
  uint64_t start;
};

/* A picture a Custom placed: begun at `ms`, at `frame`. */
struct Playing {
  const Art* art;  // NULL: none
  uint64_t ms;
  unsigned frame;
};

/* A bar a Custom placed: on its way to `target` (0-100). */
struct LiveBar {
  bool set;
  int target;
  Glide glide;
};

/* What moves by itself (ui/motion.cpp): animate() sets it for the page that
 * render() draws next. Fractions are 0..256. */
struct Motion {
  bool live;      // animate() ran since the last render()
  bool seen;      // `page` and `focus` are those of the last animate()
  uint32_t page;  // the page: its title, kind of list and item count
  size_t focus;
  bool cursor_moving;
  uint64_t cursor_ms;  // when the focus moved
  int32_t cursor;      // how far the cursor is on its way to the focus
  bool from_set;       // where it was drawn when the focus moved, and in which list
  lv_area_t from;
  uint32_t from_space;
  Glide progress, step, dialog_progress;  // per mille
  bool dialog;                            // a dialog was shown
  bool rising;                            // ...and is on its way up, since `dialog_ms`
  uint64_t dialog_ms;
  int32_t rise;              // how far
  char toast[kTextMax + 1];  // the notice shown: kept while it leaves
  bool toast_leaving;
  uint64_t toast_ms;  // when it came, or began to leave
  int32_t toast_at;   // how much of it shows
  unsigned dots;      // after a busy title: 1 to 3
  const Art* art;     // the page's picture, begun at `art_ms`, at `art_frame`
  uint64_t art_ms;
  unsigned art_frame;
  uint64_t now;             // the last animate()
  Playing played[kPlayed];  // a Custom's pictures, in the order placed
  // The dialog shown (its title and answer count): the cursor on its way
  // between its answers, 256 times the answer it is at; its picture.
  uint32_t dialog_id;
  size_t dialog_focus;
  bool answer_moving;
  uint64_t answer_ms;
  int32_t answer_from, answer;
  Playing dialog_art;
  // The header's tabs: the current one's box on its way from tab `tab_from`.
  uint32_t tabs_id;
  size_t tab, tab_from;
  bool tab_moving;
  uint64_t tab_ms;
  int32_t tab_at;  // 0..256
  LiveBar bars[kPlayed];  // a Custom's bars, in the order placed
  int32_t sheen;          // the light along a bar at work: 0..1000, -1 between two runs
  // The page coming in from a side (1 the right, -1 the left) since `enter_ms`.
  int depth;
  bool entering;
  int enter_side;
  uint64_t enter_ms;
  unsigned entries;  // how many pages set off so far
  int32_t enter;    // 0..256 of its way
  Glide countdown;  // per mille left, draining
  bool holding;     // the focused item is held, since `hold_ms`
  uint64_t hold_ms;
  int32_t hold;  // 0..256 of the time it takes
};

/* A touch target of the last frame. */
struct Target {
  lv_area_t area;
  Hit hit;
};
static const size_t kTargetsMax = kSightMax + kHeaderTabs + kDialogItems + 2;

}  // namespace page

struct PageRenderer::State {
  page::Drawn last, next;
  bool forget;  // draw everything next time
  // The page being drawn, its colours in pixels and its fonts.
  const Page* p;
  Palette colors;
  Fonts fonts;
  // A list keeps its scroll while it stays the same list.
  int32_t list_scroll;
  size_t list_count, list_rows;
  uint32_t list_title;
  int32_t row_height;
  size_t rows_in_sight;
  // A grid: its first row in sight, and the focused tile's name.
  size_t first_row, last_tiles;
  bool name_overflows;
  uint32_t focus_name;
  uint64_t focus_ms;
  // Touch targets of the last frame; the dialog's come first.
  page::Target targets[page::kTargetsMax];
  size_t target_count;
  lv_area_t dialog_panel;
  bool dialog_shown;
  // What moves, and whether this frame shows it on its way (else: arrived).
  page::Motion m;
  bool moving;
  // Where the cursor was drawn last, in its list's own coordinates (`space`).
  lv_area_t cursor_drawn;
  uint32_t cursor_space;
  bool cursor_valid;
  bool shifted;  // the last frame showed the page on its way in
  lv_area_t slide;  // ...and what of it slid: all that is under the title
  int32_t slide_at;  // ...how far on its way (0..256)
  unsigned slide_entry;  // ...and which page it was (Motion::entries)
  // A Custom's own touches, in its box.
  int (*custom_hit)(void* context, int x, int y);
  void* custom_context;
  lv_area_t custom_area;
  size_t played_count;  // pictures it placed in this frame
  size_t bar_count;     // and bars

  void target(const lv_area_t& a, Hit::Kind kind, size_t index);
};

namespace page {

/* The parts of a page (ui/list.cpp, ui/grid.cpp); 0, or -1 when LVGL could
 * not create an object. */
int list(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top, int32_t bottom);
int grid(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top, int32_t bottom);
/* The tabs and the gear at the title row's right end: how wide, or -1. */
int32_t header_controls(PageRenderer::State& s, lv_obj_t* screen, int32_t right, int32_t top);
/* The phone's link (ui/link.cpp): its width (0 when hidden); drawn at
 * (x, y) in a row `height` high, 0, or -1. */
int32_t link_width(Link link);
int link_icon(const Palette& c, lv_obj_t* parent, Link link, int32_t x, int32_t y, int32_t height);
/* The digest of the items in sight last time, for the page's digest. */
uint32_t sight_key(const PageRenderer::State& s, uint32_t h);

/* What this frame shows of what moves (ui/motion.cpp): arrived, unless
 * animate() ran for it. */
int32_t cursor_at(const PageRenderer::State& s);  // 0..256 of the cursor's way
int32_t rise_at(const PageRenderer::State& s);    // 0..256 of the dialog's
int32_t permille(const PageRenderer::State& s, const Glide& g, int progress);
const char* toast_text(const PageRenderer::State& s);  // NULL: none
int32_t toast_at(const PageRenderer::State& s);        // 0..256 of it shows
unsigned busy_dots(const PageRenderer::State& s);      // 0: not busy
/* The dialog's cursor among its answers, 256 times the answer; its picture's
 * frame. The current tab's box: 0..256 of its way from tab `*from`. */
int32_t answer_at(const PageRenderer::State& s);
unsigned dialog_art_frame(const PageRenderer::State& s, const Art& art);
int32_t tab_slide(const PageRenderer::State& s, size_t* from);
/* The page on its way in: 0..256, from `*side` (1 the right, -1 the left).
 * The countdown's per mille left; the held item's line, 0..256. */
int32_t enter_at(const PageRenderer::State& s, int* side);
int32_t countdown_at(const PageRenderer::State& s);
int32_t hold_at(const PageRenderer::State& s);
/* The light along a bar that shows `permille`: 0..1000, or -1 (none now, the bar full). */
int32_t sheen_at(const PageRenderer::State& s, int32_t permille);
/* The picture the page shows: its own or a wait's mark; or NULL. */
const Art* art_of(const Page& p);
unsigned art_frame(const PageRenderer::State& s, const Art& art);  // its rest frame when not moving
/* After a frame was built: the places its Custom left empty forget their picture. */
void played_end(PageRenderer::State& s);
uint32_t motion_key(const PageRenderer::State& s);
/* The cursor of a list or grid `space`, bound for `to` (the list's own
 * coordinates): where it is drawn this frame, and how opaque (it slides from
 * where it was when that is near, else it appears). Notes where for the next
 * move. */
lv_area_t cursor_place(PageRenderer::State& s, uint32_t space, const lv_area_t& to, int32_t reach,
                       lv_opa_t* opa);
/* No cursor in this frame. */
void cursor_gone(PageRenderer::State& s);

}  // namespace page
}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_PAGE_STATE_HPP

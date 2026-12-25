// SPDX-License-Identifier: MPL-2.0
/* The pieces pages are drawn with, in a theme's colours and shapes
 * (nbt/ui/theme.hpp), for an application that builds screens of its own in
 * the same look (docs/ui.md, "Drawing"): boxes, labels, bars, the cursor on
 * a focused row, rules, the page behind it all, a spinner, a dialog. Each
 * returns NULL or -1 when LVGL could not create an object. */
#ifndef NBT_UI_DRAW_HPP
#define NBT_UI_DRAW_HPP

#include <stddef.h>

#include "lvgl.h"
#include "nbt/ui/page.hpp"
#include "nbt/ui/theme.hpp"

namespace nbt {
namespace ui {
struct DrawContext;  // nbt/ui/renderer.hpp

namespace draw {

/* The pixel density: 2 on a car's panel, where pages are drawn at the
 * panel's full size (1280x480, 1440x540), else 1. The renderer sets it for
 * each frame; sizes here are at density 1 and px() turns them into pixels. A
 * palette's sizes reach these functions in pixels already (scaled()). */
int32_t density_for(size_t width, size_t height);
void set_density(int32_t density);
int32_t density();
inline int32_t px(int32_t units) {
  return units * density();
}
/* `palette` with its sizes in pixels at the density set. */
Palette scaled(const Palette& palette);

static const int32_t kMargin = 16, kBarHeight = 8;
/* Healthy / connected / completed status green, shared across themes. */
static const uint32_t kLive = 0x4fd6a0;
/* A dialog comes up kDialogRise into place, inside a dark frame kSoftEdge wide. */
static const int32_t kDialogRise = 12, kSoftEdge = 4;

/* An object without LVGL's styles: `color` at `opa` (nothing when
 * LV_OPA_TRANSP), corners of `radius`. */
lv_obj_t* box(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color,
              lv_opa_t opa, int32_t radius);
/* One line of text, cut with dots at `width`; NULL for an empty text. */
lv_obj_t* label(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color,
                int32_t x, int32_t y, int32_t width);
/* Text wrapped onto at most `lines` lines of `width`, the last cut with dots. */
lv_obj_t* paragraph(lv_obj_t* parent, const char* text, const lv_font_t* font, uint32_t color,
                    int32_t x, int32_t y, int32_t width, int lines);
/* `text`'s width in `font`, on one line. */
int32_t text_width(const char* text, const lv_font_t* font);
/* The theme's corner for a shape `height` tall: its radius, or a pill. */
int32_t corner(const Palette& c, int32_t height);
/* Where a row's text starts: past the cursor's edge, or a pill's round end. */
int32_t inset(const Palette& c);
/* A progress bar `width` wide: the track, filled to `progress` (0-100), or
 * to `permille` (0-1000: a bar on its way); the fill deepens towards its
 * start and ends on a light cap. */
int bar(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width, int progress);
/* A page's progress bar: as bar_to(), with marks that part it in `parts`
 * (quarters; 1: none), a lit head and, with `sheen` 0..1000, a band of light
 * that far along what is filled (-1: none; it runs while the bar is at
 * work). */
int progress_bar(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width,
                 int32_t permille, int32_t sheen = -1, int parts = 4);
/* A progress bar in a Custom (page.hpp) that moves by itself: it fills
 * towards `progress` (0-100) and its sheen runs until it is full; only its
 * own part is drawn again. At most four in a Custom, told apart by their
 * order. 0, or -1 when LVGL has no memory. */
int live_bar(const DrawContext& where, int32_t x, int32_t y, int32_t width, int progress,
             int parts = 4);
int bar_to(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width,
           int32_t permille);
/* A row's body, w x h at (x, y): a dark tile or nothing, or with `focus` the
 * theme's cursor (its fill fading, its bright edge and underline). */
lv_obj_t* row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h,
              bool focus, bool action);
/* Room kept at a row's right end for the focused row's mark, so that a
 * value there does not move when the row takes the focus. */
int32_t mark_room(const Palette& c);
/* The line that fills along the cursor `body` (w x h) of an item held down:
 * `at` of 256 of the time it takes; nothing at 0. `warn` tints it as a stop
 * action instead of white. 0, or -1. */
int hold_line(const Palette& c, lv_obj_t* body, int32_t w, int32_t h, int32_t at,
              bool warn = false);
/* A rounded disclosure chevron `>` (or `<` when `left`) (5 x 12 units) at (x, y). 0, or -1. */
int chevron(lv_obj_t* parent, int32_t x, int32_t y, uint32_t color, bool left = false);
/* A fallback square icon `size` x `size`: initials for the legacy themes,
 * original monochrome pictograms for Sport when packaged artwork is absent. */
lv_obj_t* fallback_icon(lv_obj_t* parent, const Palette& c, const lv_font_t* font, int32_t x,
                        int32_t y, int32_t size, const char* name);
/* A card panel with a flush top accent stripe (`accent_h` pixels; 0 for none)
 * and left/right/bottom rule borders so no border sits above the stripe. */
lv_obj_t* accented_card(lv_obj_t* parent, const Palette& c, int32_t x, int32_t y, int32_t w,
                        int32_t h, uint32_t fill, int32_t radius, int32_t accent_h,
                        uint32_t accent_color);
/* Cursor sliding helper for Custom widgets (review / result buttons). */
lv_area_t slide_cursor(const DrawContext& where, uint32_t space, const lv_area_t& to,
                       lv_opa_t* opa);
/* A thin draining countdown bar (0-100) drawn inside a Custom widget; `color`
 * 0 uses the theme's accent. Moves smoothly via PageRenderer::animate(). */
int countdown_bar(const DrawContext& where, int32_t x, int32_t y, int32_t width, int countdown,
                  uint32_t color = 0);
/* A running application's sign, `w` x `h`: light on the cursor, else green. */
lv_obj_t* live_mark(lv_obj_t* parent, int32_t x, int32_t y, int32_t w, int32_t h, bool focus);
/* A running application's body (green), or one being moved (orange). */
lv_obj_t* active_row(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t w,
                     int32_t h, bool focus, bool moving);
/* The thin line under a title, or with `rows` between rows; nothing in a
 * theme without (Palette::ruled). */
int rule(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, int32_t width, bool rows);
/* The page behind everything: its colours, the header strip `header` pixels
 * tall with the theme's emblem, rings or rail. */
int backdrop(const Palette& c, lv_obj_t* screen, int32_t w, int32_t h, int32_t header);
/* Where a title starts, past the emblem of a theme that has one. */
int32_t title_inset(const Palette& c);
/* Room at the left of a list's rows for the mark of the focused one. */
int32_t gutter(const Palette& c);
/* The focused row's mark: a chevron at its right, a dot or the controller's
 * knob at its left. `line` is the row's full line (the gutter, then `body`,
 * w x h). */
int mark(const Palette& c, lv_obj_t* line, lv_obj_t* body, int32_t w, int32_t h);
/* A spinner `size` wide centred on (cx, cy): a ring in the track's colour
 * with an arc of the accent's turned to `angle` degrees. */
int spinner(const Palette& c, lv_obj_t* parent, int32_t cx, int32_t cy, int32_t size, int angle);
/* A dialog over a `width` x `height` screen, the screen dimmed under it: as
 * high as its text needs, at most `d.lines` lines. `panel` and `items`
 * (kDialogItems of them; may be NULL) receive where the box and its answers
 * are, for touches; `bar` where its bar is. `permille` >= 0 fills the bar
 * instead of `d.progress`; `rise` (0..256) is how far the box is on its way
 * up into place. A bar has its percentage at its right end. `cursor` >= 0 is
 * where the cursor is among the answers, 256 times the answer's number (on
 * its way from one to the next); `art_frame` >= 0 the frame of `d.art` (its
 * rest frame else), and `art` receives where the picture is; `sheen` is the
 * bar's (progress_bar()). */
int dialog(const Palette& c, lv_obj_t* screen, const Dialog& d, const lv_font_t* title_font,
           const lv_font_t* line_font, const lv_font_t* item_font, int32_t width, int32_t height,
           lv_area_t* panel = NULL, lv_area_t* items = NULL, lv_area_t* bar = NULL,
           int32_t permille = -1, int32_t rise = 256, int32_t cursor = -1, int art_frame = -1,
           lv_area_t* art = NULL, int32_t sheen = -1);
/* "42%" right-aligned in `width` at (x, y), centred on a bar `bar_h` high
 * there; NULL when LVGL has no memory. Its room beside a bar: percent_room(). */
lv_obj_t* percent(const Palette& c, lv_obj_t* parent, const lv_font_t* font, int32_t x, int32_t y,
                  int32_t width, int32_t bar_h, int32_t permille);
int32_t percent_room(const lv_font_t* font);
/* A notice near the bottom of the screen, over everything; `shown` (0..256)
 * of it: it comes up into place and fades. `area` receives all it may cover
 * on its way. */
int toast(const Palette& c, lv_obj_t* screen, const char* text, const lv_font_t* font,
          int32_t width, int32_t height, int32_t shown = 256, lv_area_t* area = NULL);
/* A small box at the top right: a frame rate. */
int badge(const Palette& c, lv_obj_t* screen, const char* text, const lv_font_t* font,
          int32_t width);

}  // namespace draw
}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_DRAW_HPP

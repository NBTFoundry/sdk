// SPDX-License-Identifier: MPL-2.0
/* The brand themes: NBT Manager's look, one theme per make of car, for its
 * own screen and every application's (docs/ui.md, "Look"). The manager
 * chooses (its Theme setting, or the car's make: "auto") and names the theme
 * it shows in NBT_THEME (Lifecycle::theme()); ui::Window shows the same, so
 * an application inherits it. No LVGL. */
#ifndef NBT_UI_THEME_HPP
#define NBT_UI_THEME_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace ui {

enum Theme { kThemeBmw, kThemeMini, kThemeSupra, kThemeSport };
static const unsigned kThemes = 4;

/* How a theme draws its page: dark tiles under a header strip (BMW), solid
 * bars over a gradient with rings (MINI), a glow line along a rail (Supra),
 * or a restrained flat panel and focus strip (Sport). */
enum Look { kLookTiles, kLookBars, kLookGlow, kLookFlat };

/* A theme's colours (0xRRGGBB each) and shapes, in pixels at density 1. */
struct Palette {
  uint32_t background, foreground, muted;
  uint32_t highlight;        // the cursor: the focused row's fill, at its left
  uint32_t highlight_fade;   // ...and at its right end (a tile: at its bottom)
  uint32_t track;            // progress and scroll bars
  uint32_t action;           // an action's text when not focused; a warning
  uint32_t action_highlight; // the cursor on an action
  uint32_t dialog;
  uint32_t accent;   // the cursor's bright edge and underline, the progress bar
  uint32_t rule;     // the line under a title and between rows, a dialog's border
  int32_t radius;    // rows, bars and panels; -1: a pill
  int32_t edge;      // the bright edge at the cursor's left; 0: none
  int32_t underline; // the bright line under the cursor; 0: none
  int ruled;         // 1: a line under titles; 2: lines between rows too; 0: none
  int look;          // a Look
  uint32_t panel;    // the header strip, and a tile that is not selected
  uint32_t deep;     // the page's colour at its bottom (background: at its top)
};

/* "bmw", "mini", "supra" or "sport"; BMW for NULL or anything else (an older manager,
 * the desktop). */
Theme theme_from_code(const char* code);
const char* theme_code(Theme theme);
/* "BMW", "MINI", "Supra", "Sport": names, the same in every language. */
const char* theme_name(Theme theme);

/* The choice of a Theme setting: a Theme, or kThemeAuto (the car's make). */
static const int kThemeAuto = -1;
/* "auto" or a code into `*choice`; false for anything else. */
bool theme_setting_parse(const char* text, int* choice);
/* "auto" or the code. */
const char* theme_setting_code(int choice);
/* The make a head unit's CarPlay configuration names (`size` bytes, not
 * terminated: the logo label, then the logo file, then the manufacturer of
 * its [General] section; a MINI keeps BMW as its manufacturer); false when
 * none of ours. */
bool theme_from_car_config(const char* text, size_t size, Theme* theme);
/* What is shown: the chosen theme, else the car's (`car`: a Theme, or -1
 * unknown), else BMW. */
Theme theme_effective(int choice, int car);
/* The theme's palette; BMW's for a value out of range. */
const Palette& palette(Theme theme);

/* The theme shown: process state, as the language (nbt/ui/text.hpp). */
void set_theme(Theme theme);
Theme theme();

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_THEME_HPP

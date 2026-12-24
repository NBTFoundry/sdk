// SPDX-License-Identifier: MPL-2.0
/* The kit's fonts (docs/ui.md, "Fonts"): Montserrat Medium for the Latin
 * scripts and Russian and Noto Sans CJK for Chinese, Japanese and Korean, in three sizes (14 px
 * lines, 18 px items, 24 px titles) and twice that on a car's panel, where
 * pages are drawn at density 2. Chinese, Japanese and Korean draw their characters
 * from their own faces and fall back to the Latin font of the same size,
 * whose line they share, so every language lays out alike.
 *
 * The kit's own set holds the characters of the kit's texts; an application
 * with texts of its own generates its set with tools/make_ui_fonts.py and
 * names it with use_fonts() before drawing. */
#ifndef NBT_UI_FONTS_HPP
#define NBT_UI_FONTS_HPP

#include "lvgl.h"
#include "nbt/ui/font_set.h"
#include "nbt/ui/text.hpp"

namespace nbt {
namespace ui {

struct Fonts {
  const lv_font_t* title;  // 24 px, at density 2: 48 px
  const lv_font_t* line;   // 14 px, 28 px
  const lv_font_t* item;   // 18 px, 36 px
  const lv_font_t* code;   // 48 px, 96 px: digits only
};

/* The set pages draw with; NULL: the kit's own. */
void use_fonts(const nbt_ui_font_set* set);
/* The fonts of `language` at `density` (1 or 2). */
Fonts fonts(Language language, int density);

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_FONTS_HPP

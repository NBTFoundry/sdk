/* SPDX-License-Identifier: MPL-2.0 */
/* A generated font set (tools/make_ui_fonts.py, nbt/ui/fonts.hpp), in C as
 * LVGL's fonts are: faces latin (with Russian), sc, jp, kr and tc at the
 * sizes 14, 18, 24, 28, 36 and 48; `code`, the large digits at density 1 and
 * 2. A set generated before a face existed has NULL there: the kit's own
 * font is drawn instead. */
#ifndef NBT_UI_FONT_SET_H
#define NBT_UI_FONT_SET_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nbt_ui_font_set {
  const lv_font_t* fonts[5][6];
  const lv_font_t* code[2];
} nbt_ui_font_set;

/* The kit's own set (ui/fonts/). */
extern const nbt_ui_font_set nbt_ui_fonts;

#ifdef __cplusplus
}
#endif

#endif /* NBT_UI_FONT_SET_H */

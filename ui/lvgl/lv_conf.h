/* SPDX-License-Identifier: MIT */
/* LVGL's configuration for the SDK's GUI kit and every application that
 * draws with LVGL (docs/ui.md): only what differs from LVGL's own defaults
 * (lv_conf_internal.h fills in the rest). One configuration for the desktop,
 * the car's own system, modules and guests, and NBT Manager. */
#ifndef LV_CONF_H
#define LV_CONF_H

/* 32-bit pixels, B, G, R, X in memory: a QNX Screen RGBX8888 buffer, or a
 * texture the kit uploads (nbt/ui/display.hpp). Over an application's own
 * picture the kit draws ARGB8888. */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_XRGB8888

/* Single-threaded use from the main loop. The C library's allocator; LVGL's
 * own string functions (the car's C library has no strnlen) and printf. */
#define LV_USE_OS LV_OS_NONE
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_BUILTIN
#define LV_USE_FLOAT 0
#define LV_DEF_REFR_PERIOD 16
#define LV_DPI_DEF 130

/* LVGL's warnings reach the application's log (nbt::ui::set_log). */
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 0
#define LV_USE_SYSMON 0
#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0

/* Software rendering: rounded corners, arcs, anti-aliased lines; into
 * XRGB8888 and ARGB8888, from those, A8 masks and 1-bit images. RGB888 is
 * what LVGL draws a gradient from: without it a bar's fill is missing on a
 * transparent surface. */
#define LV_USE_DRAW_SW 1
#define LV_DRAW_SW_COMPLEX 1
#define LV_DRAW_SW_SUPPORT_RGB565 0
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED 0
#define LV_DRAW_SW_SUPPORT_RGB565A8 0
#define LV_DRAW_SW_SUPPORT_RGB888 1
#define LV_DRAW_SW_SUPPORT_XRGB8888 1
#define LV_DRAW_SW_SUPPORT_ARGB8888 1
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8 0
#define LV_DRAW_SW_SUPPORT_AL88 0
#define LV_DRAW_SW_SUPPORT_A8 1
#define LV_DRAW_SW_SUPPORT_I1 1
/* NEON blending where the compiler targets NEON: every ARM head unit build
 * (QNX programs, modules, guests, NBT Manager). Its loads and stores take
 * 32-bit pixels at 4-byte-aligned addresses, bytes elsewhere: the head unit
 * enforces alignment, also for NEON. Its blenders leave 0 in the fourth byte,
 * which the car reads as transparency: nbt_lvgl_neon.h sets it (the kit's
 * gallery digests check the car's pixels against the desktop's). */
#if defined(__ARM_NEON__) || defined(__ARM_NEON)
#define LV_USE_DRAW_SW_ASM LV_DRAW_SW_ASM_NEON
#define LV_DRAW_SW_NEON_CUSTOM_INCLUDE "nbt_lvgl_neon.h"
#else
#define LV_USE_DRAW_SW_ASM LV_DRAW_SW_ASM_NONE
#endif

/* Text: the kit's fonts in NBT Manager's languages (nbt/ui/fonts.hpp), set
 * on every label; of LVGL's built-in Montserrat, 14 px (the default, so that
 * LVGL alone links without the kit's fonts) and the large code's 48 px. */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14
/* Fonts from TrueType files at run time, from memory. */
#define LV_USE_TINY_TTF 1
#define LV_TINY_TTF_FILE_SUPPORT 0
#define LV_TINY_TTF_CACHE_GLYPH_CNT 96

/* The default theme, light: the kit styles every object it draws itself; an
 * application's own widgets may ask for the dark one (lv_theme_default_init). */
#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 0

/* Bounded PNGs (application icons) decoded from memory, no file system. */
#define LV_USE_LODEPNG 1
#define LODEPNG_MAX_ALLOC (1024u * 1024u)

#endif /* LV_CONF_H */

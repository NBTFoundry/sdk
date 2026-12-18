// SPDX-License-Identifier: MPL-2.0
/* The kit's moving pictures: a wait, a success, the steps of an install.
 * Each is a Lottie file (ui/art/) drawn ahead into frames (tools/
 * make_ui_art.py), which the head unit only copies: two masks a frame, one
 * shown in the theme's foreground and one in its accent, so a picture
 * follows the theme (docs/ui.md, "Pictures"). */
#ifndef NBT_UI_ART_HPP
#define NBT_UI_ART_HPP

#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "nbt/ui/theme.hpp"

namespace nbt {
namespace ui {

struct Art {
  uint16_t size;    // its side at density 1, in pixels
  uint16_t frames;
  uint16_t fps;
  uint16_t rest;    // the frame of a picture that does not move
  bool loop;        // goes round; else it stays on its last frame
  const uint8_t* data[2];  // at density 1 and 2: the frames' masks, run-length coded
  const uint32_t* at[2];   // where each starts: a frame's ink, then its accent
};

namespace art {
extern const Art kLoading;   // a wait
extern const Art kSuccess;   // done: a ring and a check, once
extern const Art kFailure;   // failed: a ring and a cross, once
extern const Art kEmpty;     // nothing here: an open box
extern const Art kPairing;   // a phone reaching the car
extern const Art kDownload;  // an install's steps
extern const Art kUnpack;
extern const Art kInstall;
extern const Art kCheck;
}  // namespace art

struct DrawContext;  // nbt/ui/renderer.hpp

namespace draw {

/* `art` playing by itself in a Custom (page.hpp), its top left corner at
 * (x, y), px(art.size) a side: it begins when it is placed, and the renderer
 * shows its frames (PageRenderer::animate, due_ms) and draws only its own
 * part again. At most four in a Custom, told apart by their order: another
 * picture in a place begins anew. 0, or -1 when LVGL has no memory. */
int play(const DrawContext& where, const Art& art, int32_t x, int32_t y);

/* By hand, on a Surface or with a time of one's own: */
/* The frame of `art` shown `ms` after it began. */
unsigned art_frame(const Art& art, uint64_t ms);
/* How long a frame of it stays, in milliseconds. */
unsigned art_frame_ms(const Art& art);
/* Frame `frame` of `art` with its top left corner at (x, y), px(art.size) a
 * side. At most four pictures on a screen: each keeps its pixels until four
 * more were drawn. 0, or -1 when LVGL has no memory. */
int picture(const Palette& c, lv_obj_t* parent, int32_t x, int32_t y, const Art& art, unsigned frame);

}  // namespace draw
}  // namespace ui
}  // namespace nbt

#endif

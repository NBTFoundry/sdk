// SPDX-License-Identifier: MPL-2.0
/* Draws a Page (nbt/ui/page.hpp) into a Frame with LVGL, in NBT Manager's
 * look (docs/ui.md, "Pages"). The frame keeps what the last call drew: a page
 * that did not change is not built again, and of one that did only the parts
 * that changed are drawn (the title, the lines, a bar, each row in sight, the
 * dialog, the notice); all of it when the layout, the theme, the language or
 * the frame changed. Only the rows in sight are made, however long the list. */
#ifndef NBT_UI_RENDERER_HPP
#define NBT_UI_RENDERER_HPP

#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "nbt/ui/fonts.hpp"
#include "nbt/ui/frame.hpp"
#include "nbt/ui/page.hpp"
#include "nbt/ui/surface.hpp"
#include "nbt/ui/theme.hpp"

namespace nbt {
namespace ui {

/* Where a Custom draws (page.hpp): the page's screen object, the colours in
 * pixels at the density set (draw::scaled) and the fonts, and the box it
 * has. */
struct DrawContext {
  lv_obj_t* screen;
  const Palette& colors;
  Fonts fonts;
  int32_t left, top, right, bottom;
  size_t focus;
  void* kit;  // the renderer's own (draw::play)
};

/* What is at a point of the frame last drawn. */
struct Hit {
  enum Kind {
    kNone,
    kSlot,          // a focus slot: an item, the gear, the tabs (Page::focus)
    kTab,           // a tab that is not current: `index` among the tabs
    kDialogItem,    // an answer of the dialog
    kDialogOutside  // the dimmed page around the dialog
  };
  Kind kind;
  size_t index;
};

class PageRenderer {
 public:
  PageRenderer();
  ~PageRenderer();

  /* Draws `page` into `frame`; `changed` (may be NULL) receives the part of
   * the frame drawn (empty: nothing). False when it could not draw. */
  bool render(const Page& page, Frame& frame, Area* changed = NULL);
  /* The next render draws everything: the frame's pixels changed elsewhere. */
  void invalidate();
  /* Before the frame's pixels go away. */
  void release();

  /* At (x, y) of the last frame drawn. */
  Hit hit(int x, int y) const;
  /* A list's row height in frame pixels, and how many rows were in sight
   * (for page-wise moves and a touch drag's step). */
  int row_height() const;
  size_t rows_in_sight() const;
  /* What the page does by itself at `now_ms` (nbt/ui/motion.hpp: the cursor
   * on its way, a bar filling, a dialog rising, a notice coming and going,
   * a busy title's dots; a grid's focused tile with a name too long for it
   * scrolls the name: sets `page.name_tick`). Call before render(); a page
   * drawn without it shows everything arrived. */
  void animate(Page& page, uint64_t now_ms);
  /* Whether the last page moves by itself: drawn again without input, in
   * due_ms() milliseconds (0: it rests). */
  bool animating() const;
  unsigned due_ms(uint64_t now_ms) const;
  /* A digest of how far everything that moves is: changes when the page
   * animate() saw must be drawn again (for a caller that compares what it
   * shows before drawing: NBT Manager). */
  uint32_t motion_key() const;
  /* What the last frame shows over a page without backdrop (kBackdropNone):
   * the dialog's, the notice's and the badge's areas, at most 3 in `out`;
   * their count. */
  size_t floating(Area* out) const;

  /* The LVGL objects of the last frame (for a test). */
  Surface& surface() { return surface_; }

  struct State;  // the kit's own (ui/page_state.hpp)

 private:
  PageRenderer(const PageRenderer&);
  PageRenderer& operator=(const PageRenderer&);
  State* s_;
  Surface surface_;
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_RENDERER_HPP

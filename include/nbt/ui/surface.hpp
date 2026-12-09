// SPDX-License-Identifier: MPL-2.0
/* LVGL drawing straight into a Frame's pixels (direct mode): what was drawn
 * there stays, and only what is invalidated is drawn again (docs/ui.md,
 * "Drawing"). For a page, PageRenderer does all of it; an application that
 * builds its own LVGL screens binds a Surface to its frame and refreshes it. */
#ifndef NBT_UI_SURFACE_HPP
#define NBT_UI_SURFACE_HPP

#include "lvgl.h"
#include "nbt/ui/frame.hpp"

namespace nbt {
namespace ui {

/* LVGL itself, once per process: its clock and log. Each Surface calls it. */
void lvgl_init();
/* Where LVGL's warnings go, one line each (NULL: nowhere, the default). */
void set_log(void (*print)(const char* line));

class Surface {
 public:
  Surface();
  ~Surface();

  /* LVGL's display drawing into `frame`, the same as last time unless the
   * frame is another one: then `*rebound` is set (the caller draws it all).
   * `transparent`: ARGB8888, drawn over an application's own picture, else
   * XRGB8888. NULL when LVGL cannot draw there. */
  lv_display_t* bind(Frame& frame, bool transparent, bool* rebound);
  /* Draws what is invalidated now; `drawn` (may be NULL) covers it. */
  void refresh(Area* drawn);
  /* The areas the last refresh() drew, each as LVGL drew it (at most
   * kAreas: further ones join the last). Values far apart (gauges) make
   * small areas whose cover is most of the frame: shown one by one, far
   * fewer pixels move. */
  enum { kAreas = 16 };
  size_t areas(const Area** out) const {
    *out = areas_;
    return area_count_;
  }
  /* Forgets the display (before the frame's pixels go away). */
  void release();

  lv_display_t* display() const { return display_; }
  /* The display's active screen; NULL before bind(). */
  lv_obj_t* screen() const;

  /* For LVGL's flush callback. */
  void flushed(const lv_area_t& area);

 private:
  Surface(const Surface&);
  Surface& operator=(const Surface&);

  lv_display_t* display_;
  unsigned char* pixels_;
  size_t width_, height_, stride_;
  bool transparent_;
  Area* drawn_;
  Area areas_[kAreas];
  size_t area_count_;
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_SURFACE_HPP

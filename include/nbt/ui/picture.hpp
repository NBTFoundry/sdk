// SPDX-License-Identifier: MPL-2.0
/* A picture drawn by the CPU, and the kit's pages over it, for windows shown
 * by VideoEgl::present_pixels() alone (the original NBT, cpu_only()):
 * Window::present_over() places the picture, blends what the page puts over
 * it and shows the result. The functions below are its steps. No LVGL. */
#ifndef NBT_UI_PICTURE_HPP
#define NBT_UI_PICTURE_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/app/video.hpp"
#include "nbt/ui/frame.hpp"

namespace nbt {
namespace ui {

struct Picture {
  const void* pixels;
  int width, height;
  size_t pitch;             // bytes from one row to the next
  app::PixelLayout layout;  // XRGB8888 (B, G, R, X in memory) or RGB565
  /* Where it goes in the window, scaled to fill that rectangle (each pixel
   * there takes the nearest of the picture's); w or h 0: where
   * present_pixels() puts it, at the largest whole factor that fits,
   * centred. */
  int x, y, w, h;
  /* Quarter turns counter-clockwise, 0 to 3 (frontend::FrameOptions'): the
   * picture's row 0 is then on the left for 1, at the bottom for 2, on the
   * right for 3. */
  unsigned rotation;
};

/* What present_over() shows: a rectangle of the window, in the picture's
 * layout, `x`, `y` its top left corner there. */
struct Canvas {
  unsigned char* pixels;  // 4-byte aligned
  int width, height;
  size_t stride;  // bytes, a multiple of 4
  app::PixelLayout layout;
  int x, y;
};

/* A Picture of `pixels`, placed as present_pixels() places it. */
Picture picture(const void* pixels, int width, int height, size_t pitch,
                app::PixelLayout layout = app::kPixelsXrgb8888);

/* Where present_pixels() puts a `width` x `height` picture in a window:
 * the largest whole factor that fits, centred. False when it does not fit. */
bool whole_place(int window_w, int window_h, int width, int height, int* x, int* y, int* w, int* h);

/* `picture` resolved for a window: its place filled in (w or h 0); false
 * when it shows nothing (no pixels, nothing inside the window). */
bool place(const Picture& picture, int window_w, int window_h, Picture* out);

/* The smallest rectangle of the window that holds `bounds` (window pixels)
 * and that present_pixels() shows where it lies, unscaled: centred on the
 * window, more than half its width or height (else the whole window). Black
 * around it costs the CPU nothing: the display fills it. */
Area centred(int window_w, int window_h, const Area& bounds);

/* `picture` (placed: place()) into `canvas`, black around it; `offsets`
 * holds canvas.width + canvas.height ints (scratch). Every pixel of the
 * canvas is written; an XRGB8888 pixel's fourth byte is the picture's (0
 * around it). The canvas has the picture's layout. */
void draw_picture(const Picture& picture, Canvas& canvas, int32_t* offsets);

/* `area` of `over` (A, R, G, B: a page over a picture, straight alpha; the
 * window's pixels) onto the same pixels of `canvas`, where it covers them. */
void blend(const Frame& over, const Area& area, Canvas& canvas);

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_PICTURE_HPP

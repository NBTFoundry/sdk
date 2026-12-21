// SPDX-License-Identifier: MPL-2.0
/* Window::present_over (nbt/ui/window.hpp): an application's picture drawn by
 * the CPU with a page over it, on a window shown by present_pixels() alone
 * (the original NBT). None of it on NBT Evo (NBT_VIDEO_CPU_FRAMES). */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nbt/app/log.hpp"
#include "nbt/ui/window.hpp"

namespace nbt {
namespace ui {

#if NBT_VIDEO_CPU_FRAMES
namespace {

uint64_t now_us() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

}  // namespace

bool Window::present_alone(const Picture& picture, uint64_t start_us) {
  const uint64_t drawn = now_us();
  const bool shown =
      video_.present_pixels(picture.pixels, picture.width, picture.height, picture.pitch, picture.layout);
  report(start_us, drawn, now_us());
  return shown;
}

bool Window::present_over(const Picture& picture, Page& page, uint64_t now_ms) {
  if (!open_ || !window_ || !frame_.pixels || !video_.cpu_only()) return false;
  const uint64_t start = now_us();
  Area changed;
  const bool paged = draw(page, now_ms, &changed);  // the page in frame_, over nothing
  if (paged && page.backdrop == kBackdropPage) return present_cpu(start);  // it hides the picture
  const int w = static_cast<int>(frame_.width), h = static_cast<int>(frame_.height);
  Area areas[3];
  size_t count = 0;
  if (paged && page.backdrop == kBackdropNone) {
    count = renderer_.floating(areas);
  } else if (paged) {  // dimmed: all of it
    areas[0].x = areas[0].y = 0;
    areas[0].width = frame_.width;
    areas[0].height = frame_.height;
    count = 1;
  }
  Picture placed;
  const bool visible = place(picture, w, h, &placed);
  if (!visible && !count) return false;
  if (!count && !placed.rotation) {
    int x, y, pw, ph;
    if (whole_place(w, h, placed.width, placed.height, &x, &y, &pw, &ph) && x == placed.x &&
        y == placed.y && pw == placed.w && ph == placed.h) {
      return present_alone(placed, start);  // nothing over it, placed as the display places it
    }
  }
  // Only the part of the window with something in it, centred: the display
  // puts it back where it was and fills the rest with black.
  Area bounds = Area();
  if (visible) {
    const int x0 = placed.x > 0 ? placed.x : 0, y0 = placed.y > 0 ? placed.y : 0;
    const int x1 = placed.x + placed.w < w ? placed.x + placed.w : w;
    const int y1 = placed.y + placed.h < h ? placed.y + placed.h : h;
    const Area inside = {static_cast<size_t>(x0), static_cast<size_t>(y0), static_cast<size_t>(x1 - x0),
                         static_cast<size_t>(y1 - y0)};
    bounds.add(inside);
  }
  for (size_t i = 0; i < count; ++i) bounds.add(areas[i]);
  const Area part = centred(w, h, bounds);
  const size_t room = frame_.width * frame_.height;
  if (canvas_room_ != room) {
    free(canvas_);
    free(offsets_);
    canvas_ = static_cast<unsigned char*>(malloc(room * 4));
    offsets_ = static_cast<int32_t*>(malloc((frame_.width + frame_.height) * sizeof(int32_t)));
    canvas_room_ = room;
    if (!canvas_ || !offsets_) {
      app::log_info("ui: no memory for a %dx%d picture", w, h);
      free(canvas_);
      free(offsets_);
      canvas_ = NULL;
      offsets_ = NULL;
      canvas_room_ = 0;
      return false;
    }
  }
  Canvas canvas;
  canvas.pixels = canvas_;
  canvas.width = static_cast<int>(part.width);
  canvas.height = static_cast<int>(part.height);
  canvas.layout = visible ? placed.layout : app::kPixelsXrgb8888;
  const size_t bpp = canvas.layout == app::kPixelsRgb565 ? 2 : 4;
  canvas.stride = (part.width * bpp + 3) & ~static_cast<size_t>(3);
  canvas.x = static_cast<int>(part.x);
  canvas.y = static_cast<int>(part.y);
  if (visible) {
    draw_picture(placed, canvas, offsets_);
  } else {
    memset(canvas.pixels, 0, canvas.stride * part.height);
  }
  for (size_t i = 0; i < count; ++i) blend(frame_, areas[i], canvas);
  const uint64_t drawn = now_us();
  const bool shown =
      video_.present_pixels(canvas.pixels, canvas.width, canvas.height, canvas.stride, canvas.layout);
  report(start, drawn, now_us());
  return shown;
}
#else
bool Window::present_alone(const Picture&, uint64_t) {
  return false;
}

bool Window::present_over(const Picture&, Page&, uint64_t) {
  return false;
}
#endif

}  // namespace ui
}  // namespace nbt

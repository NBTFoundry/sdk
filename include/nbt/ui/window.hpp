// SPDX-License-Identifier: MPL-2.0
/* An application's screen made of pages (docs/ui.md, "Window"): the window
 * on the manager's surface, the language and look NBT Manager shows, every
 * input as moves (nav.hpp), and each page drawn and shown only where and
 * when it changed. The loop sleeps until input comes or the page moves by
 * itself (a spinner):
 *
 *   nbt::ui::Window window;
 *   if (!window.open(lifecycle, config)) return 1;
 *   lifecycle.send_ready();
 *   while (!lifecycle.stopping()) {
 *     const uint64_t now = nbt::app::monotonic_ms();
 *     window.poll(now);
 *     for (nbt::ui::NavEvent e; window.next(now, &e);) {
 *       const nbt::ui::Action a = window.handle(page, e);
 *       ...
 *     }
 *     lifecycle.tick(now, status, NULL);
 *     window.show(page, now);
 *     window.wait(250);
 *   }
 *
 * In a health check (no window) the page is drawn off screen and the first
 * frame's digest logged: the desktop's and the QNX 6.5 VM's must be equal. */
#ifndef NBT_UI_WINDOW_HPP
#define NBT_UI_WINDOW_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/app/lifecycle.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"
#include "nbt/gamepad/input.hpp"
#include "nbt/touch/input.hpp"
#include "nbt/ui/font_set.h"
#include "nbt/ui/gl_presenter.hpp"
#include "nbt/ui/nav.hpp"
#include "nbt/ui/picture.hpp"
#include "nbt/ui/renderer.hpp"
#include "nbt/ui/surface.hpp"

namespace nbt {
namespace ui {

/* Sees each input as it came, before it becomes moves (Window::observe):
 * for an application that must know the source, a test of the controller or
 * the touch screen. Called on the thread of Window::poll. */
class InputObserver {
 public:
  virtual void on_touch(const touch::Event& event) { (void)event; }
  virtual void on_controller(const nbt_controller_wire_state& state,
                             const controller::Event& event) {
    (void)state;
    (void)event;
  }
  /* Each pad's state; `state.pad` tells which (0: the first). Only an
   * application declaring bridge 1.23 or later gets a second pad. */
  virtual void on_gamepad(const nbt_gamepad_wire_state& state) { (void)state; }
  /* The desktop window's: a key, its closing, a new size. */
  virtual void on_host_event(const app::HostEvent& event) { (void)event; }

 protected:
  ~InputObserver() {}
};

struct WindowConfig {
  const char* title;  // the desktop window's
  int width, height;  // the frame without a window (a health check); 0: the panel's, 1280 x 480
  /* Pages drawn over the application's own GL picture: it draws its
   * picture in the window's context, then draw_over(), then swaps
   * (video().swap()); else show() draws and swaps. */
  bool over_picture;
  /* The application's fonts (tools/make_ui_fonts.py, docs/ui.md); NULL:
   * nbt_ui_fonts, the kit's or the application's own of that name. */
  const nbt_ui_font_set* fonts;
  unsigned frame_ms;  // a frame's budget, for the slow-frame log; 0: 16
};

class Window {
 public:
  Window();
  ~Window();

  /* The language, look and log from `lifecycle`; in a user launch the
   * window on the manager's surface (the desktop: an X11 window), else only
   * the frame. False when neither can be made. */
  bool open(app::Lifecycle& lifecycle, const WindowConfig& config);
  void close();

  /* Reads what came: the controller, the touch screen, a gamepad, the
   * desktop window (its keys, its closing). */
  void poll(uint64_t now_ms);
  /* The next move; false when none. */
  bool next(uint64_t now_ms, NavEvent* out) { return nav_.next(now_ms, out); }
  /* `event` on `page` as last shown (nbt::ui::handle). */
  Action handle(Page& page, const NavEvent& event) { return ui::handle(page, event, renderer_); }

  /* Draws `page` where it changed and shows it when anything did; turns a
   * spinner, scrolls a long tile name. True when a frame was shown. */
  bool show(Page& page, uint64_t now_ms);
  /* With over_picture: draws `page` over the application's picture, drawn
   * this frame (blended; the application swaps). */
  bool draw_over(Page& page, uint64_t now_ms);
  /* On the original NBT (video().cpu_only()) the window's frames go to the
   * display whole, drawn by the CPU: draw_over() draws `page` into frame()
   * but returns false there, and the application shows its picture with
   * present_over() instead. */
  /* Where video().cpu_only(): the application's `picture` (drawn by the CPU)
   * with `page` over it as draw_over() puts it over a GL picture (with
   * kBackdropNone only its dialog, notice and badge; dimmed with
   * kBackdropDim; a whole page hides it), shown. With nothing over it and
   * the picture where present_pixels() puts it, only that (no copy);
   * otherwise only the part of the window that holds them is drawn, in the
   * picture's layout (RGB565 stays 16-bit). False elsewhere (a GL window:
   * draw, draw_over(), swap), or when nothing could be shown. */
  bool present_over(const Picture& picture, Page& page, uint64_t now_ms);
  /* A screen of the application's own LVGL objects instead of a page (live
   * gauges: docs/ui.md, "Drawing"): `surface`, bound to frame(), draws what
   * is invalidated on it, and those areas are shown (one by one: values far
   * apart move few pixels); the next show(page) draws its whole page. True
   * when a frame was shown. In a health check the first frame's digest is
   * logged, as a page's. */
  bool show(Surface& surface);
  /* Sleeps until input comes, `timeout_ms` passes (at most 1000: the
   * lifecycle's heartbeat), or the page moves by itself. */
  void wait(unsigned timeout_ms);

  /* A window (a user launch), not only a frame (a health check). */
  bool has_window() const { return window_; }
  int width() const { return static_cast<int>(frame_.width); }
  int height() const { return static_cast<int>(frame_.height); }
  Frame& frame() { return frame_; }
  PageRenderer& renderer() { return renderer_; }
  Nav& nav() { return nav_; }
  app::VideoEgl& video() { return video_; }
  /* `observer` sees every input before it becomes moves; NULL: none. The
   * moves come as before. */
  void observe(InputObserver* observer) { observer_ = observer; }
  /* With over_picture: draw_over() puts back the GL state it changes, for an
   * application whose GL code counts on its state staying as it set it (a
   * GL 1 shim's; GlPresenter::set_restore). Costs a few state reads when a
   * page shows; nothing when nothing floats over the picture. */
  void keep_gl_state(bool on) { presenter_.set_restore(on); }

  // For the readers' callbacks.
  void on_touch(const touch::Event& event);
  void on_controller(const nbt_controller_wire_state& state, const controller::Event& event);
  void on_gamepad(const nbt_gamepad_wire_state& state);

 private:
  Window(const Window&);
  Window& operator=(const Window&);

  bool make_frame(size_t width, size_t height);
  bool draw(Page& page, uint64_t now_ms, Area* changed);
  // The whole frame to the display, drawn by the CPU (the original NBT).
  bool present_cpu(uint64_t start_us);
  // present_over()'s picture without a page, as present_pixels() places it.
  bool present_alone(const Picture& picture, uint64_t start_us);
  void report(uint64_t start_us, uint64_t drawn_us, uint64_t shown_us);

  app::Lifecycle* lifecycle_;
  InputObserver* observer_;
  app::VideoEgl video_;
  GlPresenter presenter_;
  PageRenderer renderer_;
  Nav nav_;
  controller::Input controller_;
  touch::Pointer pointer_;
  gamepad::Pads gamepad_;  // the menus move by all of them at once (merged())
  Frame frame_;
  bool open_, window_, over_, first_, failed_, spinning_;
  uint64_t now_;
  // Slow frames, reported every 10 s at most.
  unsigned budget_us_, frames_, slow_;
  uint64_t since_us_, draw_sum_, show_sum_, slowest_draw_, slowest_show_;
#if NBT_VIDEO_CPU_FRAMES
  // present_over(): what it shows (the picture with the page over it) and the
  // scaler's offsets, room for `canvas_room_` pixels (the frame's).
  unsigned char* canvas_;
  int32_t* offsets_;
  size_t canvas_room_;
#endif
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_WINDOW_HPP

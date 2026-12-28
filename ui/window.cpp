// SPDX-License-Identifier: MPL-2.0
/* An application's screen made of pages (nbt/ui/window.hpp). */
#include "nbt/ui/window.hpp"

#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/fonts.hpp"
#include "nbt/ui/motion.hpp"
#include "nbt/ui/theme.hpp"

namespace nbt {
namespace ui {
namespace {

const int kPanelWidth = 1280, kPanelHeight = 480;
const uint64_t kReportUs = 10000000u;
const unsigned kSpinnerMs = 33;
/* Window::wait asks for a stop or show request this often while it sleeps. */
const unsigned kLookMs = 50;

uint64_t now_us() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

unsigned ms(uint64_t us) {
  return static_cast<unsigned>((us + 500u) / 1000u);
}

void lvgl_line(const char* line) {
  app::log_info("lvgl: %s", line);
}

void touched(void* context, const touch::Event& event) {
  static_cast<Window*>(context)->on_touch(event);
}

void turned(void* context, const nbt_controller_wire_state& state, const controller::Event& event) {
  static_cast<Window*>(context)->on_controller(state, event);
}

void padded(void* context, const nbt_gamepad_wire_state& state) {
  static_cast<Window*>(context)->on_gamepad(state);
}

/* A spinner turns once in 1.2 s. */
int spin(uint64_t now_ms) {
  return static_cast<int>(now_ms % 1200u * 360u / 1200u);
}

bool spinning(const Page& p) {
  return p.spinner || (p.dialog && p.dialog->spinner);
}

}  // namespace

Window::Window()
    : lifecycle_(NULL),
      observer_(NULL),
      open_(false),
      window_(false),
      over_(false),
      first_(true),
      failed_(false),
      spinning_(false),
      now_(0),
      budget_us_(16000),
      frames_(0),
      slow_(0),
      since_us_(0),
      draw_sum_(0),
      show_sum_(0),
      slowest_draw_(0),
      slowest_show_(0) {
  memset(&frame_, 0, sizeof(frame_));
#if NBT_VIDEO_CPU_FRAMES
  canvas_ = NULL;
  offsets_ = NULL;
  canvas_room_ = 0;
#endif
}

Window::~Window() {
  close();
}

bool Window::make_frame(size_t width, size_t height) {
  renderer_.release();
  free(frame_.pixels);
  frame_.pixels = static_cast<unsigned char*>(calloc(width * 4, height));
  frame_.width = width;
  frame_.height = height;
  frame_.stride = width * 4;
  if (!frame_.pixels) {
    app::log_info("ui: no memory for a %ux%u frame", static_cast<unsigned>(width),
                  static_cast<unsigned>(height));
    memset(&frame_, 0, sizeof(frame_));
    return false;
  }
  // The original NBT (cpu_only): frames go to the display as they are, no texture.
  if (window_ && !video_.cpu_only() && !presenter_.init(width, height)) {
    app::log_info("ui: no texture for %ux%u", static_cast<unsigned>(width),
                  static_cast<unsigned>(height));
    return false;
  }
  renderer_.invalidate();
  return true;
}

bool Window::open(app::Lifecycle& lifecycle, const WindowConfig& config) {
  close();
  lifecycle_ = &lifecycle;
  set_log(&lvgl_line);
  set_language(language_from_code(lifecycle.language()));
  set_theme(theme_from_code(lifecycle.theme()));
  use_fonts(config.fonts);
  over_ = config.over_picture;
  budget_us_ = (config.frame_ms ? config.frame_ms : 16u) * 1000u;
  int width = config.width > 0 ? config.width : kPanelWidth;
  int height = config.height > 0 ? config.height : kPanelHeight;
  window_ = lifecycle.is_user_mode() && !lifecycle.is_check_mode();
  // A health check: pages at rest, the same digests at any time. The
  // driver's choice: NBT Manager's Animations setting.
  set_motion(window_ && lifecycle.motion());
  if (window_) {
    const app::VideoConfig video = {config.title ? config.title : "NBT App", width, height};
    if (!video_.init(lifecycle.surface_id(), &video)) {
      app::log_info("ui: no window: the car will not show it");
      window_ = false;
      return false;
    }
    width = video_.window_width();
    height = video_.window_height();
  }
  if (!make_frame(static_cast<size_t>(width), static_cast<size_t>(height))) return false;
  nav_.reset();
  first_ = true;
  failed_ = false;
  open_ = true;
  return true;
}

void Window::close() {
  if (!open_ && !frame_.pixels) return;
  renderer_.release();
  presenter_.shutdown();
  video_.shutdown();
  free(frame_.pixels);
  memset(&frame_, 0, sizeof(frame_));
#if NBT_VIDEO_CPU_FRAMES
  free(canvas_);
  free(offsets_);
  canvas_ = NULL;
  offsets_ = NULL;
  canvas_room_ = 0;
#endif
  open_ = window_ = spinning_ = false;
}

void Window::on_touch(const touch::Event& event) {
  if (observer_) observer_->on_touch(event);
  nav_.touch(event, now_);
}

void Window::on_controller(const nbt_controller_wire_state& state, const controller::Event& event) {
  if (observer_) observer_->on_controller(state, event);
  nav_.controller(state, event, now_);
}

void Window::on_gamepad(const nbt_gamepad_wire_state& state) {
  if (observer_) observer_->on_gamepad(state);
  nav_.gamepad(gamepad_.merged(), now_);  // either pad moves the menus
}

void Window::poll(uint64_t now_ms) {
  now_ = now_ms;
  if (!lifecycle_) return;
  if (lifecycle_->controller_fd() >= 0) controller_.poll(lifecycle_->controller_fd(), &turned, this);
  if (lifecycle_->touch_fd() >= 0) {
    pointer_.poll(lifecycle_->touch_fd(), width(), height(), &touched, this);
  }
  if (lifecycle_->gamepad_fd() >= 0) gamepad_.poll(lifecycle_->gamepad_fd(), now_ms, &padded, this);
  app::HostEvent event;
  while (window_ && video_.poll_event(&event)) {  // the desktop's window
    if (observer_) observer_->on_host_event(event);
    if (event.type == app::HostEvent::kClose) nav_.push(kNavQuit);
    if (event.type == app::HostEvent::kKeyDown || event.type == app::HostEvent::kKeyUp) {
      nav_.host_key(event.key, event.type == app::HostEvent::kKeyDown, now_ms);
    }
    if (event.type == app::HostEvent::kResize && !over_ && event.width > 0 && event.height > 0) {
      (void)make_frame(static_cast<size_t>(event.width), static_cast<size_t>(event.height));
    }
  }
}

bool Window::draw(Page& page, uint64_t now_ms, Area* changed) {
  *changed = Area();
  if (!open_ || !frame_.pixels) return false;
  now_ = now_ms;
  spinning_ = spinning(page);
  if (page.spinner) page.spin_angle = spin(now_ms);
  if (page.dialog && page.dialog->spinner) page.dialog->spin_angle = spin(now_ms);
  renderer_.animate(page, now_ms);
  if (!renderer_.render(page, frame_, changed)) {
    if (!failed_) app::log_info("ui: the page could not be drawn (%dx%d)", width(), height());
    failed_ = true;
    return false;
  }
  failed_ = false;
  // A finger: a row's travel per step, a twentieth of the height forgiven,
  // a quarter of the width to the right for BACK.
  nav_.configure_touch(renderer_.row_height(), height() / 20, width() / 4, 1000);
  if (first_) {
    first_ = false;
    if (!window_) app::log_info("first frame %08x", frame_.digest());
  }
  return true;
}

bool Window::show(Page& page, uint64_t now_ms) {
  const uint64_t start = now_us();
  Area changed;
  if (!draw(page, now_ms, &changed) || !window_ || over_ || changed.empty()) return false;
  if (video_.cpu_only()) return present_cpu(start);
  presenter_.upload(frame_, changed);
  const uint64_t drawn = now_us();
  presenter_.draw(video_.window_width(), video_.window_height(), false);
  video_.swap();
  report(start, drawn, now_us());
  return true;
}

bool Window::present_cpu(uint64_t start_us) {
  const uint64_t drawn = now_us();
  video_.present_pixels(frame_.pixels, static_cast<int>(frame_.width), static_cast<int>(frame_.height),
                        frame_.stride, app::kPixelsXrgb8888);
  report(start_us, drawn, now_us());
  return true;
}

bool Window::show(Surface& surface) {
  if (!open_ || !frame_.pixels) return false;
  const uint64_t start = now_us();
  Area changed;
  surface.refresh(&changed);
  renderer_.invalidate();  // the frame holds the application's pixels now
  spinning_ = false;
  if (first_) {
    first_ = false;
    if (!window_) app::log_info("first frame %08x", frame_.digest());
  }
  if (!window_ || over_ || changed.empty()) return false;
  if (video_.cpu_only()) return present_cpu(start);
  const Area* areas = NULL;
  const size_t count = surface.areas(&areas);
  for (size_t i = 0; i < count; ++i) presenter_.upload(frame_, areas[i]);
  const uint64_t drawn = now_us();
  presenter_.draw(video_.window_width(), video_.window_height(), false);
  video_.swap();
  report(start, drawn, now_us());
  return true;
}

bool Window::draw_over(Page& page, uint64_t now_ms) {
  Area changed;
  if (!draw(page, now_ms, &changed) || !window_ || video_.cpu_only()) return false;
  if (!changed.empty()) presenter_.upload(frame_, changed);
  if (page.backdrop == kBackdropNone) {
    // Over the picture as it is: only what floats over it, blended (nothing:
    // no quad either).
    Area areas[3];
    const size_t n = renderer_.floating(areas);
    if (n) presenter_.draw(video_.window_width(), video_.window_height(), true, areas, n);
    return true;
  }
  presenter_.draw(video_.window_width(), video_.window_height(), true);
  return true;
}

void Window::wait(unsigned timeout_ms) {
  unsigned timeout = timeout_ms < 1000u ? timeout_ms : 1000u;
  const unsigned due = nav_.due_ms();
  if (due && due < timeout) timeout = due;
  const unsigned moving = renderer_.due_ms(now_);
  if (moving && moving < timeout) timeout = moving;
  if (spinning_ && kSpinnerMs < timeout) timeout = kSpinnerMs;
  if (lifecycle_ && lifecycle_->stopping()) timeout = 0;
  pollfd fds[4];
  nfds_t n = 0;
  const int wanted[] = {lifecycle_ ? lifecycle_->controller_fd() : -1,
                        lifecycle_ ? lifecycle_->touch_fd() : -1,
                        lifecycle_ ? lifecycle_->gamepad_fd() : -1, window_ ? video_.event_fd() : -1};
  for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); ++i) {
    if (wanted[i] < 0) continue;
    fds[n].fd = wanted[i];
    fds[n].events = POLLIN;
    fds[n].revents = 0;
    ++n;
  }
  // A stop or show request ends the wait: a signal does (EINTR) where the
  // application is its own process; a module or guest hears of it only by
  // asking the runner, so the wait is cut into looks.
  const uint64_t end = app::monotonic_ms() + timeout;
  for (;;) {
    const uint64_t now = app::monotonic_ms();
    const unsigned left = now < end ? static_cast<unsigned>(end - now) : 0u;
    const unsigned look = left < kLookMs ? left : kLookMs;
    if (::poll(n ? fds : NULL, n, static_cast<int>(look)) != 0) return;  // input, or a signal
    if (look == left) return;
    if (lifecycle_ && (lifecycle_->stopping() || lifecycle_->show_requested())) return;
  }
}

void Window::report(uint64_t start, uint64_t drawn, uint64_t shown) {
  if (!since_us_) since_us_ = start;
  const uint64_t draw = drawn - start, show = shown - drawn;
  ++frames_;
  draw_sum_ += draw;
  show_sum_ += show;
  if (draw + show > budget_us_) {
    ++slow_;
    if (draw + show > slowest_draw_ + slowest_show_) {
      slowest_draw_ = draw;
      slowest_show_ = show;
    }
  }
  if (shown - since_us_ < kReportUs) return;
  const unsigned seconds = static_cast<unsigned>((shown - since_us_ + 500000u) / 1000000u);
  if (slow_) {
    app::log_info("ui: %u frame(s) slower than %u ms in %u s, slowest %u ms (drawing %u, showing %u)",
                  slow_, ms(budget_us_), seconds, ms(slowest_draw_ + slowest_show_), ms(slowest_draw_),
                  ms(slowest_show_));
  }
  if (app::log_debug_enabled()) {
    app::log_debug("ui: %u frames in %u s: drawing %u us, showing %u us on average", frames_, seconds,
                   static_cast<unsigned>(draw_sum_ / frames_), static_cast<unsigned>(show_sum_ / frames_));
  }
  since_us_ = shown;
  frames_ = slow_ = 0;
  draw_sum_ = show_sum_ = slowest_draw_ = slowest_show_ = 0;
}

}  // namespace ui
}  // namespace nbt

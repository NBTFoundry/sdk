// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/surface.hpp"

#include <string.h>
#include <time.h>

namespace nbt {
namespace ui {
namespace {

bool initialized = false;
void (*log_print)(const char*) = NULL;

uint32_t tick() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint32_t>(static_cast<uint64_t>(ts.tv_sec) * 1000u +
                               static_cast<uint64_t>(ts.tv_nsec) / 1000000u);
}

void lvgl_log(lv_log_level_t level, const char* text) {
  (void)level;
  if (!log_print) return;
  char line[200];
  const size_t n = strcspn(text, "\n");
  const size_t take = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
  memcpy(line, text, take);
  line[take] = 0;
  log_print(line);
}

void flush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
  (void)pixels;  // direct mode: drawn in place, in frame coordinates
  Surface* surface = static_cast<Surface*>(lv_display_get_user_data(display));
  if (surface) surface->flushed(*area);
  lv_display_flush_ready(display);
}

}  // namespace

void lvgl_init() {
  if (initialized) return;
  lv_log_register_print_cb(&lvgl_log);
  lv_init();
  lv_tick_set_cb(&tick);
  initialized = true;
}

void set_log(void (*print)(const char* line)) {
  log_print = print;
}

Surface::Surface()
    : display_(NULL), pixels_(NULL), width_(0), height_(0), stride_(0), transparent_(false),
      drawn_(NULL), area_count_(0) {}

Surface::~Surface() {
  release();
}

void Surface::release() {
  if (display_) lv_display_delete(display_);
  display_ = NULL;
  pixels_ = NULL;
}

lv_obj_t* Surface::screen() const {
  return display_ ? lv_display_get_screen_active(display_) : NULL;
}

lv_display_t* Surface::bind(Frame& frame, bool transparent, bool* rebound) {
  lvgl_init();
  if (display_ && pixels_ == frame.pixels && width_ == frame.width && height_ == frame.height &&
      stride_ == frame.stride && transparent_ == transparent) {
    return display_;
  }
  release();
  if (rebound) *rebound = true;
  // Direct mode wants the buffer aligned (LV_DRAW_BUF_ALIGN) and whole.
  if (!frame.valid() || frame.stride > UINT32_MAX / frame.height) return NULL;
  display_ = lv_display_create(static_cast<int32_t>(frame.width), static_cast<int32_t>(frame.height));
  if (!display_) return NULL;
  lv_display_set_user_data(display_, this);
  lv_display_set_color_format(display_,
                              transparent ? LV_COLOR_FORMAT_ARGB8888 : LV_COLOR_FORMAT_XRGB8888);
  lv_display_set_buffers_with_stride(display_, frame.pixels, NULL,
                                     static_cast<uint32_t>(frame.stride * frame.height),
                                     static_cast<uint32_t>(frame.stride),
                                     LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(display_, &flush);
  pixels_ = frame.pixels;
  width_ = frame.width;
  height_ = frame.height;
  stride_ = frame.stride;
  transparent_ = transparent;
  return display_;
}

void Surface::refresh(Area* drawn) {
  if (drawn) *drawn = Area();
  area_count_ = 0;
  if (!display_) return;
  drawn_ = drawn;
  lv_refr_now(display_);
  drawn_ = NULL;
}

void Surface::flushed(const lv_area_t& a) {
  if (a.x1 < 0 || a.y1 < 0 || a.x2 < a.x1 || a.y2 < a.y1) return;
  const Area area = {static_cast<size_t>(a.x1), static_cast<size_t>(a.y1),
                     static_cast<size_t>(a.x2 - a.x1 + 1), static_cast<size_t>(a.y2 - a.y1 + 1)};
  if (drawn_) drawn_->add(area);
  if (area_count_ < kAreas) {
    areas_[area_count_++] = area;
  } else {
    areas_[kAreas - 1].add(area);
  }
}

}  // namespace ui
}  // namespace nbt

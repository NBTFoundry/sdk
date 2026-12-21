// SPDX-License-Identifier: MPL-2.0
/* What a window shown by the CPU (the original NBT: VideoEgl::cpu_only())
 * shows, one screen per run, for comparing the desktop (NBT_VIDEO_CPU,
 * NBT_VIDEO_CPU_LOG) with the QNX 6.5 VM (nbt-runner's fake video): the
 * last frame's sum must be the same (tests/cpu_frames.txt, make vm-cpu).
 *
 *   --screen over     an emulator's frame (RGB565) at 4:3 with a notice and a
 *                     frame rate over it (Window::present_over)
 *   --screen dim      the same turned a quarter, under a dimmed menu
 *   --screen overlay  a picture (XRGB8888) with frontend::Overlay's box and
 *                     text drawn into it, shown alone (no copy)
 *   --screen page     a page of the kit (LVGL), whole
 *   --screen surface  the application's own LVGL objects (ui::Surface)
 *
 * Run with NBT_MOTION=off (no page slides in). It shows its screen once, then
 * waits for the end. */
#include <stdio.h>
#include <string.h>

#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/frontend/overlay.hpp"
#include "nbt/ui/draw.hpp"
#include "nbt/ui/window.hpp"

using namespace nbt;

namespace {

const int kGameW = 256, kGameH = 224;
uint16_t g_game[kGameW * kGameH];
const int kOwnW = 400, kOwnH = 240;
uint32_t g_own[kOwnW * kOwnH];

/* An emulator's frame: every pixel different along both axes. */
void fill_game() {
  for (int y = 0; y < kGameH; ++y) {
    for (int x = 0; x < kGameW; ++x) {
      g_game[y * kGameW + x] = static_cast<uint16_t>(((x * 31 / kGameW) << 11) |
                                                     ((y * 63 / kGameH) << 5) | ((x + y) & 31));
    }
  }
}

ui::Picture game(const ui::Window& window, bool turned) {
  ui::Picture p = ui::picture(g_game, kGameW, kGameH, kGameW * 2, app::kPixelsRgb565);
  if (turned) {
    p.rotation = 1;  // placed as present_pixels() would (w 0)
  } else {           // 4:3, centred
    p.h = window.height();
    p.w = (window.height() * 4 + 1) / 3;
    p.x = (window.width() - p.w) / 2;
  }
  return p;
}

class Rows : public ui::Items {
 public:
  size_t count() const { return 3; }
  void get(size_t i, ui::Item& item) const {
    static const char* const kText[] = {"Resume", "Save state (slot 1)", "Quit"};
    memset(&item, 0, sizeof(item));
    item.text = kText[i];
    item.style = i == 2 ? ui::kItemAction : ui::kItemEntry;
  }
};

bool show(ui::Window& window, const char* screen, ui::Surface& own, uint64_t now) {
  ui::Page page;
  Rows rows;
  if (!strcmp(screen, "over")) {
    page.backdrop = ui::kBackdropNone;
    page.toast = "Pad connected";
    page.badge = "60 fps 4.2 ms";
    return window.present_over(game(window, false), page, now);
  }
  if (!strcmp(screen, "dim")) {
    page.backdrop = ui::kBackdropDim;
    page.title = "Fake game";
    page.items = &rows;
    page.hint = "Push to choose";
    return window.present_over(game(window, true), page, now);
  }
  if (!strcmp(screen, "overlay")) {
    for (int y = 0; y < kOwnH; ++y) {
      for (int x = 0; x < kOwnW; ++x) {
        g_own[y * kOwnW + x] = static_cast<uint32_t>(x * 0x010203u + y * 0x030201u);
      }
    }
    frontend::Overlay overlay;
    overlay.begin_pixels(g_own, kOwnW, kOwnH, kOwnW * 4);
    overlay.box(10, 10, 200, 40, 0x000000b0u);
    overlay.text(18, 22, 2, "FPS 60", 0xffffffffu);
    overlay.box(-20, 200, 80, 80, 0xff000080u);  // clipped
    overlay.end();
    page.backdrop = ui::kBackdropNone;
    return window.present_over(ui::picture(g_own, kOwnW, kOwnH, kOwnW * 4), page, now);
  }
  if (!strcmp(screen, "page")) {
    page.title = "Diagnostics";
    page.items = &rows;
    page.status = "12:04";
    page.add_line("Choose a test.");
    page.hint = "Push to choose, BACK to go back";
    return window.show(page, now);
  }
  if (!strcmp(screen, "surface")) {
    bool rebound = false;
    if (!own.bind(window.frame(), false, &rebound)) return false;
    lv_obj_t* scr = own.screen();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_t* arc = lv_arc_create(scr);
    lv_obj_set_size(arc, 300, 300);
    lv_obj_align(arc, LV_ALIGN_LEFT_MID, 60, 0);
    lv_arc_set_value(arc, 70);
    lv_obj_t* label = lv_label_create(scr);
    lv_label_set_text(label, "3450 rpm");
    lv_obj_set_style_text_color(label, lv_color_hex(0xffffff), 0);
    lv_obj_align(label, LV_ALIGN_RIGHT_MID, -80, 0);
    lv_obj_invalidate(scr);
    return window.show(own);
  }
  app::log_info("cpu-app: no screen \"%s\"", screen);
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  app::log_init("cpu-app");
  const char* screen = "over";
  for (int i = 1; i + 1 < argc; ++i) {
    if (!strcmp(argv[i], "--screen")) screen = argv[++i];
  }
  app::Lifecycle lifecycle;
  const int started = lifecycle.init(argc, argv);
  if (started != 0) return started;
  fill_game();
  ui::Window window;
  const bool over = strcmp(screen, "page") && strcmp(screen, "surface");  // a picture under the page
  const ui::WindowConfig config = {"NBT CPU frames", 0, 0, over, NULL, 0};
  if (!window.open(lifecycle, config) || !lifecycle.send_ready()) return 1;
  int status = 0;
  if (window.has_window()) {
    ui::Surface own;
    const bool cpu = window.video().cpu_only();
    const bool shown = cpu && show(window, screen, own, app::monotonic_ms());
    app::log_info("cpu-app: %s %s", screen, shown ? "shown" : cpu ? "not shown" : "no CPU window");
    status = shown ? 0 : 1;
    while (!lifecycle.stopping()) {
      lifecycle.tick(app::monotonic_ms(), screen, NULL);
      window.wait(200);
    }
    own.release();
  }
  window.close();
  lifecycle.close_fds();
  return status;
}

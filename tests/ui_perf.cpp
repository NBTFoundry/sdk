// SPDX-License-Identifier: MPL-2.0
/* The UI kit's cost per move (make perf; make test runs it too): on the
 * kit's test pages at the panel's size, in each theme, with motion, a move
 * of the focus, and a change to a page of another depth, is drawn frame by
 * frame (16 ms apart) until it rests. Prints
 * what each move costs (frames drawn, pixels redrawn, time on this machine)
 * and fails when the work grows past the budgets below, or a page at rest
 * still draws: the car's CPU pays every pixel (docs/ui.md, "Motion").
 *
 * Then the original NBT's frames drawn by the CPU (Window::present_over,
 * nbt/ui/picture.hpp): an emulator's frame with what floats over it put
 * together, and converted into the display's pixels as nbt-runner does
 * (kd::blit); the bytes handed to the display have budgets.
 *
 * Time is printed only (it depends on the machine): before a release,
 * compare it with the last release's (skill release-version). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nbt/app/video_kd.hpp"
#include "nbt/ui/motion.hpp"
#include "nbt/ui/picture.hpp"
#include "nbt/ui/theme.hpp"
#include "ui_pages.hpp"

using namespace nbt::ui;

namespace {

const int kWidth = 1280, kHeight = 480;  // the panel
const uint64_t kStepMs = 16, kMoveMs = 400;
const unsigned kMoves = 12;

struct Budget {
  const char* page;
  unsigned frames;  // drawn frames per move, at most
  unsigned kpx;     // pixels redrawn per move, at most (thousands)
  bool rests;       // still after a move: draws nothing, nothing due
};

/* About 1.5 times what each needed when set (SDK 0.21.1): more is a
 * regression, or a change that says why in the commit that raises it. */
const Budget kBudgets[] = {
    {"list", 14, 1400, true},
    {"list-long", 14, 1600, true},
    {"grid", 20, 1100, false},  // the focused tile's long name scrolls
    {"grid-tabs", 14, 1000, false},
    /* The answer's slide redraws the whole box each frame: half the panel,
     * three times a list's move. */
    {"dialog", 14, 3400, true},
};

uint64_t now_us() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

struct PerfFrame : Frame {
  PerfFrame() {
    width = kWidth;
    height = kHeight;
    stride = width * 4;
    pixels = static_cast<unsigned char*>(calloc(stride, height));
  }
  ~PerfFrame() { free(pixels); }
};

void move(Page& p) {
  if (p.dialog && p.dialog->item_count) {
    p.dialog->focus = (p.dialog->focus + 1) % p.dialog->item_count;
  } else {
    const size_t n = p.item_count();
    p.focus = n ? (p.focus + 1) % n : 0;
  }
}

/* One page in one theme; false when over budget. */
bool measure(const Budget& b, Theme theme, const char* theme_name) {
  set_theme(theme);
  test::Gallery gallery;
  gallery.fill();
  Page p;
  if (!gallery.page(b.page, p)) {
    fprintf(stderr, "ui-perf: no page %s\n", b.page);
    return false;
  }
  PerfFrame frame;
  PageRenderer r;
  Area changed;
  uint64_t now = 1000;
  r.animate(p, now);
  uint64_t start = now_us();
  if (!r.render(p, frame, &changed)) return false;
  const uint64_t full_us = now_us() - start;
  for (uint64_t t = 0; t < kMoveMs; t += kStepMs) {  // what comes with the page settles
    r.animate(p, now += kStepMs);
    r.render(p, frame, &changed);
  }
  unsigned drawn = 0;
  uint64_t pixels = 0, spent = 0, worst = 0;
  bool still = true;
  for (unsigned m = 0; m < kMoves; ++m) {
    move(p);
    for (uint64_t t = 0; t < kMoveMs; t += kStepMs) {
      start = now_us();
      r.animate(p, now);
      if (!r.render(p, frame, &changed)) return false;
      const uint64_t took = now_us() - start;
      spent += took;
      if (took > worst) worst = took;
      if (!changed.empty()) {
        ++drawn;
        pixels += static_cast<uint64_t>(changed.width) * static_cast<uint64_t>(changed.height);
      }
      now += kStepMs;
    }
    // At rest: nothing to draw again, nothing due.
    r.animate(p, now);
    r.render(p, frame, &changed);
    if (b.rests && (!changed.empty() || r.due_ms(now))) still = false;
  }
  const double frames = static_cast<double>(drawn) / kMoves;
  const double kpx = static_cast<double>(pixels) / 1000.0 / kMoves;
  const bool ok = frames <= b.frames && kpx <= b.kpx && still;
  printf(
      "%-10s %-5s  full %5.2f ms  move: %4.1f frames (<= %2u)  %5.0f kpx (<= %4u)  %5.2f ms, "
      "slowest frame %4.2f ms%s%s\n",
      b.page, theme_name, full_us / 1000.0, frames, b.frames, kpx, b.kpx, spent / 1000.0 / kMoves,
      worst / 1000.0, still ? "" : "  STILL DRAWING AT REST", ok ? "" : "  OVER BUDGET");
  return ok;
}

/* A page change to another depth: what is under the title slides in from
 * the side (docs/ui.md, "Motion"). NBT Manager gives every page its depth,
 * so each of its page changes pays this. */
struct Enter {
  const char* from;
  const char* to;   // one deeper, and back
  unsigned frames;  // drawn frames per change, at most
  unsigned kpx;     // pixels redrawn per change, at most (thousands)
};

/* A page change draws the whole panel once (614 kpx) whatever it does. The
 * slide may cost no more than the costliest move above, the dialog's: it
 * needs 5 frames and 2688 kpx (the panel, then what is under the title at
 * three steps and at rest). It took 10 whole frames, 6144 kpx, until it had
 * a budget (after SDK 0.28.0). */
const Enter kEnters[] = {
    {"grid-tabs", "list", 7, 3400},  // the application menu to its settings
    {"list", "list-long", 7, 3400},  // a menu to a long list
};

/* One pair of pages in one theme, there and back; false when over budget. */
bool measure_enter(const Enter& e, Theme theme, const char* theme_name) {
  set_theme(theme);
  test::Gallery gallery;
  gallery.fill();
  Page pages[2];
  if (!gallery.page(e.from, pages[0]) || !gallery.page(e.to, pages[1])) {
    fprintf(stderr, "ui-perf: no page %s or %s\n", e.from, e.to);
    return false;
  }
  pages[1].depth = 1;
  PerfFrame frame;
  PageRenderer r;
  Area changed;
  uint64_t now = 1000;
  for (uint64_t t = 0; t < kMoveMs; t += kStepMs) {  // the first page settles
    r.animate(pages[0], now += kStepMs);
    if (!r.render(pages[0], frame, &changed)) return false;
  }
  unsigned drawn = 0, most = 0;
  uint64_t pixels = 0, spent = 0, worst = 0;
  bool arrived = true;
  for (unsigned m = 0; m < kMoves; ++m) {
    Page& p = pages[(m + 1) % 2];
    unsigned frames = 0;
    for (uint64_t t = 0; t < kMoveMs; t += kStepMs) {
      const uint64_t start = now_us();
      r.animate(p, now);
      if (!r.render(p, frame, &changed)) return false;
      const uint64_t took = now_us() - start;
      spent += took;
      if (took > worst) worst = took;
      if (!changed.empty()) {
        ++frames;
        pixels += static_cast<uint64_t>(changed.width) * static_cast<uint64_t>(changed.height);
      }
      now += kStepMs;
    }
    drawn += frames;
    if (frames > most) most = frames;
    // Arrived: the very picture of the page shown at once.
    PerfFrame rest;
    PageRenderer still;
    if (!still.render(p, rest, NULL) || frame.digest() != rest.digest()) arrived = false;
  }
  const double frames = static_cast<double>(drawn) / kMoves;
  const double kpx = static_cast<double>(pixels) / 1000.0 / kMoves;
  const bool ok = most <= e.frames && kpx <= e.kpx && arrived;
  printf(
      "%-9s > %-9s %-5s  enter: %4.1f frames (<= %2u)  %5.0f kpx (<= %4u)  %5.2f ms, "
      "slowest frame %4.2f ms%s%s\n",
      e.from, e.to, theme_name, frames, e.frames, kpx, e.kpx, spent / 1000.0 / kMoves,
      worst / 1000.0, arrived ? "" : "  NOT THE PAGE AT REST", ok ? "" : "  OVER BUDGET");
  return ok;
}

/* A frame drawn by the CPU on the original NBT's 1280 x 480 desktop. */
struct CpuCase {
  const char* name;
  nbt::app::PixelLayout layout;  // the emulator's
  int over;                      // 0 nothing, 1 a badge in the corner, 2 a dimmed menu (all)
  unsigned kb;                   // handed to the display per frame, at most
};

/* About 1.05 times what each needs (set after SDK 0.22.0): the part of the
 * window with something in it, in the picture's layout. */
const CpuCase kCpuCases[] = {
    {"game", nbt::app::kPixelsRgb565, 0, 650},          // 640 x 480 at 16 bits
    {"game+badge", nbt::app::kPixelsRgb565, 1, 1250},   // almost the whole width
    {"menu", nbt::app::kPixelsRgb565, 2, 1250},         // the whole window, blended
    {"game-xrgb", nbt::app::kPixelsXrgb8888, 0, 1250},  // 640 x 480 at 32 bits
};

/* One case; false when over budget. */
bool measure_cpu(const CpuCase& c) {
  const int kGameW = 256, kGameH = 224, kRounds = 200;
  static uint32_t game[kGameW * kGameH];
  for (int i = 0; i < kGameW * kGameH; ++i) game[i] = static_cast<uint32_t>(i) * 2654435761u;
  const size_t bpp = c.layout == nbt::app::kPixelsRgb565 ? 2 : 4;
  Picture p = picture(game, kGameW, kGameH, kGameW * bpp, c.layout);
  p.h = kHeight;
  p.w = kHeight * 4 / 3;
  p.x = (kWidth - p.w) / 2;
  PerfFrame over;  // the page: clear, a badge, or dimmed with a menu box
  uint32_t* o = reinterpret_cast<uint32_t*>(over.pixels);
  Area areas[1] = {Area()};
  if (c.over == 1) {
    const Area badge = {kWidth - 150, 12, 130, 44};
    areas[0] = badge;
  } else if (c.over == 2) {
    const Area all = {0, 0, static_cast<size_t>(kWidth), static_cast<size_t>(kHeight)};
    areas[0] = all;
  }
  for (size_t y = areas[0].y; y < areas[0].y + areas[0].height; ++y) {
    for (size_t x = areas[0].x; x < areas[0].x + areas[0].width; ++x) {
      o[y * kWidth + x] = (y / 40) % 2 ? 0xff202020u : 0xb3000000u;  // opaque rows and dim ones
    }
  }
  Picture placed;
  if (!place(p, kWidth, kHeight, &placed)) return false;
  Area bounds = {static_cast<size_t>(placed.x), 0, static_cast<size_t>(placed.w),
                 static_cast<size_t>(kHeight)};
  bounds.add(areas[0]);
  const Area part = centred(kWidth, kHeight, bounds);
  Canvas canvas;
  canvas.layout = c.layout;
  canvas.width = static_cast<int>(part.width);
  canvas.height = static_cast<int>(part.height);
  canvas.stride = (part.width * bpp + 3) & ~static_cast<size_t>(3);
  canvas.x = static_cast<int>(part.x);
  canvas.y = static_cast<int>(part.y);
  canvas.pixels = static_cast<unsigned char*>(malloc(canvas.stride * part.height));
  int32_t* offsets = static_cast<int32_t*>(malloc((part.width + part.height) * sizeof(int32_t)));
  // The display's pixels: 16-bit, the desktop's (nbt/app/video_kd.hpp).
  static uint16_t display[kWidth * kHeight];
  nbt::app::kd::Bitmap bitmap;
  memset(&bitmap, 0, sizeof(bitmap));
  bitmap.pixels = reinterpret_cast<unsigned char*>(display);
  bitmap.pitch = kWidth * 2;
  bitmap.bytes = 2;
  bitmap.offset[0] = 11, bitmap.offset[1] = 5, bitmap.offset[2] = 0;
  bitmap.bits[0] = 5, bitmap.bits[1] = 6, bitmap.bits[2] = 5;
  const nbt::app::kd::Source source =
      c.layout == nbt::app::kPixelsRgb565 ? nbt::app::kd::kRgb565 : nbt::app::kd::kXrgb8888;
  uint64_t drawing = 0, showing = 0;
  for (int r = 0; r < kRounds; ++r) {
    game[r] ^= 0x5a5a5a5au;  // a new frame
    const uint64_t start = now_us();
    draw_picture(placed, canvas, offsets);
    if (c.over) blend(over, areas[0], canvas);
    const uint64_t drawn = now_us();
    nbt::app::kd::blit(bitmap, kWidth, kHeight, canvas.pixels, source, canvas.width, canvas.height,
                       canvas.stride, 1, canvas.x, canvas.y);
    showing += now_us() - drawn;
    drawing += drawn - start;
  }
  free(canvas.pixels);
  free(offsets);
  const unsigned kb = static_cast<unsigned>(canvas.stride * part.height / 1024);
  const bool ok = kb <= c.kb;
  printf("cpu %-10s %4dx%-3d %2u-bit %5u kB (<= %4u)  drawing %5.2f ms, showing %5.2f ms%s\n",
         c.name, canvas.width, canvas.height, static_cast<unsigned>(bpp * 8), kb, c.kb,
         drawing / 1000.0 / kRounds, showing / 1000.0 / kRounds, ok ? "" : "  OVER BUDGET");
  return ok;
}

}  // namespace

int main() {
  set_motion(true);
  const struct {
    Theme theme;
    const char* name;
  } themes[] = {{kThemeBmw, "bmw"}, {kThemeMini, "mini"}, {kThemeSupra, "supra"},
               {kThemeSport, "sport"}};
  printf("ui-perf: %dx%d, motion on, %u moves per page, a frame every %u ms\n", kWidth, kHeight,
         kMoves, static_cast<unsigned>(kStepMs));
  bool ok = true;
  for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); ++t) {
    for (size_t i = 0; i < sizeof(kBudgets) / sizeof(kBudgets[0]); ++i) {
      ok = measure(kBudgets[i], themes[t].theme, themes[t].name) && ok;
    }
  }
  printf("ui-perf: a page of another depth comes in, %u changes per pair\n", kMoves);
  for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); ++t) {
    for (size_t i = 0; i < sizeof(kEnters) / sizeof(kEnters[0]); ++i) {
      ok = measure_enter(kEnters[i], themes[t].theme, themes[t].name) && ok;
    }
  }
  printf("ui-perf: frames drawn by the CPU (the original NBT), %dx%d, an emulator's 256x224 at 4:3\n",
         kWidth, kHeight);
  for (size_t i = 0; i < sizeof(kCpuCases) / sizeof(kCpuCases[0]); ++i) {
    ok = measure_cpu(kCpuCases[i]) && ok;
  }
  if (!ok) fprintf(stderr, "ui-perf: over budget (tests/ui_perf.cpp)\n");
  return ok ? 0 : 1;
}

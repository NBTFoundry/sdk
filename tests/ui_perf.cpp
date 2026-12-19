// SPDX-License-Identifier: MPL-2.0
/* The UI kit's cost per move (make perf; make test runs it too): on the
 * kit's test pages at the panel's size, in each theme, with motion, a move
 * of the focus is drawn frame by frame (16 ms apart) until it rests. Prints
 * what each move costs (frames drawn, pixels redrawn, time on this machine)
 * and fails when the work grows past the budgets below, or a page at rest
 * still draws: the car's CPU pays every pixel (docs/ui.md, "Motion").
 *
 * Time is printed only (it depends on the machine): before a release,
 * compare it with the last release's (skill release-version). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nbt/ui/motion.hpp"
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

}  // namespace

int main() {
  set_motion(true);
  const struct {
    Theme theme;
    const char* name;
  } themes[] = {{kThemeBmw, "bmw"}, {kThemeMini, "mini"}, {kThemeSupra, "supra"}};
  printf("ui-perf: %dx%d, motion on, %u moves per page, a frame every %u ms\n", kWidth, kHeight,
         kMoves, static_cast<unsigned>(kStepMs));
  bool ok = true;
  for (size_t t = 0; t < sizeof(themes) / sizeof(themes[0]); ++t) {
    for (size_t i = 0; i < sizeof(kBudgets) / sizeof(kBudgets[0]); ++i) {
      ok = measure(kBudgets[i], themes[t].theme, themes[t].name) && ok;
    }
  }
  if (!ok) fprintf(stderr, "ui-perf: over budget (tests/ui_perf.cpp)\n");
  return ok ? 0 : 1;
}

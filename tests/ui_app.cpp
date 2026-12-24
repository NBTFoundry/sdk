// SPDX-License-Identifier: MPL-2.0
/* The UI kit's test application, built for the desktop, the head unit, as a
 * module and as a guest. In a health check it draws every test page
 * (tests/ui_pages.hpp) in each theme, in English, Japanese, Russian and Korean, and logs a
 * digest of each: `make vm-ui` checks that the QNX 6.5 VM draws the same
 * pixels as the desktop. In a user launch it is a demo of the kit: the pages
 * one after the other (left and right), their moves and choices. */
#include <stdio.h>
#include <string.h>

#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/window.hpp"
#include "ui_pages.hpp"

using namespace nbt;
using ui::test::Gallery;
using ui::test::kPageCount;
using ui::test::kPages;

namespace {

void digests(ui::Window& window, app::Lifecycle& lifecycle, Gallery& g) {
  const uint64_t started = app::monotonic_ms();
  const ui::Language languages[] = {ui::kEnglish, ui::kJapanese, ui::kRussian, ui::kKorean};
  for (unsigned t = 0; t < 3; ++t) {
    for (size_t l = 0; l < sizeof(languages) / sizeof(languages[0]); ++l) {
      ui::set_language(languages[l]);
      g.fill();
      for (size_t n = 0; n < kPageCount; ++n) {
        ui::Page p;
        g.page(kPages[n], p);
        p.theme = static_cast<int>(t);
        memset(window.frame().pixels, 0, window.frame().stride * window.frame().height);
        window.renderer().invalidate();
        window.show(p, 0);  // the time fixed: the spinner where it starts
        app::log_info("ui page %s-%s-%s %08x", kPages[n], ui::theme_code(static_cast<ui::Theme>(t)),
                      ui::language_code(languages[l]), window.frame().digest());
        lifecycle.tick(app::monotonic_ms(), "pages", NULL);  // the heartbeat, page by page
      }
    }
  }
  app::log_info("ui pages done in %u ms", static_cast<unsigned>(app::monotonic_ms() - started));
}

}  // namespace

int main(int argc, char** argv) {
  app::log_init("ui-app");
  app::Lifecycle lifecycle;
  const int started = lifecycle.init(argc, argv);
  if (started != 0) return started;
  ui::Window window;
  ui::WindowConfig config = {"NBT UI kit", 0, 0, false, NULL, 0};
  if (!window.open(lifecycle, config)) return 1;
  if (!lifecycle.send_ready()) return 1;
  Gallery g;
  g.fill();
  if (!window.has_window()) {  // a health check: the pages, then done
    digests(window, lifecycle, g);
    window.close();
    lifecycle.close_fds();
    return 0;
  }

  ui::set_language(ui::language_from_code(lifecycle.language()));
  g.fill();
  size_t shown = 0;
  char toast[64] = "";
  uint64_t toast_until = 0;
  ui::Page page;
  size_t focus[kPageCount] = {0};
  while (!lifecycle.stopping()) {
    const uint64_t now = app::monotonic_ms();
    g.page(kPages[shown], page);
    page.focus = focus[shown];
    page.toast = toast[0] && now < toast_until ? toast : page.toast;
    window.poll(now);
    for (ui::NavEvent e; window.next(now, &e);) {
      const ui::Action a = window.handle(page, e);
      focus[shown] = page.focus;
      switch (a.kind) {
        case ui::Action::kQuit:
          lifecycle.request_stop();
          break;
        case ui::Action::kChoose:
        case ui::Action::kAnswer: {
          ui::Item item = ui::Item();
          if (a.kind == ui::Action::kChoose) page.items->get(a.index, item);
          snprintf(toast, sizeof(toast), "%s %u", a.kind == ui::Action::kChoose ? item.text : "Answer",
                   static_cast<unsigned>(a.index + 1));
          toast_until = now + 1500;
          break;
        }
        case ui::Action::kOther:
          if (e.key == ui::kNavRight || e.key == ui::kNavLeft) {
            shown = (shown + (e.key == ui::kNavRight ? 1 : kPageCount - 1)) % kPageCount;
          }
          break;
        case ui::Action::kBack:
        case ui::Action::kDismiss:
          shown = (shown + kPageCount - 1) % kPageCount;
          break;
        default:
          break;
      }
      g.page(kPages[shown], page);
      page.focus = focus[shown];
      page.toast = toast[0] && now < toast_until ? toast : page.toast;
    }
    lifecycle.tick(now, kPages[shown], NULL);
    window.show(page, now);
    window.wait(toast[0] && now < toast_until ? static_cast<unsigned>(toast_until - now) : 250);
  }
  window.close();
  lifecycle.close_fds();
  return 0;
}

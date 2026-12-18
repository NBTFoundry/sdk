// SPDX-License-Identifier: MPL-2.0
/* The UI kit's test pages: every piece of a page, for the gallery
 * (tests/ui_gallery.cpp), the unit tests and the test application
 * (tests/ui_app.cpp), whose digests the QNX 6.5 VM compares. */
#ifndef NBT_TESTS_UI_PAGES_HPP
#define NBT_TESTS_UI_PAGES_HPP

#include <stdio.h>
#include <string.h>

#include "nbt/ui/art.hpp"
#include "nbt/ui/draw.hpp"
#include "nbt/ui/kit_text.hpp"
#include "nbt/ui/qr.hpp"
#include "nbt/ui/renderer.hpp"

namespace nbt {
namespace ui {
namespace test {

/* A list as long as wanted, made up as it is read. */
class Numbered : public Items {
 public:
  explicit Numbered(size_t n) : n_(n) {}
  size_t count() const { return n_; }
  void get(size_t i, Item& item) const {
    snprintf(text_, sizeof(text_), "Row %u", static_cast<unsigned>(i + 1));
    snprintf(value_, sizeof(value_), "%u KB", static_cast<unsigned>(i * 37 % 900));
    item.text = text_;
    item.detail = NULL;
    item.value = value_;
    item.icon = NULL;
    item.style = kItemEntry;
    item.flags = 0;
  }

 private:
  size_t n_;
  mutable char text_[32], value_[32];
};

inline int card(void* context, const DrawContext& where) {
  (void)context;
  const int32_t w = (where.right - where.left) / 2 - draw::px(4);
  const int32_t h = where.bottom - where.top - draw::px(8);
  for (int i = 0; i < 2; ++i) {
    const int32_t x = where.left + i * (w + draw::px(8));
    lv_obj_t* body =
        draw::row(where.colors, where.screen, x, where.top, w, h, where.focus == static_cast<size_t>(i), false);
    if (!body) return -1;
    lv_obj_t* value = draw::label(body, i ? "92" : "3 450", where.fonts.code, where.colors.foreground,
                                  draw::px(10), draw::px(10), w - draw::px(20));
    if (!value) return -1;
    if (!draw::label(body, i ? "Coolant, °C" : "rpm", where.fonts.line, where.colors.muted, draw::px(10),
                     h - lv_font_get_line_height(where.fonts.line) - draw::px(8), w - draw::px(20))) {
      return -1;
    }
  }
  return 0;
}

struct Gallery {
  ItemList<12> menu, tiles, choices, nothing;
  Numbered long_list;
  Dialog quit, failed;
  Custom gauges;
  QrCode qr;

  Gallery() : long_list(240) { qr.encode("nbtmanager://pair?wifi=NBT-4F2A&code=482913"); }

  void fill() {
    menu.clear();
    menu.add("Fault codes", kItemEntry, "3", kItemWarn);
    menu.set_detail(0, "Engine, gearbox");
    menu.add("Live data");
    menu.set_detail(1, "Sensors");
    menu.add("Battery", kItemEntry, "12.4 V");
    menu.add("Service", kItemEntry, kit::word(kit::K_ON));
    menu.add("A long sentence that does not fit on the row at all, cut with dots", kItemEntry, NULL,
             kItemSmall);
    menu.add(kit::word(kit::K_SETTINGS));
    menu.add(kit::word(kit::K_QUIT), kItemAction);
    tiles.clear();
    const char* names[] = {"Arcade", "Gauges", "Diagnostics", "Phone", "Console", "Player",
                           "An emulator with a long name"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
      tiles.add(names[i], kItemEntry, NULL, i == 3 ? kItemActive : 0);
    }
    choices.clear();
    choices.add(kit::word(kit::K_CANCEL));
    quit = Dialog();
    quit.title = kit::word(kit::K_QUIT);
    quit.text = kit::word(kit::K_CLOSE_HINT);
    quit.lines = 2;
    quit.items[0] = kit::word(kit::K_RESUME);
    quit.items[1] = kit::word(kit::K_QUIT);
    quit.item_count = 2;
    quit.focus = 1;
    gauges.draw = &card;
    gauges.hit = NULL;
    gauges.context = NULL;
    gauges.key = 1;
  }

  /* Page `name`; false when there is none. */
  bool page(const char* name, Page& p) {
    p = Page();
    p.title = "Diagnostics";
    if (!strcmp(name, "list")) {
      p.status = "12:04";
      p.items = &menu;
      p.focus = 2;
      p.header.gear = true;
      p.header.link = kLinkUsb;
      p.hint = kit::word(kit::K_CHOOSE_HINT);
    } else if (!strcmp(name, "list-long")) {
      p.title = "Files";
      p.add_line("240 files");
      p.items = &long_list;
      p.focus = 150;
    } else if (!strcmp(name, "grid")) {
      p.title = "NBT Manager";
      p.items = &tiles;
      p.list = kListGrid;
      p.focus = 6;
      p.header.tabs[0] = kit::word(kit::K_ICONS);
      p.header.tabs[1] = kit::word(kit::K_LIST);
      p.header.tab_count = 2;
      p.header.gear = true;
      p.header.link = kLinkWifi;
    } else if (!strcmp(name, "grid-tabs")) {
      p.title = "NBT Manager";
      p.items = &tiles;
      p.list = kListGrid;
      p.header.tabs[0] = kit::word(kit::K_ICONS);
      p.header.tabs[1] = kit::word(kit::K_LIST);
      p.header.tab_count = 2;
      p.header.gear = true;
      p.header.link = kLinkNone;
      p.focus = p.tabs_slot();
    } else if (!strcmp(name, "wait")) {
      p.title = kit::word(kit::K_LOADING);
      p.add_line(kit::word(kit::K_STARTING));
      p.add_line(kit::word(kit::K_PLEASE_WAIT));
      p.spinner = true;
      p.spin_angle = 120;
    } else if (!strcmp(name, "progress")) {
      p.title = "Installing";
      p.add_line("Gauges 0.6.2");
      p.add_line("12.4 MB of 30.1 MB");
      p.progress = 41;
      p.step_label = "Unpacking";
      p.step_progress = 70;
      p.busy = true;
    } else if (!strcmp(name, "dialog")) {
      p.items = &menu;
      p.dialog = &quit;
    } else if (!strcmp(name, "notice")) {
      p.items = &menu;
      p.toast = "Saved";
      p.badge = "60 fps";
    } else if (!strcmp(name, "code")) {
      p.title = "Pairing";
      p.add_line("Enter this code on the phone");
      p.aside = "1/2";
      p.code = "482 913";
    } else if (!strcmp(name, "qr")) {
      p.title = "Pairing";
      p.add_line("Scan with the phone");
      p.add_line("or enter the code");
      p.qr = &qr;
    } else if (!strcmp(name, "pairing")) {
      p.title = "Pairing";
      p.add_line("Scan with the phone");
      p.add_line("or enter the code");
      p.qr = &qr;
      p.items = &choices;
      p.art = &art::kPairing;
    } else if (!strcmp(name, "done")) {
      p.title = "Gauges";
      p.add_line("Installed");
      p.spinner = true;  // centred, as a wait
      p.art = &art::kSuccess;
    } else if (!strcmp(name, "empty")) {
      p.title = "Files";
      p.add_line("No files yet");
      p.items = &nothing;
      p.art = &art::kEmpty;
      p.header.gear = true;
      p.focus = p.gear_slot();
    } else if (!strcmp(name, "failed")) {
      p.items = &menu;
      p.focus = 1;
      failed.title = kit::word(kit::K_ERROR);
      failed.text = "The game could not be read from the files folder.";
      failed.lines = 3;
      failed.items[0] = kit::word(kit::K_RETRY);
      failed.items[1] = kit::word(kit::K_QUIT);
      failed.item_count = 2;
      failed.focus = 0;
      failed.art = &art::kFailure;
      p.dialog = &failed;
    } else if (!strcmp(name, "custom")) {
      p.title = "Gauges";
      p.custom = &gauges;
      p.hint = kit::word(kit::K_HOLD_BACK_HINT);
    } else if (!strcmp(name, "overlay")) {
      p.backdrop = kBackdropNone;
      p.dialog = &quit;
      p.badge = "60 fps";
    } else {
      return false;
    }
    return true;
  }
};

static const char* const kPages[] = {"list",   "list-long", "grid", "grid-tabs", "wait",   "progress",
                                     "dialog", "notice",    "code", "qr",        "custom", "overlay",
                                     "pairing", "done",     "empty",     "failed"};
static const size_t kPageCount = sizeof(kPages) / sizeof(kPages[0]);

}  // namespace test
}  // namespace ui
}  // namespace nbt

#endif  // NBT_TESTS_UI_PAGES_HPP

// SPDX-License-Identifier: MPL-2.0
/* The emulator's page in the phone app (capability `companion`, bridge 1.11
 * for a module or guest): the game list, where a tap starts a game, and while
 * one plays Pause or Resume, Save and Load state with the slot, Reset and
 * Close game, with the last notice. Built twice a second, or at once after a
 * tap; the car's own menus follow what the phone does. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_state.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace retro {

namespace {

const char* const kSlotNames[] = {"1", "2", "3", "4"};
const unsigned kSlots = sizeof(kSlotNames) / sizeof(kSlotNames[0]);
const uint64_t kRebuildMs = 500;

/* A label as a page text: tabs and control characters become spaces. */
void page_text(const char* in, char* out, size_t size) {
  size_t n = 0;
  for (; in[n] && n + 1 < size && n < NBT_COMPANION_TEXT_MAX; ++n) {
    const unsigned char c = static_cast<unsigned char>(in[n]);
    out[n] = c < 0x20 || c == 0x7f ? ' ' : in[n];
  }
  /* Not inside a UTF-8 character when cut short. */
  while (in[n] && n > 0 && (static_cast<unsigned char>(in[n]) & 0xc0) == 0x80) --n;
  out[n] = '\0';
  if (!out[0]) snprintf(out, size, "?");
}

/* A row's key: its place in the list, decimal. */
bool row_index(const Host& h, const char* key, size_t* out) {
  char* end = NULL;
  const unsigned long v = strtoul(key, &end, 10);
  if (!key[0] || *end || (key[0] == '0' && key[1]) || v >= h.list_count) return false;
  *out = static_cast<size_t>(v);
  return true;
}

void start_game(Host& h, size_t row, uint64_t now) {
  if (load_game(h, h.list_order[row])) {
    h.menu.close();
    h.menu_kind = kMenuClosed;
    app::log_info("phone: started game");
  } else {
    notice(h, now, "Cannot start %s", h.list_labels[row]);
    open_games_menu(h); /* the car shows the list again */
  }
}

void game_action(Host& h, const app::Companion::Event& ev, uint64_t now) {
  if (!strcmp(ev.id, "pause")) {
    if (h.menu_kind == kMenuClosed) open_pause_menu(h);
  } else if (!strcmp(ev.id, "resume")) {
    if (h.menu_kind == kMenuPause) {
      h.menu.close();
      h.menu_kind = kMenuClosed;
    }
  } else if (!strcmp(ev.id, "save")) {
    notice(h, now, save_state(h) ? "State saved in slot %u" : "Cannot save slot %u", h.slot);
  } else if (!strcmp(ev.id, "load")) {
    notice(h, now, load_state(h) ? "State of slot %u loaded" : "Slot %u is empty", h.slot);
  } else if (!strcmp(ev.id, "slot")) {
    const unsigned slot = static_cast<unsigned>(atoi(ev.value));
    if (slot >= 1 && slot <= kSlots) {
      h.slot = slot;
      if (h.menu_kind == kMenuPause) { /* its rows name the slot */
        const size_t focus = h.menu.focus();
        open_pause_menu(h);
        h.menu.set_focus(focus);
      }
    }
  } else if (!strcmp(ev.id, "reset")) {
    retro_reset();
    notice(h, now, "Reset");
  } else if (!strcmp(ev.id, "close")) {
    unload_game(h);
    open_games_menu(h);
  }
}

}  // namespace

void phone_init(Host& h) {
  app::log_info("phone page %s", h.phone.init() ? "on" : "off");
}

void phone_poll(Host& h, uint64_t now) {
  app::Companion::Event ev;
  while (h.phone.available() && h.phone.next(&ev)) {
    app::log_info("phone: %s %s", ev.id, ev.value);
    h.phone_dirty = h.screen_dirty = true;
    unsigned first = 0;
    size_t row = 0;
    if (!strcmp(ev.id, "games")) {
      if (app::Companion::window(ev, &first)) {
        if (first < h.list_count) h.phone_window = first;
      } else if (row_index(h, ev.value, &row)) {
        start_game(h, row, now);
      }
    } else if (h.loaded) {
      game_action(h, ev, now);
    }
  }
}

void phone_show(Host& h, uint64_t now) {
  if (!h.phone.available() || (!h.phone_dirty && now - h.phone_shown_ms < kRebuildMs)) return;
  h.phone_dirty = false;
  h.phone_shown_ms = now;
  app::Companion& p = h.phone;
  char text[NBT_COMPANION_TEXT_MAX + 1], name[NBT_COMPANION_TEXT_MAX + 1];
  p.begin();
  p.title(h.config.system ? h.config.system : "Games");
  if (h.loaded) {
    char line[2 * NBT_COMPANION_TEXT_MAX];
    page_text(h.title, name, sizeof(name));
    snprintf(line, sizeof(line), "%s: %s", h.menu_kind == kMenuPause ? "Paused" : "Playing", name);
    page_text(line, text, sizeof(text));
    p.text(text);
    if (h.menu_kind == kMenuPause) {
      p.button("resume", "Resume");
    } else {
      p.button("pause", "Pause");
    }
    snprintf(text, sizeof(text), "Save state (slot %u)", h.slot);
    p.button("save", text);
    snprintf(text, sizeof(text), "Load state (slot %u)", h.slot);
    p.button("load", text);
    p.choice("slot", "Slot", kSlotNames[(h.slot - 1) % kSlots], kSlotNames, kSlots);
    p.button("reset", "Reset");
    p.button("close", "Close game");
  } else {
    p.text(h.list_count ? "Choose a game." : "No games yet: send them from this app's Files.");
  }
  if (h.notice[0] && now < h.notice_until_ms) {
    page_text(h.notice, text, sizeof(text));
    p.text(text);
  }
  if (h.list_count) {
    if (h.phone_window >= h.list_count) h.phone_window = 0;
    static char keys[NBT_COMPANION_ROWS_MAX][12];
    static char labels[NBT_COMPANION_ROWS_MAX][NBT_COMPANION_TEXT_MAX + 1];
    app::Companion::Row rows[NBT_COMPANION_ROWS_MAX];
    size_t n = 0;
    for (size_t i = h.phone_window; i < h.list_count && n < NBT_COMPANION_ROWS_MAX; ++i, ++n) {
      snprintf(keys[n], sizeof(keys[n]), "%u", static_cast<unsigned>(i));
      page_text(h.list_labels[i], labels[n], sizeof(labels[n]));
      rows[n].key = keys[n];
      rows[n].text = labels[n];
    }
    p.list("games", "Games", static_cast<unsigned>(h.list_count),
           static_cast<unsigned>(h.phone_window), rows, n);
  }
  (void)p.publish();
}

}  // namespace retro
}  // namespace nbt

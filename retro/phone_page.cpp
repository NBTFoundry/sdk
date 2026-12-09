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
#include "nbt/ui/kit_text.hpp"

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
    close_menu(h);
    app::log_info("phone: started game");
  } else {
    notice(h, now, R_CANNOT_START, h.list_labels[row]);
    open_games_menu(h); /* the car shows the list again */
  }
}

void game_action(Host& h, const app::Companion::Event& ev, uint64_t now) {
  char slot[12];
  snprintf(slot, sizeof(slot), "%u", h.slot);
  if (!strcmp(ev.id, "pause")) {
    if (h.menu_kind == kMenuClosed) open_pause_menu(h);
  } else if (!strcmp(ev.id, "resume")) {
    if (h.menu_kind == kMenuPause) close_menu(h);
  } else if (!strcmp(ev.id, "save")) {
    notice(h, now, save_state(h) ? R_STATE_SAVED : R_CANNOT_SAVE, slot);
  } else if (!strcmp(ev.id, "load")) {
    notice(h, now, load_state(h) ? R_STATE_LOADED : R_SLOT_EMPTY, slot);
  } else if (!strcmp(ev.id, "slot")) {
    const unsigned value = static_cast<unsigned>(atoi(ev.value));
    if (value >= 1 && value <= kSlots) h.slot = value; /* the car's rows follow */
  } else if (!strcmp(ev.id, "reset")) {
    retro_reset();
    notice(h, now, R_RESET);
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
  char text[NBT_COMPANION_TEXT_MAX + 1], name[NBT_COMPANION_TEXT_MAX + 1], slot[12];
  p.begin();
  p.title(h.config.system ? h.config.system : word(R_GAMES));
  if (h.loaded) {
    char line[2 * NBT_COMPANION_TEXT_MAX];
    page_text(h.title, name, sizeof(name));
    ui::textf(line, sizeof(line), word(h.menu_kind == kMenuPause ? R_PAUSED : R_PLAYING), name);
    page_text(line, text, sizeof(text));
    p.text(text);
    if (h.menu_kind == kMenuPause) {
      p.button("resume", ui::kit::word(ui::kit::K_RESUME));
    } else {
      p.button("pause", word(R_PAUSE));
    }
    snprintf(slot, sizeof(slot), "%u", h.slot);
    ui::textf(line, sizeof(line), word(R_SAVE_STATE), slot);
    page_text(line, text, sizeof(text));
    p.button("save", text);
    ui::textf(line, sizeof(line), word(R_LOAD_STATE), slot);
    page_text(line, text, sizeof(text));
    p.button("load", text);
    p.choice("slot", word(R_SLOT_LABEL), kSlotNames[(h.slot - 1) % kSlots], kSlotNames, kSlots);
    p.button("reset", word(R_RESET));
    p.button("close", word(R_CLOSE_GAME));
  } else {
    p.text(word(h.list_count ? R_CHOOSE_GAME : R_NO_GAMES_PHONE));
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
    p.list("games", word(R_GAMES), static_cast<unsigned>(h.list_count),
           static_cast<unsigned>(h.phone_window), rows, n);
  }
  (void)p.publish();
}

}  // namespace retro
}  // namespace nbt

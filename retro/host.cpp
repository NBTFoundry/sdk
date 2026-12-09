// SPDX-License-Identifier: MPL-2.0
/* The libretro host's loop: the bridge, the window, sound, controls, the game
 * list and the pause menu around one statically linked core. */
#include <new>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "host_state.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"
#include "nbt/frontend/hints.hpp"
#include "nbt/frontend/save_file.hpp"

namespace nbt {
namespace retro {

namespace {

enum PauseItem { kResume, kSave, kLoad, kSlot, kDisc, kReset, kGames, kQuit };
const unsigned kSlots = 4;
/* The loading screen's bar: the menus' panel and focus colours. */
const uint32_t kBarBack = 0x1b2230ffu, kBarDone = 0x2e6f8effu;

uint64_t monotonic_us() {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

struct Events {
  Host* h;
  uint64_t now;
};

void on_controller(void* context, const nbt_controller_wire_state& state,
                   const controller::Event& event) {
  Events* e = static_cast<Events*>(context);
  if (e->h->menu_kind != kMenuClosed) {
    e->h->menu_input.controller(state, event);
  } else {
    e->h->mapper.controller(state, event, e->now);
  }
}

void on_gamepad(void* context, const nbt_gamepad_wire_state& state) {
  Events* e = static_cast<Events*>(context);
  if (e->h->menu_kind != kMenuClosed) e->h->menu_input.gamepad(state, e->now);
  e->h->mapper.gamepad(state, e->now); /* the pad in use, menu or not */
}

/* The core's valid_extensions ("smc|sfc"), when the application lists none. */
void core_extensions(Host& h) {
  size_t n = 0;
  snprintf(h.extensions, sizeof(h.extensions), "%s",
           h.info.valid_extensions ? h.info.valid_extensions : "");
  for (char* p = h.extensions; *p && n < 16;) {
    char* bar = strchr(p, '|');
    const size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
    if (len && len < sizeof(h.extension_store[0])) {
      for (size_t i = 0; i < len; ++i) {
        const char c = p[i];
        h.extension_store[n][i] = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
      }
      h.extension_store[n][len] = '\0';
      h.extension_list[n] = h.extension_store[n];
      ++n;
    }
    if (!bar) break;
    p = bar + 1;
  }
  h.extension_list[n] = NULL;
}

void apply_settings(Host& h) {
  const app::Settings& s = h.lifecycle.settings();
  const char* aspect = s.get("aspect", "4-3");
  h.frame_options.aspect = !strcmp(aspect, "pixel")  ? frontend::kAspectInteger
                           : !strcmp(aspect, "full") ? frontend::kAspectStretch
                                                     : frontend::kAspectDisplay;
  const char* filter = s.get("filter", "sharp");
  h.frame_options.filter = !strcmp(filter, "smooth")    ? frontend::kFilterSmooth
                           : !strcmp(filter, "nearest") ? frontend::kFilterNearest
                                                        : frontend::kFilterSharp;
  h.show_fps = !strcmp(s.get("show_fps", "off"), "on");
  const char* skip = s.get("frameskip", "off");
  h.frameskip = !strcmp(skip, "auto") ? -1 : !strcmp(skip, "1") ? 1 : !strcmp(skip, "2") ? 2 : 0;
  app::log_set_debug(!strcmp(s.get("debug_log", "off"), "on"));
  const bool sound = strcmp(s.get("sound", "on"), "off") != 0;
  if (sound != h.sound) {
    h.sound = sound;
    h.audio.clear();
    h.pcm.set_route_wanted(sound);
  }
  h.options.apply(s);
  h.screen_dirty = true;
}

/* A core with several discs (and the calls to change them): the pause menu
 * gets a disc row after the slot. */
bool has_discs(const Host& h) {
  return h.disk.get_num_images && h.disk.get_image_index && h.disk.set_image_index &&
         h.disk.set_eject_state && h.disk.get_num_images() > 1;
}

PauseItem pause_item(const Host& h, size_t focus) {
  if (!h.menu_disc && focus >= kDisc) ++focus;
  return focus <= kQuit ? static_cast<PauseItem>(focus) : kQuit;
}

/* The next disc, as a player swaps them: open the lid, change the disc,
 * close the lid. */
void change_disc(Host& h, uint64_t now) {
  const unsigned count = h.disk.get_num_images();
  const unsigned index = h.disk.get_image_index();
  const unsigned next = index + 1 < count ? index + 1 : 0;
  bool ok = h.disk.set_eject_state(true) && h.disk.set_image_index(next);
  ok = h.disk.set_eject_state(false) && ok;
  char label[48] = "";
  if (!ok || !h.disk.get_image_label || !h.disk.get_image_label(next, label, sizeof(label))) {
    label[0] = '\0';
  }
  label[sizeof(label) - 1] = '\0';
  if (ok) {
    notice(h, now, "Disc %u of %u inserted%s%s", next + 1, count, label[0] ? ": " : "", label);
  } else {
    notice(h, now, "Cannot change to disc %u of %u", next + 1, count);
  }
}

void open_pause(Host& h) {
  char text[64];
  h.mapper.release_all();
  h.menu_input.reset();
  h.audio.clear();
  h.screen_dirty = true;
  h.menu_kind = kMenuPause;
  h.menu.open(h.title);
  h.menu.add("Resume");
  snprintf(text, sizeof(text), "Save state (slot %u)", h.slot);
  h.menu.add(text);
  snprintf(text, sizeof(text), "Load state (slot %u)", h.slot);
  h.menu.add(text);
  snprintf(text, sizeof(text), "Slot: %u", h.slot);
  h.menu.add(text);
  h.menu_disc = has_discs(h);
  if (h.menu_disc) {
    const unsigned count = h.disk.get_num_images(), index = h.disk.get_image_index();
    if (index < count) {
      snprintf(text, sizeof(text), "Disc: %u of %u", index + 1, count);
    } else {
      snprintf(text, sizeof(text), "Disc: none of %u", count);
    }
    h.menu.add(text);
  }
  h.menu.add("Reset");
  h.menu.add("Choose another game");
  h.menu.add("Quit");
  const int family = h.mapper.pad_family();
  snprintf(text, sizeof(text), "%s: %s to choose, %s to go back", frontend::input_name(family),
           frontend::confirm_name(family), frontend::cancel_name(family));
  h.menu.set_note(text);
}

/* The entries of the game list, in the order shown: every file by name, or
 * those the application describes, by label (without regard to case). */
void list_games(Host& h) {
  char (*labels)[kLabelSize] = h.list_labels;
  h.list_count = 0;
  for (size_t i = 0; i < h.files.count() && h.list_count < frontend::Menu::kMaxItems - 1; ++i) {
    char label[kLabelSize] = "";
    if (h.config.describe) {
      if (!h.config.describe(h.files.at(i).name, label, sizeof(label))) continue;
      label[sizeof(label) - 1] = '\0';
    }
    if (!label[0]) snprintf(label, sizeof(label), "%s", h.files.at(i).name);
    /* Insertion by label: a few hundred entries at most. */
    size_t at = h.list_count;
    for (; h.config.describe && at > 0 && strcasecmp(labels[at - 1], label) > 0; --at) {
      memcpy(labels[at], labels[at - 1], sizeof(label));
      h.list_order[at] = h.list_order[at - 1];
    }
    memcpy(labels[at], label, sizeof(label));
    h.list_order[at] = static_cast<uint16_t>(i);
    ++h.list_count;
  }
  for (size_t i = 0; i < h.list_count; ++i) h.menu.add(labels[i]);
}

void open_games(Host& h) {
  char title[96], last[97] = "";
  h.mapper.release_all();
  h.menu_input.reset();
  h.audio.clear();
  h.screen_dirty = true;
  h.files.load(h.lifecycle.files_dir(),
               h.config.extensions ? h.config.extensions : h.extension_list, h.config.folder_mains);
  h.menu_kind = kMenuGames;
  snprintf(title, sizeof(title), "%s: choose a game", h.config.system ? h.config.system : "Games");
  h.menu.open(title);
  list_games(h);
  if (!h.list_count) {
    h.menu.add("Quit");
    h.menu.set_note("No games yet. Send them from the NBT Manager phone app,",
                    "or import them from a USB stick: hold this app > Files.");
    return;
  }
  char path[768];
  size_t size = 0;
  void* text = data_path(h, ".", "last-game", path, sizeof(path))
                   ? frontend::save_file_read(path, sizeof(last) - 1, &size)
                   : NULL;
  if (text) {
    memcpy(last, text, size);
    free(text);
    const int found = h.files.find(last);
    for (size_t i = 0; found >= 0 && i < h.list_count; ++i) {
      if (h.list_order[i] == found) h.menu.set_focus(i);
    }
  }
  /* After the games: up from the first one reaches it. */
  h.menu.add("Quit");
  char note[64];
  snprintf(note, sizeof(note), "%u games", static_cast<unsigned>(h.list_count));
  h.menu.set_note(note);
}

void pause_choice(Host& h, uint64_t now) {
  switch (pause_item(h, h.menu.focus())) {
    case kResume:
      h.menu.close();
      break;
    case kSave:
      notice(h, now, save_state(h) ? "State saved in slot %u" : "Cannot save slot %u", h.slot);
      h.menu.close();
      break;
    case kLoad:
      notice(h, now, load_state(h) ? "State of slot %u loaded" : "Slot %u is empty", h.slot);
      h.menu.close();
      break;
    case kSlot:
    case kDisc: {
      if (pause_item(h, h.menu.focus()) == kSlot) {
        h.slot = h.slot % kSlots + 1;
      } else {
        change_disc(h, now);
      }
      const size_t focus = h.menu.focus();
      open_pause(h);
      h.menu.set_focus(focus);
      return;
    }
    case kReset:
      retro_reset();
      h.menu.close();
      break;
    case kGames:
      unload_game(h);
      open_games(h);
      return;
    default:
      h.quit = true;
      break;
  }
  if (!h.menu.is_open()) h.menu_kind = kMenuClosed;
}

void menu_keys(Host& h, uint64_t now) {
  for (frontend::MenuKey key; (key = h.menu_input.next(now)) != frontend::kMenuNone;) {
    const frontend::Menu::Result r = h.menu.key(key);
    h.screen_dirty = true;
    if (r == frontend::Menu::kClosed) { /* back: to the game, or the list stays */
      if (h.loaded) {
        h.menu_kind = kMenuClosed;
      } else {
        open_games(h); /* no game: the list stays */
      }
      return;
    }
    if (r != frontend::Menu::kSelected) continue;
    if (h.menu_kind == kMenuPause) {
      pause_choice(h, now);
    } else if (!h.list_count || h.menu.focus() >= h.list_count) {
      h.quit = true;
    } else if (load_game(h, h.list_order[h.menu.focus()])) {
      h.menu.close();
      h.menu_kind = kMenuClosed;
    }
    return;
  }
}

void input(Host& h, uint64_t now) {
  Events events = {&h, now};
  h.controller.poll(h.lifecycle.controller_fd(), &on_controller, &events);
  h.gamepad.poll(h.lifecycle.gamepad_fd(), now, &on_gamepad, &events);
  app::HostEvent ev;
  while (h.video.poll_event(&ev)) {
    if (ev.type == app::HostEvent::kClose) h.quit = true;
    h.screen_dirty = true; /* a key, or the window changed */
    if (ev.type != app::HostEvent::kKeyDown && ev.type != app::HostEvent::kKeyUp) continue;
    const bool down = ev.type == app::HostEvent::kKeyDown;
    if (h.menu_kind != kMenuClosed) {
      h.menu_input.host_key(ev.key, down);
    } else {
      h.mapper.host_key(ev.key, down);
    }
  }
  const frontend::Command command = h.mapper.poll(now);
  if (h.mapper.take_pad_change()) {
    const int family = h.mapper.pad_family();
    if (family >= 0) {
      notice(h, now, "%s connected", frontend::input_name(family));
    } else {
      notice(h, now, "Gamepad unplugged: the iDrive controller plays");
    }
  }
  if (command == frontend::kCommandQuit) h.quit = true;
  if (command == frontend::kCommandMenu && h.menu_kind == kMenuClosed && h.loaded) open_pause(h);
  if (h.menu_kind != kMenuClosed) menu_keys(h, now);
}

void draw(Host& h, uint64_t now) {
  const int w = h.video.window_width(), wh = h.video.window_height();
  h.frame.draw(w, wh, h.frame_options);
  h.overlay.begin(w, wh);
  const int scale = frontend::Overlay::scale_for(wh), line = frontend::Overlay::kGlyph * scale;
  if (h.show_fps && h.menu_kind == kMenuClosed) {
    /* The frames shown each second, and what one costs the core: near a
     * frame's time (16.7 ms at 60 fps), it has nothing to spare. */
    char fps[40];
    snprintf(fps, sizeof(fps), "%u fps %u.%u ms", h.fps, h.core_us_average / 1000u,
             h.core_us_average % 1000u / 100u);
    const int tw = frontend::Overlay::text_width(fps, scale);
    h.overlay.box(w - tw - line, line / 2, tw + line / 2, line + line / 2, 0x00000099u);
    h.overlay.text(w - tw - line * 3 / 4, line * 3 / 4, scale, fps, 0xffffffffu);
  }
  h.menu.draw(h.overlay, w, wh);
  if (h.notice[0] && now < h.notice_until_ms) {
    const int tw = frontend::Overlay::text_width(h.notice, scale);
    const int x = (w - tw) / 2, y = wh - 3 * line;
    h.overlay.box(x - line, y - line / 2, tw + 2 * line, 2 * line, 0x000000c0u);
    h.overlay.text(x, y, scale, h.notice, 0xffffffffu);
  }
  h.overlay.end();
  h.video.swap();
  h.screen_dirty = false;
  h.drawn_ms = now;
}

/* Whether the menus are drawn again: something they show changed, a notice
 * ran out, or half a second passed. */
bool menus_due(Host& h, uint64_t now) {
  if (h.notice[0] && now >= h.notice_until_ms) {
    h.notice[0] = '\0';
    h.screen_dirty = true;
  }
  return h.screen_dirty || now - h.drawn_ms >= 500;
}

/* Whether the frame about to run is drawn: a fixed frame skip draws one in
 * frameskip + 1; auto skips while the loop runs over a frame late, at most 3
 * in a row. A core that ignores GET_AUDIO_VIDEO_ENABLE draws them all. */
bool draw_this_frame(Host& h, uint64_t now) {
  bool skip = false;
  if (h.frameskip > 0) {
    skip = h.skipped < static_cast<unsigned>(h.frameskip);
  } else if (h.frameskip < 0) {
    skip = h.skipped < 3 && static_cast<double>(now) > h.next_frame_ms + h.frame_ms;
  }
  h.skipped = skip ? h.skipped + 1 : 0;
  return !skip;
}

/* Runs the core's frames due, and returns how many it drew; a queue of sound
 * well ahead holds them back. */
int run_frames(Host& h, uint64_t now) {
  int drawn = 0;
  if (!h.loaded || h.menu_kind != kMenuClosed) {
    h.next_frame_ms = static_cast<double>(now);
    return 0;
  }
  if (now - h.fps_since_ms >= 1000) {
    h.fps = h.frames_this_second;
    h.core_us_average = h.frames_this_second
                            ? static_cast<unsigned>(h.core_us_this_second / h.frames_this_second)
                            : 0;
    h.frames_this_second = 0;
    h.core_us_this_second = 0;
    h.fps_since_ms = now;
  }
  if (static_cast<double>(now) > h.next_frame_ms + 5 * h.frame_ms) {
    h.next_frame_ms = static_cast<double>(now); /* fell behind: start again from now */
  }
  for (int n = 0; n < 2 && static_cast<double>(now) >= h.next_frame_ms; ++n) {
    if (h.sound && h.pcm.active() && h.audio.fill() > 2 * h.audio.target()) break;
    // Two frames due: the first would be drawn over before any swap shows it.
    const bool covered = n == 0 && static_cast<double>(now) >= h.next_frame_ms + h.frame_ms;
    h.video_on = draw_this_frame(h, now) && !covered;
    const uint64_t start = monotonic_us();
    retro_run();
    flush_samples(h);
    const uint64_t spent = monotonic_us() - start;
    h.core_us_this_second += spent;
    h.game_core_us += spent;
    ++h.game_frames;
    if (spent > h.game_slowest_us) h.game_slowest_us = static_cast<unsigned>(spent);
    if (h.video_on) ++drawn;
    ++h.frames_this_second;
    h.next_frame_ms += h.frame_ms;
  }
  h.video_on = true;
  save_sram(h, false);
  return drawn;
}

int check_mode(Host& h) {
  app::log_stage("check");
  if (!h.lifecycle.send_ready()) return 1;
  while (!h.lifecycle.stopping()) {
    usleep(200000);
    h.lifecycle.tick(app::monotonic_ms(), NULL, NULL);
  }
  return 0;
}

int play(Host& h) {
  const app::VideoConfig window = {h.config.title ? h.config.title : "NBT", 1080, 405};
  app::log_stage("video");
  if (!h.video.init(h.lifecycle.surface_id(), &window) || !h.frame.init() || !h.overlay.init()) {
    app::log_info("video unavailable");
    return 1;
  }
  h.overlay.set_restore(false); /* the frame sets all its state at each draw */
  apply_settings(h);
  h.pcm.open(48000, &frontend::AudioQueue::render_callback, &h.audio, h.sound);
  app::log_stage("core");
  install_callbacks();
  retro_init();
  retro_get_system_info(&h.info);
  core_extensions(h);
  app::log_info("core %s %s", h.info.library_name ? h.info.library_name : "?",
                h.info.library_version ? h.info.library_version : "?");
  if (!h.lifecycle.send_ready()) return 1;
  phone_init(h);
  open_games(h);
  if (h.start_game) {
    const int found = h.files.find(h.start_game);
    if (found >= 0 && load_game(h, static_cast<size_t>(found))) {
      h.menu.close();
      h.menu_kind = kMenuClosed;
    } else if (found < 0) {
      app::log_info("--game: not in the files folder");
    }
  }
  while (!h.lifecycle.stopping() && !h.quit) {
    const uint64_t now = app::monotonic_ms();
    input(h, now);
    phone_poll(h, now);
    /* A new frame, or the menus when they changed, are drawn; a swap waits
     * for the panel. */
    const bool menus = !h.loaded || h.menu_kind != kMenuClosed;
    if (run_frames(h, now) || (menus && menus_due(h, now))) {
      // The next frame is due already: this swap does not wait for the display.
      // Waiting costs a late frame a whole refresh more, and a game whose
      // frames take a little longer than one refresh ran at two thirds of its
      // speed (PCSX in the car, 0.3.2).
      const bool late = h.loaded && h.menu_kind == kMenuClosed &&
                        static_cast<double>(app::monotonic_ms()) >= h.next_frame_ms;
      if (late != h.swap_now) {
        h.video.set_swap_interval(late ? 0 : 1);
        h.swap_now = late;
      }
      draw(h, now);
    } else if (!menus) {
      // Nothing due: asleep until the next frame, not woken every millisecond
      // to read the controls again (a sleep ends up to a tick late).
      const double left = h.next_frame_ms - static_cast<double>(app::monotonic_ms());
      usleep(left >= 3.0 ? static_cast<useconds_t>((left - 2.0) * 1000.0) : 1000);
    }
    bool changed = false;
    char status[25];
    snprintf(status, sizeof(status), "%.24s", h.loaded ? h.title : "Choosing a game");
    char* dot = h.loaded && !h.config.describe ? strrchr(status, '.') : NULL;
    if (dot) *dot = '\0';
    h.lifecycle.tick(now, status, &changed);
    if (changed) apply_settings(h);
    if (h.lifecycle.consume_show_requested()) h.screen_dirty = true;
    phone_show(h, now);
    if (menus) usleep(8000);
  }
  unload_game(h);
  retro_deinit();
  return 0;
}

}  // namespace

void open_pause_menu(Host& h) { open_pause(h); }
void open_games_menu(Host& h) { open_games(h); }

void draw_loading(Host& h, uint64_t now) {
  const int w = h.video.window_width(), wh = h.video.window_height();
  const int scale = frontend::Overlay::scale_for(wh), line = frontend::Overlay::kGlyph * scale;
  char text[kLabelSize + 16];
  snprintf(text, sizeof(text), "Loading %s", h.title);
  const int tw = frontend::Overlay::text_width(text, scale);
  const int y = wh / 2 - 2 * line;
  h.overlay.begin(w, wh);
  h.overlay.box(0, 0, w, wh, 0x000000ffu);
  h.overlay.text((w - tw) / 2, y, scale, text, 0xffffffffu);
  if (h.load_fraction >= 0.0f) {
    const int bw = w / 2, bx = (w - bw) / 2, by = y + 2 * line;
    const int done = static_cast<int>(static_cast<float>(bw) * h.load_fraction);
    h.overlay.box(bx, by, bw, line, kBarBack);
    if (done > 0) h.overlay.box(bx, by, done, line, kBarDone);
  }
  h.overlay.end();
  h.video.swap();
  h.load_drawn_ms = now;
  ++h.load_draws;
  h.screen_dirty = true; /* whatever comes next draws over it */
}

void show_load_progress(float fraction) {
  Host* h = host();
  if (!h || !h->loading || !pthread_equal(h->loading_thread, pthread_self())) return;
  h->load_fraction = fraction < 0.0f ? 0.0f : fraction > 1.0f ? 1.0f : fraction;
  const uint64_t now = app::monotonic_ms();
  if (now - h->load_drawn_ms >= 100) draw_loading(*h, now);
}

const char* setting(const char* key, const char* fallback) {
  const Host* h = host();
  return h ? h->lifecycle.settings().get(key, fallback) : fallback;
}

Host::Host(const HostConfig& c)
    : config(c),
      mapper(*c.profiles),
      format(frontend::kRgb565),
      loaded(false),
      content(NULL),
      sram_hash(0),
      sram_checked_ms(0),
      slot(1),
      start_game(NULL),
      menu_kind(kMenuClosed),
      menu_disc(false),
      sound(true),
      show_fps(false),
      frameskip(0),
      skipped(0),
      video_on(true),
      swap_now(false),
      frame_ms(1000.0 / 60.0),
      next_frame_ms(0),
      frames_this_second(0),
      fps(0),
      fps_since_ms(0),
      core_us_this_second(0),
      core_us_average(0),
      game_core_us(0),
      game_frames(0),
      game_slowest_us(0),
      loading(false),
      load_fraction(-1.0f),
      load_drawn_ms(0),
      load_draws(0),
      loading_thread(pthread_self()),
      notice_until_ms(0),
      sample_count(0),
      screen_dirty(true),
      drawn_ms(0),
      quit(false),
      phone_window(0),
      phone_shown_ms(0),
      phone_dirty(true) {
  memset(&info, 0, sizeof(info));
  memset(&av, 0, sizeof(av));
  memset(&disk, 0, sizeof(disk));
  memset(system_dir, 0, sizeof(system_dir));
  memset(save_dir, 0, sizeof(save_dir));
  extensions[0] = game[0] = title[0] = notice[0] = '\0';
  list_count = 0;
  extension_list[0] = NULL;
  frame_options.aspect = frontend::kAspectDisplay;
  frame_options.filter = frontend::kFilterSharp;
  frame_options.display_aspect = c.display_aspect;
  frame_options.rotation = 0;
}

int run(int argc, char** argv, const HostConfig& config) {
  app::log_init(config.tag ? config.tag : "retro");
  if (!config.profiles) return 2;
  Host* h = new (std::nothrow) Host(config);
  if (!h) return 1;
  for (int i = 1; i + 1 < argc; ++i) {
    if (strcmp(argv[i], "--game") == 0) h->start_game = argv[++i];
  }
  int rc = h->lifecycle.init(argc, argv);
  if (rc == 0) {
    app::log_install_crash_handlers();
    set_host(h);
    h->options.set_maps(config.variables, config.variable_count);
    rc = h->lifecycle.is_check_mode() ? check_mode(*h) : play(*h);
    set_host(NULL);
    h->pcm.close();
    h->overlay.shutdown();
    h->frame.shutdown();
    h->video.shutdown();
    h->lifecycle.close_fds();
  }
  delete h;
  return rc;
}

}  // namespace retro
}  // namespace nbt

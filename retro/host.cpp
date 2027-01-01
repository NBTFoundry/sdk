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
#include "nbt/ui/kit_text.hpp"

namespace nbt {
namespace retro {

namespace {

enum PauseItem { kResume, kSave, kLoad, kSlot, kDisc, kReset, kGames, kQuit };
const unsigned kSlots = 4;

uint64_t monotonic_us() {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return static_cast<uint64_t>(ts.tv_sec) * 1000000u + static_cast<uint64_t>(ts.tv_nsec) / 1000u;
}

/* The inputs as they came, for the game's controls: the window makes moves
 * of them too, for the menus (and drops them while a game runs). */
class Inputs : public ui::InputObserver {
 public:
  explicit Inputs(Host& h) : now(0), h_(h) {}
  void on_controller(const nbt_controller_wire_state& state, const controller::Event& event) {
    if (h_.menu_kind == kMenuClosed) h_.mapper.controller(state, event, now);
  }
  void on_gamepad(const nbt_gamepad_wire_state& state) {
    /* The pads in use, menu or not, each laid out by its own family. */
    (state.pad ? h_.mapper2 : h_.mapper).gamepad(state, now);
  }
  void on_host_event(const app::HostEvent& event) {
    if (event.type == app::HostEvent::kClose) h_.quit = true;
    h_.screen_dirty = true; /* a key, or the window changed */
    if (event.type != app::HostEvent::kKeyDown && event.type != app::HostEvent::kKeyUp) return;
    if (h_.menu_kind == kMenuClosed) {
      h_.mapper.host_key(event.key, event.type == app::HostEvent::kKeyDown);
    }
  }
  uint64_t now;

 private:
  Inputs(const Inputs&);
  Inputs& operator=(const Inputs&);
  Host& h_;
};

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
  char label[48] = "", a[12], b[12];
  if (!ok || !h.disk.get_image_label || !h.disk.get_image_label(next, label, sizeof(label))) {
    label[0] = '\0';
  }
  label[sizeof(label) - 1] = '\0';
  snprintf(a, sizeof(a), "%u", next + 1);
  snprintf(b, sizeof(b), "%u", count);
  if (ok) {
    notice(h, now, R_DISC_INSERTED, a, b, label);
  } else {
    notice(h, now, R_CANNOT_DISC, a, b);
  }
}

/* A menu over the game, or instead of one: the game's controls let go, the
 * moves of the input it had dropped. */
void open_menu(Host& h, MenuKind kind) {
  h.mapper.release_all();
  h.mapper2.release_all();
  h.window.nav().drop();
  h.audio.clear();
  h.screen_dirty = h.phone_dirty = true;
  h.menu_kind = kind;
  h.focus = 0;
}

void open_pause(Host& h) {
  open_menu(h, kMenuPause);
}

/* The entries of the game list, in the order shown: every file by name, or
 * those the application describes, by label (without regard to case). */
void list_games(Host& h) {
  char (*labels)[kLabelSize] = h.list_labels;
  h.list_count = 0;
  for (size_t i = 0; i < h.files.count() && h.list_count < app::FileList::kMaxFiles; ++i) {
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
}

/* The game list, the last game played focused. */
void open_games(Host& h) {
  char last[97] = "";
  open_menu(h, kMenuGames);
  const app::Lifecycle::Beat beat(h.lifecycle); /* a look at each game: seconds on a slow disk */
  h.files.load(h.lifecycle.files_dir(),
               h.config.extensions ? h.config.extensions : h.extension_list, h.config.folder_mains);
  list_games(h);
  if (!h.list_count) return;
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
      if (h.list_order[i] == found) h.focus = i;
    }
  }
}

void pause_choice(Host& h, uint64_t now) {
  char slot[12];
  snprintf(slot, sizeof(slot), "%u", h.slot);
  switch (pause_item(h, h.focus)) {
    case kResume:
      break;
    case kSave:
      notice(h, now, save_state(h) ? R_STATE_SAVED : R_CANNOT_SAVE, slot);
      break;
    case kLoad:
      notice(h, now, load_state(h) ? R_STATE_LOADED : R_SLOT_EMPTY, slot);
      break;
    case kSlot:
      h.slot = h.slot % kSlots + 1; /* the rows follow (fill_page) */
      h.phone_dirty = true;
      return;
    case kDisc:
      change_disc(h, now);
      return;
    case kReset:
      retro_reset();
      break;
    case kGames:
      unload_game(h);
      open_games(h);
      return;
    default:
      h.quit = true;
      return;
  }
  close_menu(h);
}

/* The menus' moves: the focus, a choice, BACK (to the game; without one the
 * list stays), the long BACK hold that leaves. */
void menu_keys(Host& h, uint64_t now) {
  for (ui::NavEvent e; h.menu_kind != kMenuClosed && !h.quit && h.window.next(now, &e);) {
    fill_page(h, now);
    const ui::Action a = h.window.handle(h.page, e);
    h.focus = h.page.focus;
    h.screen_dirty = true;
    if (a.kind == ui::Action::kQuit) {
      h.quit = true;
    } else if (a.kind == ui::Action::kBack && h.menu_kind == kMenuPause) {
      close_menu(h);
    } else if (a.kind == ui::Action::kChoose) {
      h.focus = a.index;
      if (h.menu_kind == kMenuPause) {
        pause_choice(h, now);
      } else if (a.index >= h.list_count) {
        h.quit = true;
      } else if (load_game(h, h.list_order[a.index])) {
        close_menu(h);
      }
      return; /* the next moves are for the page this made */
    }
  }
}

void input(Host& h, Inputs& inputs, uint64_t now) {
  inputs.now = now;
  h.window.poll(now);
  frontend::Command command = h.mapper.poll(now);
  const frontend::Command second = h.mapper2.poll(now); /* its menu button(s) too */
  if (second > command) command = second;
  if (h.mapper.take_pad_change()) {
    const int family = h.mapper.pad_family();
    if (family >= 0) {
      notice(h, now, ui::kit::K_PAD_CONNECTED, frontend::input_name(family));
    } else {
      notice(h, now, ui::kit::K_PAD_UNPLUGGED);
    }
  }
  if (h.mapper2.take_pad_change()) {
    const int family = h.mapper2.pad_family();
    if (family >= 0) {
      notice(h, now, ui::kit::K_PAD2_CONNECTED, frontend::input_name(family));
    } else {
      notice(h, now, ui::kit::K_PAD2_UNPLUGGED);
    }
  }
  if (command == frontend::kCommandQuit) h.quit = true;
  if (command == frontend::kCommandMenu && h.menu_kind == kMenuClosed && h.loaded) open_pause(h);
  if (h.menu_kind != kMenuClosed) {
    menu_keys(h, now);
  } else {
    for (ui::NavEvent e; h.window.next(now, &e);) {
    } /* the game has the input */
  }
}

/* Whether the menus are drawn again: something they show changed, a notice
 * ran out, a part on its way moves on, or half a second passed. */
bool menus_due(Host& h, uint64_t now) {
  if (h.notice[0] && now >= h.notice_until_ms) {
    h.notice[0] = '\0';
    h.screen_dirty = true;
  }
  return h.screen_dirty || (h.motion_due_ms && now >= h.motion_due_ms) || now - h.drawn_ms >= 500;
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

/* A health check: the game list drawn off screen as an empty folder shows
 * it (its digest in the log: the desktop's and the QNX 6.5 VM's must be
 * equal), then ready. */
int check_mode(Host& h) {
  app::log_stage("check");
  const ui::WindowConfig window = {h.config.title, 0, 0, true, NULL, 0};
  if (!h.window.open(h.lifecycle, window)) return 1;
  h.menu_kind = kMenuGames;
  fill_page(h, app::monotonic_ms());
  h.window.show(h.page, app::monotonic_ms());
  h.window.close();
  if (!h.lifecycle.send_ready()) return 1;
  while (!h.lifecycle.stopping()) {
    usleep(200000);
    h.lifecycle.tick(app::monotonic_ms(), NULL, NULL);
  }
  return 0;
}

int play(Host& h) {
  /* The menus on the UI kit, over the game's frame drawn in its GL context. */
  const ui::WindowConfig window = {h.config.title ? h.config.title : "NBT", 0, 0, true, NULL, 0};
  app::log_stage("video");
#if NBT_VIDEO_CPU_FRAMES
  /* The original NBT: the frame kept for the CPU, shown under the menus by
   * the window (present_over). */
  const bool opened = h.window.open(h.lifecycle, window);
  if (!opened || !(h.window.video().cpu_only() ? h.frame.init_cpu() : h.frame.init())) {
#else
  if (!h.window.open(h.lifecycle, window) || !h.frame.init()) {
#endif
    app::log_info("video unavailable");
    return 1;
  }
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
      close_menu(h);
    } else if (found < 0) {
      app::log_info("--game: not in the files folder");
    }
  }
  Inputs inputs(h);
  h.window.observe(&inputs);
  while (!h.lifecycle.stopping() && !h.quit) {
    const uint64_t now = app::monotonic_ms();
    input(h, inputs, now);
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
        h.window.video().set_swap_interval(late ? 0 : 1);
        h.swap_now = late;
      }
      present(h, now);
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
    if (menus) h.window.wait(50); /* woken by input */
  }
  h.window.observe(NULL);
  unload_game(h);
  retro_deinit();
  return 0;
}

}  // namespace

void open_pause_menu(Host& h) { open_pause(h); }
void open_games_menu(Host& h) { open_games(h); }

void close_menu(Host& h) {
  h.menu_kind = kMenuClosed;
  h.screen_dirty = h.phone_dirty = true;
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
      mapper2(*c.profiles),
      format(frontend::kRgb565),
      loaded(false),
      content(NULL),
      sram_hash(0),
      sram_checked_ms(0),
      slot(1),
      sample_count(0),
      start_game(NULL),
      menu_kind(kMenuClosed),
      menu_disc(false),
      game_items(*this),
      focus(0),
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
      screen_dirty(true),
      drawn_ms(0),
      motion_due_ms(0),
      quit(false),
      phone_window(0),
      phone_shown_ms(0),
      phone_dirty(true) {
  memset(&info, 0, sizeof(info));
  memset(&av, 0, sizeof(av));
  memset(&disk, 0, sizeof(disk));
  memset(system_dir, 0, sizeof(system_dir));
  memset(save_dir, 0, sizeof(save_dir));
  extensions[0] = game[0] = title[0] = notice[0] = fps_text[0] = '\0';
  memset(lines, 0, sizeof(lines));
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
    h->frame.shutdown(); /* in the window's GL context */
    h->window.close();
    h->lifecycle.close_fds();
  }
  delete h;
  return rc;
}

}  // namespace retro
}  // namespace nbt

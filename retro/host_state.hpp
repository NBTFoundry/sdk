// SPDX-License-Identifier: MPL-2.0
/* The libretro host's state, shared by its parts: host.cpp (the loop and its
 * menus), session.cpp (a game: loading, saves, states), environment.cpp
 * (the core's callbacks) and phone_page.cpp (the page in the phone app). One per process:
 * libretro's callbacks take no context, so they reach it through host(). */
#ifndef NBT_RETRO_HOST_STATE_HPP
#define NBT_RETRO_HOST_STATE_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/companion.hpp"
#include "nbt/app/files.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"
#include "nbt/frontend/audio_queue.hpp"
#include "nbt/frontend/frame_video.hpp"
#include "nbt/frontend/menu.hpp"
#include "nbt/frontend/overlay.hpp"
#include "nbt/frontend/pad_profiles.hpp"
#include "nbt/frontend/save_file.hpp"
#include "nbt/gamepad/input.hpp"
#include "nbt/retro/core_options.hpp"
#include "nbt/retro/host.hpp"
#include "libretro.h" /* third_party/libretro-common */

namespace nbt {
namespace retro {

enum MenuKind { kMenuClosed, kMenuPause, kMenuGames };
enum { kLabelSize = frontend::Menu::kTextMax + 1 };
/* The folders given to the core: as large as a path may be. */
enum { kFolderSize = 4096 };

struct Host {
  explicit Host(const HostConfig& c);

  const HostConfig& config;
  app::Lifecycle lifecycle;
  app::VideoEgl video;
  app::AudioPcm pcm;
  frontend::FrameVideo frame;
  frontend::Overlay overlay;
  frontend::AudioQueue audio;
  frontend::PadMapper mapper;
  frontend::MenuInput menu_input;
  frontend::Menu menu;
  controller::Input controller;
  gamepad::Input gamepad;
  CoreOptions options;
  app::FileList files;

  /* The core. */
  struct retro_system_info info;
  struct retro_system_av_info av;
  frontend::PixelFormat format;
  char extensions[128]; /* the core's valid_extensions, '|' separated */
  const char* extension_list[17];
  char extension_store[16][9];
  /* Its disc control (SET_DISK_CONTROL_(EXT_)INTERFACE); members it does
   * not give are NULL. */
  struct retro_disk_control_ext_callback disk;
  /* Its system and save folders (GET_*_DIRECTORY), zero-filled after the path. */
  char system_dir[kFolderSize];
  char save_dir[kFolderSize];

  /* The game list: the files' indexes in the order shown (by label with
   * HostConfig::describe, which may leave some out). */
  uint16_t list_order[app::FileList::kMaxFiles];
  char list_labels[app::FileList::kMaxFiles][kLabelSize];
  size_t list_count;

  /* The game. */
  bool loaded;
  char game[97];          /* its file name */
  char title[kLabelSize]; /* its name for people: the label, else the file name */
  void* content;
  uint64_t sram_hash;
  uint64_t sram_checked_ms;
  frontend::SaveWriter saves; /* battery saves and states, written off the main loop */
  unsigned slot;

  /* A core that gives its sound a frame at a time (audio_sample): kept
   * here and queued in runs, not one lock per frame. */
  int16_t samples[2 * 256];
  size_t sample_count;

  /* The front end. */
  const char* start_game; /* --game: a file to start instead of the list */
  MenuKind menu_kind;
  bool menu_disc; /* the pause menu has the disc row */
  frontend::FrameOptions frame_options;
  bool sound, show_fps;
  int frameskip;    /* 0 off, -1 auto, n: draw one frame in n + 1 */
  unsigned skipped; /* frames not drawn in a row */
  bool video_on;    /* the frame running is drawn (GET_AUDIO_VIDEO_ENABLE) */
  bool swap_now;    /* swaps do not wait for the display: the next frame is due */
  double frame_ms, next_frame_ms;
  unsigned frames_this_second, fps;
  uint64_t fps_since_ms;
  /* What retro_run costs: this second's sum (its average shown with the
   * FPS), and the game's, logged when it closes. */
  uint64_t core_us_this_second;
  unsigned core_us_average;
  uint64_t game_core_us, game_frames;
  unsigned game_slowest_us;
  /* A game loading (load_game): the loading screen, and the core's progress
   * (show_load_progress; below 0 until it tells any). */
  bool loading;
  float load_fraction;
  uint64_t load_drawn_ms;
  unsigned load_draws;
  pthread_t loading_thread; /* the GL context's: the only one that draws */
  char notice[96];
  uint64_t notice_until_ms;
  /* The menus are drawn when what they show changed (and now and then):
   * a list nobody touches costs the GPU nothing. */
  bool screen_dirty;
  uint64_t drawn_ms;
  bool quit;

  /* The page in the phone app: the game list's window shown there. */
  app::Companion phone;
  size_t phone_window;
  uint64_t phone_shown_ms;
  bool phone_dirty;
};

Host* host();
void set_host(Host* h);

/* host.cpp: the car's menus, opened from elsewhere (the phone). */
void open_pause_menu(Host& h);
void open_games_menu(Host& h);
/* host.cpp: the loading screen, "Loading <title>" (and the bar when the
 * core told its progress). */
void draw_loading(Host& h, uint64_t now_ms);
/* phone_page.cpp: the page, its taps (from the main loop). */
void phone_init(Host& h);
void phone_poll(Host& h, uint64_t now_ms);
void phone_show(Host& h, uint64_t now_ms);
/* environment.cpp: the core's callbacks. */
void install_callbacks();
/* session.cpp: the game. */
bool load_game(Host& h, size_t index);
void unload_game(Host& h);
void save_sram(Host& h, bool force);
bool save_state(Host& h);
bool load_state(Host& h);
void notice(Host& h, uint64_t now_ms, const char* fmt, ...);
/* environment.cpp: queues what audio_sample kept. */
void flush_samples(Host& h);
/* The data folder's sub-folder `name`, created when absent: "<data>/<name>". */
bool data_path(const Host& h, const char* name, const char* file, char* out, size_t size);
/* The frame's display aspect: the application's, else the core's geometry's. */
void update_aspect(Host& h);

}  // namespace retro
}  // namespace nbt

#endif /* NBT_RETRO_HOST_STATE_HPP */

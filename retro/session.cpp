// SPDX-License-Identifier: MPL-2.0
/* A game: loaded from the files folder, its battery save kept in
 * <data>/saves/<game>.srm (written when it changes, at most every 10 s, and
 * on leaving), its states in <data>/states/<game>.state<slot>. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "host_state.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"
#include "nbt/frontend/save_file.hpp"

namespace nbt {
namespace retro {

namespace {

const uint64_t kSramCheckMs = 10000;
const size_t kMinContent = 0x20000; /* past a 64 KiB HiROM header and then some */

uint64_t fnv1a(const void* data, size_t size) {
  const unsigned char* p = static_cast<const unsigned char*>(data);
  uint64_t hash = UINT64_C(14695981039346656037);
  for (size_t i = 0; i < size; ++i) hash = (hash ^ p[i]) * UINT64_C(1099511628211);
  return hash;
}

}  // namespace

namespace {

void show_notice(Host& h, uint64_t now_ms, const ui::Catalog& catalog, unsigned id, const char* a,
                 const char* b, const char* suffix) {
  char logged[sizeof(h.notice)];
  ui::textf(logged, sizeof(logged), ui::text_in(catalog, id, ui::kEnglish), a, b);
  ui::textf(h.notice, sizeof(h.notice), ui::text(catalog, id), a, b);
  if (suffix && suffix[0]) {
    const size_t n = strlen(logged), m = strlen(h.notice);
    snprintf(logged + n, sizeof(logged) - n, ": %s", suffix);
    snprintf(h.notice + m, sizeof(h.notice) - m, ": %s", suffix);
    ui::utf8_trim_end(h.notice);
  }
  h.notice_until_ms = now_ms + 3000;
  h.screen_dirty = h.phone_dirty = true;
  app::log_info("%s", logged);
}

}  // namespace

void notice(Host& h, uint64_t now_ms, TextId id, const char* a, const char* b, const char* suffix) {
  show_notice(h, now_ms, kTexts, id, a, b, suffix);
}

void notice(Host& h, uint64_t now_ms, ui::kit::TextId id, const char* a) {
  show_notice(h, now_ms, ui::kit::kTexts, id, a, NULL, NULL);
}

void notice_text(Host& h, uint64_t now_ms, const char* text) {
  ui::utf8_copy(h.notice, sizeof(h.notice), text);
  h.notice_until_ms = now_ms + 3000;
  h.screen_dirty = h.phone_dirty = true;
  app::log_info("%s", h.notice);
}

static void keep_alive(void* host) {
  static_cast<Host*>(host)->lifecycle.tick(app::monotonic_ms(), NULL, NULL);
}

namespace {

/* A game load, its loading screen up from the start: the core's progress
 * (show_load_progress) draws on it while it lasts. */
class Loading {
 public:
  Loading(Host& h, uint64_t now_ms) : h_(h) {
    h_.loading = true;
    h_.loading_thread = pthread_self();
    h_.load_fraction = -1.0f;
    h_.load_draws = 0;
    draw_loading(h_, now_ms);
  }
  ~Loading() { h_.loading = false; }

 private:
  Loading(const Loading&);
  Loading& operator=(const Loading&);
  Host& h_;
};

}  // namespace

static bool finish_saves(Host& h);

bool data_path(const Host& h, const char* name, const char* file, char* out, size_t size) {
  const char* data = h.lifecycle.data_dir();
  if (!data[0]) data = ".";
  char folder[512];
  if (snprintf(folder, sizeof(folder), "%s/%s", data, name) >= static_cast<int>(sizeof(folder))) {
    return false;
  }
  if (mkdir(folder, 0700) && errno != EEXIST) return false;
  const int n = snprintf(out, size, "%s/%s", folder, file);
  return n > 0 && static_cast<size_t>(n) < size;
}

void save_sram(Host& h, bool force) {
  const size_t size = h.loaded ? retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) : 0;
  void* data = size ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
  if (!data) return;
  const uint64_t now = app::monotonic_ms();
  if (!force && now - h.sram_checked_ms < kSramCheckMs) return;
  h.sram_checked_ms = now;
  const uint64_t hash = fnv1a(data, size);
  if (hash == h.sram_hash) return;
  // While the game writes its memory card the bytes change for seconds: the
  // file follows 10 s later at the earliest, on the writer's thread, and the
  // game goes on (car, PCSX 0.1.1: it froze as it saved).
  char file[128], path[768];
  snprintf(file, sizeof(file), "%s.srm", h.game);
  const bool named = data_path(h, "saves", file, path, sizeof(path));
  if (named && (h.saves.submit(path, data, size) || frontend::save_file_write(path, data, size))) {
    h.sram_hash = hash;
    app::log_debug("battery save taken (%zu bytes)", size);
  } else {
    app::log_info("battery save not written");
  }
  if (force && !finish_saves(h)) {
    h.sram_hash = 0;  // tried again at the next change or stop
    app::log_info("battery save not written");
  }
}

/* Waits for the writer, the heartbeat kept up. */
static bool finish_saves(Host& h) {
  return h.saves.finish(&keep_alive, &h);
}

bool load_game(Host& h, size_t index) {
  if (index >= h.files.count()) return false;
  /* Reading a big romset and the core's load run for seconds on the main
   * thread, past the manager's 3 s heartbeat deadline: beat from a thread. */
  const app::Lifecycle::Beat beat(h.lifecycle);
  unload_game(h);
  const app::FileEntry& entry = h.files.at(index);
  char path[768];
  if (!h.files.path(index, path, sizeof(path))) return false;
  if (h.config.describe && h.config.describe(entry.name, h.title, sizeof(h.title))) {
    h.title[sizeof(h.title) - 1] = '\0';
  } else {
    h.title[0] = '\0';
  }
  if (!h.title[0]) snprintf(h.title, sizeof(h.title), "%s", entry.name);
  /* The screen says what happens until the game's first frame (seconds for
   * a big romset), with the core's progress when it tells it. */
  const uint64_t started = app::monotonic_ms();
  const Loading loading(h, started);
  struct retro_game_info game;
  memset(&game, 0, sizeof(game));
  game.path = path;
  if (!h.info.need_fullpath) {
    size_t size = 0;
    h.content = h.files.read(index, h.config.max_file_bytes, &size);
    /* Cores probe headers at fixed offsets whatever the size (Snes9x reads
     * 0xffc0 of every game): a small file gets zeroes after it. */
    if (h.content && size < kMinContent) {
      void* padded = realloc(h.content, kMinContent);
      if (padded) {
        memset(static_cast<char*>(padded) + size, 0, kMinContent - size);
      } else {
        free(h.content);
      }
      h.content = padded;
    }
    if (!h.content) {
      h.title[0] = '\0';
      notice(h, app::monotonic_ms(), R_CANNOT_READ, entry.name);
      return false;
    }
    game.data = h.content;
    game.size = size;
  }
  app::log_stage("load game");
  if (!retro_load_game(&game)) {
    free(h.content);
    h.content = NULL;
    h.title[0] = '\0';
    notice(h, app::monotonic_ms(), R_CANNOT_START, entry.name);
    return false;
  }
  h.loaded = true;
  snprintf(h.game, sizeof(h.game), "%s", entry.name);
  app::log_info("loaded in %llu ms (loading screen drawn %u times)",
                static_cast<unsigned long long>(app::monotonic_ms() - started), h.load_draws);
  h.game_core_us = h.game_frames = 0;
  h.game_slowest_us = 0;
  retro_get_system_av_info(&h.av);
  update_aspect(h);
  h.frame_ms = h.av.timing.fps > 1.0 ? 1000.0 / h.av.timing.fps : 1000.0 / 60.0;
  h.next_frame_ms = static_cast<double>(app::monotonic_ms());
  h.audio.configure(h.av.timing.sample_rate, h.pcm.sample_rate());
  /* Its battery save, when there is one of the right size. */
  const size_t sram = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
  void* data = sram ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
  char file[128], save[768];
  snprintf(file, sizeof(file), "%s.srm", h.game);
  if (data && data_path(h, "saves", file, save, sizeof(save)) &&
      frontend::save_file_read_into(save, data, sram)) {
    app::log_info("battery save loaded");
  }
  h.sram_hash = data ? fnv1a(data, sram) : 0;
  h.sram_checked_ms = app::monotonic_ms();
  /* The next start offers it first. */
  if (data_path(h, ".", "last-game", save, sizeof(save))) {
    frontend::save_file_write(save, h.game, strlen(h.game));
  }
  app::log_info("game: %ux%u, %.3f fps, %.0f Hz, aspect %.3f, %u quarter turns",
                h.av.geometry.base_width, h.av.geometry.base_height, h.av.timing.fps,
                h.av.timing.sample_rate, h.frame_options.display_aspect, h.frame_options.rotation);
  app::log_stage("run");
  return true;
}

void unload_game(Host& h) {
  if (!h.loaded) return;
  const app::Lifecycle::Beat beat(h.lifecycle);
  if (h.game_frames) {
    /* What the game cost: near a frame's time (16.7 ms at 60 fps) on
     * average, it ran late; the slowest is often the first frame. */
    const uint64_t average = h.game_core_us / h.game_frames;
    app::log_info("core: %llu frames, %llu.%llu ms each on average, %u.%u ms the slowest",
                  static_cast<unsigned long long>(h.game_frames),
                  static_cast<unsigned long long>(average / 1000u),
                  static_cast<unsigned long long>(average % 1000u / 100u),
                  h.game_slowest_us / 1000u, h.game_slowest_us % 1000u / 100u);
  }
  save_sram(h, true);
  retro_unload_game();
  free(h.content);
  h.content = NULL;
  h.loaded = false;
  h.game[0] = h.title[0] = '\0';
  /* The next game sets its own (SET_ROTATION, geometry). */
  h.frame_options.rotation = 0;
  memset(&h.av, 0, sizeof(h.av));
  update_aspect(h);
  h.audio.clear();
}

void update_aspect(Host& h) {
  const float core = h.av.geometry.aspect_ratio;
  h.frame_options.display_aspect = h.config.display_aspect > 0.0f ? h.config.display_aspect
                                   : core > 0.0f                  ? core
                                                                  : 0.0f;
}

bool save_state(Host& h) {
  const size_t size = h.loaded ? retro_serialize_size() : 0;
  void* data = size ? malloc(size) : NULL;
  char file[128], path[768];
  snprintf(file, sizeof(file), "%s.state%u", h.game, h.slot);
  // Megabytes on some cores: written on the writer's thread, awaited with the
  // heartbeat kept up, so the answer is the real one.
  bool ok = data && retro_serialize(data, size) && data_path(h, "states", file, path, sizeof(path));
  if (ok && h.saves.submit(path, data, size)) {
    ok = finish_saves(h);
  } else if (ok) {
    ok = frontend::save_file_write(path, data, size);
  }
  free(data);
  return ok;
}

bool load_state(Host& h) {
  const size_t size = h.loaded ? retro_serialize_size() : 0;
  char file[128], path[768];
  snprintf(file, sizeof(file), "%s.state%u", h.game, h.slot);
  size_t read = 0;
  const app::Lifecycle::Beat beat(h.lifecycle); /* a slow disk */
  (void)finish_saves(h);
  void* data = size && data_path(h, "states", file, path, sizeof(path))
                   ? frontend::save_file_read(path, size * 2, &read)
                   : NULL;
  const bool ok = data && retro_unserialize(data, read);
  free(data);
  return ok;
}

}  // namespace retro
}  // namespace nbt

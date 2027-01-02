// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_LIFECYCLE_HPP
#define NBT_APP_LIFECYCLE_HPP

#include <stdint.h>

#include "nbt/app/settings.hpp"

namespace nbt {
namespace app {

/* An application's side of the NBT Manager bridge: launch arguments and
 * environment, readiness, heartbeats, status, live settings and signals.
 * One instance per process (the signal flags are process-wide). */
class Lifecycle {
 public:
  Lifecycle();
  ~Lifecycle();

  /* Reads --ready-fd/--lease-fd (both or neither) and takes a shared lock on
   * the lease descriptor; reads NBT_LAUNCH, NBT_SURFACE, NBT_BRIDGE_CAPS and
   * the descriptors of the granted capabilities; loads settings; installs the
   * SIGTERM/SIGINT (stop), SIGUSR1 (show) and SIGPIPE (ignored) handlers.
   * Returns 0 when ready to run, 1 when the lease or surface is unusable, and
   * 2 on a usage error. */
  int init(int argc, char** argv);

  /* Whether argv[i] is a bridge argument (it takes a value), for removing
   * them before handing argv to other code. */
  static bool is_bridge_arg(const char* arg);

  /* Closes the ready, lease, status, controller, gamepad and hold descriptors. */
  void close_fds();

  /* NBT_LAUNCH=check: a health check (no display, no input). */
  bool is_check_mode() const { return check_mode_; }
  /* A user launch (NBT_LAUNCH=user, or no bridge descriptors at all). */
  bool is_user_mode() const { return user_mode_; }
  /* User mode with capability `show`: SIGUSR1 asks to come to the front. */
  bool can_show() const { return can_show_; }
  bool has_cap(const char* cap) const;
  /* Capability `service` (bridge 1.9): this process is the application's
   * background service, without screen or input; the screen process has
   * `show` too (NBT Manager's docs/service-bridge.md). */
  bool is_service() const { return has_cap("service") && !has_cap("show"); }
  const char* bridge_caps() const { return caps_; }
  /* NBT_DATA_DIR, the application's private folder, or "". */
  const char* data_dir() const;
  /* NBT_FILES_DIR, the files the user brought (capability `files`, read
   * only: nbt/app/files.hpp), or "". */
  const char* files_dir() const;
  /* NBT_ASSETS_DIR, the files the package carries besides the executable
   * (NBT Manager 0.20.1 and later; read only), or "" without them. */
  const char* assets_dir() const;
  /* Manager's effective screen language at launch (0.21.0+): en, fr, de,
   * it, es, zh, ja, cs, pl, pt, ru, ko or zh-TW. English when absent or unknown. */
  const char* language() const;
  /* The look NBT Manager shows (NBT_THEME, 0.5.0+): bmw, mini, supra or sport; bmw
   * when absent or unknown (nbt/ui/theme.hpp). */
  const char* theme() const;
  /* Whether screens move by themselves: false with NBT_MOTION=off, NBT
   * Manager's Animations setting (nbt/ui/motion.hpp). */
  bool motion() const;

  int surface_id() const { return surface_id_; }
  int status_fd() const { return status_fd_; }
  int controller_fd() const { return controller_fd_; }
  int touch_fd() const { return touch_fd_; }
  int gamepad_fd() const { return gamepad_fd_; }
  /* NBT_MIC_FD (capability `mic`, bridge 1.16): ask for the car's microphone
   * and read it there with nbt::mic::Input (nbt/mic/input.hpp); -1 without. */
  int mic_fd() const { return mic_fd_; }

  /* NBT_SETTING_* overlaid with NBT_SETTINGS_FILE's values (live-settings). */
  const Settings& settings() const { return settings_; }
  /* Increases each time tick() finds the settings changed. */
  uint32_t settings_generation() const { return settings_generation_; }

  /* Writes the readiness byte; true without a ready descriptor. */
  bool send_ready();
  /* Writes "<now_ms> <text>\n" to the status descriptor (text made printable
   * and cut to 24 characters). */
  void send_status(uint64_t now_ms, const char* text);
  /* At most once a second: heartbeat (stops on a failed write), settings
   * reload, status. `settings_changed` is set when the settings changed. */
  void tick(uint64_t now_ms, const char* status_text, bool* settings_changed);

  /* Keeps the heartbeat up while one call blocks the main loop for seconds
   * (a core loading a large game, a library start-up): tick() cannot run
   * there, and the manager stops an application silent for 3 s. Beats every
   * 250 ms from construction to destruction, for at most 30 s, and only once
   * ready was sent (before that the start-up deadline applies). Cheap, and on
   * any thread. Put it around the blocking call only. In a module or guest the runner beats (host ABI
   * app_busy); an older runner does not, and nothing changes. */
  class Beat {
   public:
    explicit Beat(const Lifecycle& lifecycle);
    ~Beat();

   private:
    Beat(const Beat&);
    Beat& operator=(const Beat&);

    void* impl_;
  };

  bool stopping() const;
  bool consume_show_requested();
  /* Whether a show request waits for consume_show_requested(): for a loop
   * that sleeps and must wake for it (nbt::ui::Window::wait). */
  bool show_requested() const;
  /* Marks the application stopping; when already ready, refreshes the
   * heartbeat once so shutdown gets the full deadline. */
  void request_stop();

  /* Capability `hold` (bridge 1.6), for an application that places its own
   * surface: NBT Manager holds iDrive on an inert state while it asks, so the
   * knob does not drive iDrive's menus underneath. kHold while on screen,
   * kPeek while iDrive's own favourites bar is shown over it (kept, nothing
   * enforced), kRelease when it leaves the screen. Each call is a new
   * request; false without the grant or on a failed write. */
  enum HoldWord { kHold = 1, kPeek = 2, kRelease = 3 };
  bool request_hold(HoldWord word);
  /* The manager's answer: 0 none yet, 1 held, 2 aside (iDrive took the
   * screen: leave it; a new kHold comes back). `sequence` (may be NULL)
   * changes with each answer. */
  int hold_state(uint64_t* sequence) const;
  /* NBT_PANEL (capabilities `hold` and `panel`, bridge 1.17): the panel
   * surfaces to name the windows after (the id string is the number): the
   * picture, an overlay and a bar. Both extra ids are zero for picture-only output. NBT
   * Manager composes them as request_hold() says. False without (an older
   * manager, or another application has them): the application places its
   * windows itself. Any pointer may be NULL. */
  bool panel_surfaces(int* picture, int* overlay, int* bar) const;
  /* NBT_NET: the network rules the manager let in (capability `net`), or "". */
  const char* net_rules() const { return net_; }

 private:
  Lifecycle(const Lifecycle&);
  Lifecycle& operator=(const Lifecycle&);

  void reload_settings(bool* changed);

  int ready_fd_;
  int lease_fd_;
  int status_fd_;
  int controller_fd_;
  int gamepad_fd_;
  int touch_fd_;
  int mic_fd_;
  int hold_fd_;
  int panel_[3];
  uint64_t hold_sequence_;
  char hold_state_[256];
  char net_[128];
  int surface_id_;
  bool check_mode_;
  bool user_mode_;
  bool can_show_;
  bool ready_sent_;
  bool has_live_settings_;
  char caps_[256];
  char settings_file_[512];
  const char* last_settings_error_;
  uint64_t last_heartbeat_ms_;
  uint32_t settings_generation_;
  Settings env_settings_;
  Settings settings_;
};

}  // namespace app
}  // namespace nbt

#endif /* NBT_APP_LIFECYCLE_HPP */

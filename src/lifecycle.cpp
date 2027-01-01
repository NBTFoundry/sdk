// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/lifecycle.hpp"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "nbt/app/bridge.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/parse.hpp"
#include "nbt/bridge_hold.h"

namespace nbt {
namespace app {

namespace {

volatile sig_atomic_t g_stopping = 0;
volatile sig_atomic_t g_show_requested = 0;

void handle_signal(int signum) {
  if (signum == SIGUSR1) {
    g_show_requested = 1;
  } else {
    g_stopping = 1;
  }
}

void forget_beat_fd(int fd);

void close_fd(int* fd) {
  if (*fd >= 0) {
    close(*fd);
    *fd = -1;
  }
}

}  // namespace

int Lifecycle::init(int argc, char** argv) {
  g_stopping = 0;
  g_show_requested = 0;
  ready_fd_ = -1;
  lease_fd_ = -1;
  status_fd_ = -1;
  controller_fd_ = -1;
  gamepad_fd_ = -1;
  touch_fd_ = -1;
  mic_fd_ = -1;
  hold_fd_ = -1;
  panel_[0] = panel_[1] = panel_[2] = 0;
  hold_sequence_ = 0;
  hold_state_[0] = '\0';
  net_[0] = '\0';
  surface_id_ = 0;
  caps_[0] = '\0';
  settings_file_[0] = '\0';
  last_settings_error_ = NULL;
  env_settings_.clear();
  settings_.clear();

  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--ready-fd") == 0 && i + 1 < argc) {
      if (!parse_int(argv[++i], 3, &ready_fd_)) return 2;
    } else if (strcmp(argv[i], "--lease-fd") == 0 && i + 1 < argc) {
      if (!parse_int(argv[++i], 3, &lease_fd_)) return 2;
    }
  }
  if ((ready_fd_ >= 0) != (lease_fd_ >= 0) || (ready_fd_ >= 0 && ready_fd_ == lease_fd_)) {
    return 2;
  }

  if (lease_fd_ >= 0) {
    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_RDLCK;
    fl.l_whence = SEEK_SET;
    if (fcntl(lease_fd_, F_SETLK, &fl) < 0) return 1;
  }

  const char* launch = getenv("NBT_LAUNCH");
  check_mode_ = (launch && strcmp(launch, "check") == 0);
  user_mode_ = (!check_mode_ && (ready_fd_ < 0 || (launch && strcmp(launch, "user") == 0)));

  const char* surf = getenv("NBT_SURFACE");
  if (user_mode_ && surf && surf[0]) {
    if (!parse_int(surf, 1, &surface_id_)) return 1;
  }

  const char* caps = getenv("NBT_BRIDGE_CAPS");
  if (caps && strlen(caps) < sizeof(caps_)) snprintf(caps_, sizeof(caps_), "%s", caps);
  can_show_ = user_mode_ && has_cap("show");
  has_live_settings_ = has_cap("live-settings");

  if (user_mode_ && has_cap("status")) {
    const char* sfd = getenv("NBT_STATUS_FD");
    int fd = -1;
    if (sfd && parse_int(sfd, 3, &fd) && fd != ready_fd_ && fd != lease_fd_) status_fd_ = fd;
  }
  if (user_mode_ && has_cap("controller")) {
    const int excluded[] = {ready_fd_, lease_fd_, status_fd_};
    controller_fd_ = datagram_input_fd(getenv("NBT_CONTROLLER_FD"), excluded, 3);
  }
  if (user_mode_ && has_cap("gamepad")) {
    const int excluded[] = {ready_fd_, lease_fd_, status_fd_, controller_fd_};
    gamepad_fd_ = datagram_input_fd(getenv("NBT_GAMEPAD_FD"), excluded, 4);
  }

  if (user_mode_ && has_cap("touch")) {
    const int excluded[] = {ready_fd_, lease_fd_, status_fd_, controller_fd_, gamepad_fd_};
    touch_fd_ = datagram_input_fd(getenv("NBT_TOUCH_FD"), excluded, 5);
  }
  if (user_mode_ && has_cap("mic")) {
    const int excluded[] = {ready_fd_,      lease_fd_,   status_fd_,
                            controller_fd_, gamepad_fd_, touch_fd_};
    mic_fd_ = datagram_input_fd(getenv("NBT_MIC_FD"), excluded, 6);
  }

  if (user_mode_ && has_cap("hold")) {
    const char* hfd = getenv("NBT_HOLD_FD");
    const char* state = getenv("NBT_HOLD_STATE");
    int fd = -1;
    if (hfd && parse_int(hfd, 3, &fd) && fd != ready_fd_ && fd != lease_fd_ && fd != status_fd_ &&
        fd != controller_fd_ && fd != gamepad_fd_ && fd != touch_fd_ && fd != mic_fd_ && state &&
        state[0] == '/' && strlen(state) < sizeof(hold_state_)) {
      hold_fd_ = fd;
      snprintf(hold_state_, sizeof(hold_state_), "%s", state);
    }
  }
  const char* panel = getenv("NBT_PANEL");
  if (hold_fd_ >= 0 && has_cap("panel") && panel) {
    int ids[3] = {0, 0, 0}, used = 0;
    if (sscanf(panel, "%d,%d,%d%n", &ids[0], &ids[1], &ids[2], &used) == 3 && !panel[used] &&
        ids[0] > 0 && ((ids[1] > 0 && ids[2] > 0) || (!ids[1] && !ids[2])) &&
        ids[0] <= 65535 && ids[1] <= 65535 &&
        ids[2] <= 65535) {
      memcpy(panel_, ids, sizeof(panel_));
    }
  }
  const char* net = getenv("NBT_NET");
  if (user_mode_ && has_cap("net") && net && strlen(net) < sizeof(net_)) {
    snprintf(net_, sizeof(net_), "%s", net);
  }

  settings_load_env(&env_settings_);
  settings_ = env_settings_;
  if (has_live_settings_) {
    const char* sf = getenv("NBT_SETTINGS_FILE");
    if (sf && sf[0] && strlen(sf) < sizeof(settings_file_)) {
      snprintf(settings_file_, sizeof(settings_file_), "%s", sf);
      reload_settings(NULL);
    }
  }
  last_heartbeat_ms_ = 0;
  ready_sent_ = false;
  settings_generation_ = 0; /* the starting values are not a change */

  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = handle_signal;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGUSR1, &sa, NULL);
  sa.sa_handler = SIG_IGN;
  sigaction(SIGPIPE, &sa, NULL);
  return 0;
}

void Lifecycle::close_fds() {
  close_fd(&hold_fd_);
  close_fd(&mic_fd_);
  close_fd(&touch_fd_);
  close_fd(&gamepad_fd_);
  close_fd(&controller_fd_);
  close_fd(&status_fd_);
  forget_beat_fd(ready_fd_);
  close_fd(&ready_fd_);
  close_fd(&lease_fd_);
}

bool Lifecycle::request_hold(HoldWord word) {
  char line[NBT_HOLD_LINE_MAX + 1];
  if (hold_fd_ < 0) return false;
  const int n = nbt_hold_request_format(++hold_sequence_, static_cast<nbt_hold_word>(word), line,
                                        sizeof(line));
  if (n < 0) return false;
  ssize_t w;
  do {
    w = pwrite(hold_fd_, line, static_cast<size_t>(n), 0);
  } while (w < 0 && errno == EINTR);
  return w == n && ftruncate(hold_fd_, n) == 0;
}

bool Lifecycle::panel_surfaces(int* picture, int* overlay, int* bar) const {
  if (!panel_[0]) return false;
  if (picture) *picture = panel_[0];
  if (overlay) *overlay = panel_[1];
  if (bar) *bar = panel_[2];
  return true;
}

int Lifecycle::hold_state(uint64_t* sequence) const {
  char line[NBT_HOLD_LINE_MAX + 1];
  if (!hold_state_[0]) return 0;
  const int fd = open(hold_state_, O_RDONLY | O_NONBLOCK);
  if (fd < 0) return 0;
  ssize_t n;
  do {
    n = read(fd, line, sizeof(line));
  } while (n < 0 && errno == EINTR);
  close(fd);
  uint64_t seq = 0;
  nbt_hold_state state = NBT_HOLD_HELD;
  if (n <= 0 || nbt_hold_state_parse(line, static_cast<size_t>(n), &seq, &state)) return 0;
  if (sequence) *sequence = seq;
  return state == NBT_HOLD_HELD ? 1 : 2;
}

bool Lifecycle::send_ready() {
  if (ready_fd_ < 0) return true;
  const ssize_t n = write(ready_fd_, "R", 1);
  if (n == 1) {
    if (!ready_sent_) ready_sent_ = true; /* read by Beat, on any thread */
    return true;
  }
  if (n < 0 && (errno == EAGAIN || errno == EINTR)) return true;
  return false;
}

void Lifecycle::send_status(uint64_t now_ms, const char* text) {
  if (status_fd_ < 0) return;
  char clean[kBridgeStatusMax + 1];
  if (bridge_status_sanitize(text, clean) == 0) return;
  char line[64];
  const int n = bridge_status_format(now_ms, clean, line, sizeof(line));
  if (n <= 0) return;
  if (lseek(status_fd_, 0, SEEK_SET) == 0 && write(status_fd_, line, static_cast<size_t>(n)) == n) {
    if (ftruncate(status_fd_, static_cast<off_t>(n)) < 0) {
      /* A longer previous line stays visible past this one; nothing to do. */
    }
  }
}

void Lifecycle::reload_settings(bool* changed) {
  if (changed) *changed = false;
  if (!settings_file_[0]) return;
  Settings next = env_settings_;
  const char* why = NULL;
  if (!settings_read_file(settings_file_, &next, &why)) {
    if (why != last_settings_error_) {
      log_info("live settings not applied: %s", why ? why : "unknown error");
    }
    last_settings_error_ = why;
    return;
  }
  last_settings_error_ = NULL;
  if (!next.equals(settings_)) {
    settings_ = next;
    ++settings_generation_;
    if (changed) *changed = true;
  }
}

void Lifecycle::tick(uint64_t now_ms, const char* status_text, bool* settings_changed) {
  if (settings_changed) *settings_changed = false;
  if (last_heartbeat_ms_ != 0 && now_ms - last_heartbeat_ms_ < 1000u) return;
  last_heartbeat_ms_ = now_ms;

  if (!send_ready()) {
    g_stopping = 1;
    return;
  }
  /* Files: with a disk that answers late, one look at the settings held the next beat back until
   * the manager ended the application (scan of 1 Jan 2027). */
  const Beat beat(*this);
  reload_settings(settings_changed);
  if (status_text) send_status(now_ms, status_text);
}

namespace {

/* One thread for every Beat of the process, started by the first and kept: a Beat costs two locks,
 * so each file call can have one (the runner's do). Asleep while there is none. */
const useconds_t kBeatUs = 250000;
const unsigned kBeatsMax = 120; /* 30 s: a call that long is a hang, left to the manager to catch */
pthread_mutex_t g_beat_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_beat_wake = PTHREAD_COND_INITIALIZER;
int g_beat_fd = -1;
unsigned g_beat_depth = 0;  /* calls under way, on any thread */
unsigned g_beat_serial = 0; /* counts the times there was none before */
unsigned g_beat_count = 0;
bool g_beat_started = false, g_beat_asleep = false;

void* beat_run(void*) {
  pthread_mutex_lock(&g_beat_lock);
  for (;;) {
    while (!g_beat_depth) {
      g_beat_asleep = true;
      pthread_cond_wait(&g_beat_wake, &g_beat_lock);
      g_beat_asleep = false;
    }
    const unsigned serial = g_beat_serial;
    pthread_mutex_unlock(&g_beat_lock);
    usleep(kBeatUs);
    pthread_mutex_lock(&g_beat_lock);
    if (g_beat_depth && serial == g_beat_serial && g_beat_fd >= 0 && g_beat_count < kBeatsMax) {
      ++g_beat_count;
      const ssize_t n = write(g_beat_fd, "R", 1);
      (void)n; /* a full pipe or a closed one: tick() sees it on return */
    }
  }
  return NULL;
}

/* Before the manager's pipe is closed: its number may be another file's next. */
void forget_beat_fd(int fd) {
  pthread_mutex_lock(&g_beat_lock);
  if (g_beat_fd == fd) g_beat_fd = -1;
  pthread_mutex_unlock(&g_beat_lock);
}

/* With the lock held. Signals stay with the threads that handle them. */
bool beat_thread() {
  if (g_beat_started) return true;
  sigset_t all, previous;
  sigfillset(&all);
  if (pthread_sigmask(SIG_BLOCK, &all, &previous)) return false;
  pthread_t thread;
  g_beat_started = pthread_create(&thread, NULL, &beat_run, NULL) == 0;
  if (g_beat_started) pthread_detach(thread);
  (void)pthread_sigmask(SIG_SETMASK, &previous, NULL);
  return g_beat_started;
}

}  // namespace

Lifecycle::Beat::Beat(const Lifecycle& lifecycle) : impl_(NULL) {
  if (!lifecycle.ready_sent_ || lifecycle.ready_fd_ < 0) return;
  pthread_mutex_lock(&g_beat_lock);
  if (beat_thread()) {
    g_beat_fd = lifecycle.ready_fd_;
    if (g_beat_depth++ == 0) {
      ++g_beat_serial;
      g_beat_count = 0;
      if (g_beat_asleep) pthread_cond_signal(&g_beat_wake);
    }
    impl_ = &g_beat_depth;
  }
  pthread_mutex_unlock(&g_beat_lock);
}

Lifecycle::Beat::~Beat() {
  if (!impl_) return;
  pthread_mutex_lock(&g_beat_lock);
  --g_beat_depth;
  pthread_mutex_unlock(&g_beat_lock);
}

bool Lifecycle::stopping() const {
  return g_stopping != 0;
}

bool Lifecycle::show_requested() const {
  return g_show_requested != 0;
}

bool Lifecycle::consume_show_requested() {
  if (!g_show_requested) return false;
  g_show_requested = 0;
  return true;
}

void Lifecycle::request_stop() {
  if (!g_stopping) {
    g_stopping = 1;
    if (ready_sent_) (void)send_ready();
  }
}

}  // namespace app
}  // namespace nbt

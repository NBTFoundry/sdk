// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/audio_route.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/child.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

extern "C" char** environ;

namespace nbt {
namespace app {

namespace {

const uint32_t kDefaultConnId = 0xb8u;
const int kChildTimeoutMs = 5000;
const int kMaxRetries = 5;
const unsigned kRetryDelaysMs[kMaxRetries] = {2000u, 3000u, 5000u, 5000u, 5000u};
const size_t kChildEnvMax = 512;
/* How long a build waits for the table to show its connection. */
const unsigned kTableWaitMs = 1000;
const unsigned kTablePollMs = 25;

void trim_output(char* s) {
  if (!s) return;
  for (size_t i = 0; s[i]; ++i) {
    if (s[i] == '\r' || s[i] == '\n') s[i] = ' ';
  }
  size_t len = strlen(s);
  while (len > 0 && s[len - 1] == ' ') s[--len] = '\0';
}

/* NBT_AUDIO_ROUTE_NOTE names a file in which the manager wants the
 * connection noted before it is built, "NBTROUTE1 <pid> <connection, hex>\n",
 * private to this user: while this process lives, the manager keeps iDrive
 * from seeing that connection (it would switch to that source's own screen).
 * Removed once the connection is released. */
void note_route(uint32_t conn, bool held) {
  const char* path = getenv("NBT_AUDIO_ROUTE_NOTE");
  if (!path || path[0] != '/' || conn == 0 || conn > 0xffffu) return;
  if (!held) {
    (void)unlink(path);
    return;
  }
  char text[40];
  const int length = snprintf(text, sizeof(text), "NBTROUTE1 %ld %x\n", static_cast<long>(getpid()),
                              static_cast<unsigned>(conn));
  int flags = O_WRONLY | O_CREAT | O_TRUNC;
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
  const int fd = open(path, flags, 0600);
  if (fd < 0 || fchmod(fd, 0600) != 0 ||
      write(fd, text, static_cast<size_t>(length)) != static_cast<ssize_t>(length)) {
    log_info("audio route: connection 0x%x not noted in %s (errno %d)", static_cast<unsigned>(conn),
             path, errno);
  }
  if (fd >= 0) close(fd);
}

bool has_row(const uint16_t* rows, size_t count, uint32_t conn) {
  for (size_t i = 0; i < count; ++i) {
    if (rows[i] == conn) return true;
  }
  return false;
}

void sleep_ms(unsigned ms) {
  struct timespec ts;
  ts.tv_sec = static_cast<time_t>(ms / 1000u);
  ts.tv_nsec = static_cast<long>((ms % 1000u) * 1000000ul);
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
  }
}

/* "0xc7, 0x1" for the log. */
void rows_text(const uint16_t* rows, size_t count, char* out, size_t size) {
  size_t used = 0;
  out[0] = '\0';
  for (size_t i = 0; i < count && used < size; ++i) {
    const int n = snprintf(out + used, size - used, "%s0x%x", i ? ", " : "",
                           static_cast<unsigned>(rows[i]));
    if (n < 0) break;
    used += static_cast<size_t>(n);
  }
}

/* Before its own goes: the rows still to build again, none when its own is no
 * longer in the table (another source took its place since: the driver's
 * choice, kept) or the table is not there. */
size_t still_to_build(const char* table, uint32_t conn, uint16_t* rows, size_t count) {
  uint16_t now[AudioRoute::kTableRows];
  const int n = AudioRoute::read_table(table, now, AudioRoute::kTableRows);
  char list[96];
  rows_text(rows, count, list, sizeof(list));
  if (n < 0 || !has_row(now, static_cast<size_t>(n), conn)) {
    log_info("audio route 0x%x: %s; %s not built again", static_cast<unsigned>(conn),
             n < 0 ? "no connection table" : "another source took its place", list);
    return 0;
  }
  size_t kept = 0;
  for (size_t i = 0; i < count; ++i) {
    if (!has_row(now, static_cast<size_t>(n), rows[i])) rows[kept++] = rows[i];
  }
  return kept;
}

}  // namespace

const size_t AudioRoute::kTableRows;
const uint16_t AudioRoute::kGuidanceConn;

int AudioRoute::parse_table(const char* text, size_t size, uint16_t* rows, size_t max) {
  static const char kMagic[] = "NBTTABLE1";
  const size_t magic = sizeof(kMagic) - 1;
  if (!text || !rows || size <= magic || memcmp(text, kMagic, magic) != 0) return -1;
  size_t i = magic, count = 0;
  while (i < size && text[i] == ' ') {
    uint32_t value = 0;
    size_t digits = 0;
    for (++i; i < size && digits < 4; ++i, ++digits) {
      const char ch = text[i];
      if (ch >= '0' && ch <= '9') {
        value = value * 16u + static_cast<uint32_t>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        value = value * 16u + static_cast<uint32_t>(ch - 'a') + 10u;
      } else {
        break;
      }
    }
    if (!digits || count >= max) return -1;
    rows[count++] = static_cast<uint16_t>(value);
  }
  return i < size && text[i] == '\n' ? static_cast<int>(count) : -1;
}

int AudioRoute::read_table(const char* path, uint16_t* rows, size_t max) {
  struct stat st;
  if (!path || path[0] != '/' || lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
  int flags = O_RDONLY;
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
  const int fd = open(path, flags);
  if (fd < 0) return -1;
  char text[128];
  ssize_t n;
  do {
    n = read(fd, text, sizeof(text));
  } while (n < 0 && errno == EINTR);
  close(fd);
  return n > 0 ? parse_table(text, static_cast<size_t>(n), rows, max) : -1;
}

size_t AudioRoute::displaced(const uint16_t* before, size_t before_count, const uint16_t* after,
                             size_t after_count, uint32_t conn, uint16_t* out, size_t max) {
  size_t count = 0;
  for (size_t i = 0; i < before_count && count < max; ++i) {
    if (before[i] != conn && before[i] != kGuidanceConn &&
        !has_row(after, after_count, before[i]) &&
        !has_row(out, count, before[i])) {
      out[count++] = before[i];
    }
  }
  return count;
}

uint32_t AudioRoute::parse_conn_env(const char* val, uint32_t fallback) {
  if (!val || !val[0]) return fallback;
  char* end = NULL;
  errno = 0;
  unsigned long parsed = strtoul(val, &end, 0);
  if (errno != 0 || end == val || *end != '\0' || parsed > 0xfffffffful) {
    return fallback;
  }
  return static_cast<uint32_t>(parsed);
}

uint32_t AudioRoute::conn_file(const char* data_dir, uint32_t fallback) {
  char path[512];
  struct stat st;
  if (!data_dir || !data_dir[0] ||
      snprintf(path, sizeof(path), "%s/audio-conn", data_dir) >= static_cast<int>(sizeof(path)) ||
      lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 32) {
    return fallback;
  }
  FILE* fp = fopen(path, "r");
  if (!fp) return fallback;
  char line[40] = "";
  const bool read = fgets(line, sizeof(line), fp) != NULL;
  fclose(fp);
  if (!read) return fallback;
  line[strcspn(line, "\r\n")] = '\0';
  return parse_conn_env(line, fallback);
}

AudioRoute::AudioRoute()
    : thread_(),
      displaced_count_(0),
      conn_id_(kDefaultConnId),
      configured_(false),
      thread_running_(false),
      stop_requested_(false),
      wanted_(false),
      refresh_(false),
      built_(false),
      fail_streak_(0) {
  path_[0] = '\0';
  table_[0] = '\0';
  pthread_mutex_init(&mu_, NULL);
  pthread_cond_init(&cond_, NULL);
}

AudioRoute::~AudioRoute() {
  stop();
  pthread_cond_destroy(&cond_);
  pthread_mutex_destroy(&mu_);
}

bool AudioRoute::configured() const {
  pthread_mutex_lock(&mu_);
  bool c = configured_;
  pthread_mutex_unlock(&mu_);
  return c;
}

bool AudioRoute::built() const {
  pthread_mutex_lock(&mu_);
  bool b = built_;
  pthread_mutex_unlock(&mu_);
  return b;
}

bool AudioRoute::configure() {
  pthread_mutex_lock(&mu_);
  path_[0] = '\0';
  configured_ = false;
  const uint32_t from_file = conn_file(getenv("NBT_DATA_DIR"), kDefaultConnId);
  conn_id_ = parse_conn_env(getenv("NBT_AUDIO_CONN"), from_file);
  if (conn_id_ == 0) {
    pthread_mutex_unlock(&mu_);
    log_debug("audio route disabled (NBT_AUDIO_CONN=0)");
    return false;
  }

  (void)find_binary(path_, sizeof(path_));

  configured_ = (path_[0] != '\0');
  const char* table = getenv("NBT_AUDIO_TABLE");
  snprintf(table_, sizeof(table_), "%s",
           table && table[0] == '/' && strlen(table) < sizeof(table_) ? table : "");
  const uint32_t conn = conn_id_;
  pthread_mutex_unlock(&mu_);
  if (from_file != kDefaultConnId) {
    log_info("audio connection 0x%x from audio-conn in the data folder (default 0x%x)",
             static_cast<unsigned>(conn), static_cast<unsigned>(kDefaultConnId));
  }
  if (configured_) {
    log_debug("audio route using %s conn=0x%x", path_, static_cast<unsigned>(conn_id_));
  } else {
#ifdef __QNXNTO__
    log_info("audioconn not found; connection 0x%x will not be built",
             static_cast<unsigned>(conn_id_));
#else
    log_debug("audioconn not found; audio routing disabled");
#endif
  }
  return configured_;
}

void AudioRoute::start() {
  pthread_mutex_lock(&mu_);
  if (thread_running_ || !configured_) {
    pthread_mutex_unlock(&mu_);
    return;
  }
  stop_requested_ = false;
  fail_streak_ = 0;
  if (pthread_create(&thread_, NULL, &AudioRoute::worker_entry, this) == 0) {
    thread_running_ = true;
  } else {
    log_info("audio route worker failed to start");
  }
  pthread_mutex_unlock(&mu_);
}

void AudioRoute::set_wanted(bool wanted) {
  pthread_mutex_lock(&mu_);
  wanted_ = wanted;
  if (wanted) fail_streak_ = 0;
  pthread_cond_signal(&cond_);
  pthread_mutex_unlock(&mu_);
}

void AudioRoute::refresh() {
  pthread_mutex_lock(&mu_);
  if (wanted_) {
    refresh_ = true;
    fail_streak_ = 0;
    pthread_cond_signal(&cond_);
  }
  pthread_mutex_unlock(&mu_);
}

void AudioRoute::stop() {
  pthread_mutex_lock(&mu_);
  wanted_ = false;
  stop_requested_ = true;
  pthread_cond_signal(&cond_);
  bool join = thread_running_;
  pthread_mutex_unlock(&mu_);

  if (join) {
    pthread_join(thread_, NULL);
    pthread_mutex_lock(&mu_);
    thread_running_ = false;
    pthread_mutex_unlock(&mu_);
  }
}

void* AudioRoute::worker_entry(void* arg) {
  static_cast<AudioRoute*>(arg)->worker_loop();
  return NULL;
}

bool AudioRoute::sleep_ms_interruptible_locked(unsigned ms) {
  const bool want_snapshot = wanted_;
  struct timespec deadline;
  if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) return !stop_requested_;
  deadline.tv_sec += static_cast<time_t>(ms / 1000u);
  deadline.tv_nsec += static_cast<long>((ms % 1000u) * 1000000ul);
  if (deadline.tv_nsec >= 1000000000L) {
    deadline.tv_sec += 1;
    deadline.tv_nsec -= 1000000000L;
  }
  while (!stop_requested_ && wanted_ == want_snapshot) {
    int rc = pthread_cond_timedwait(&cond_, &mu_, &deadline);
    if (rc == ETIMEDOUT) break;
  }
  return !stop_requested_ && wanted_ == want_snapshot;
}

bool AudioRoute::find_binary(char* out, size_t size) {
  if (!out || !size) return false;
  out[0] = '\0';
  const char* override_path = getenv("NBT_AUDIOCONN");
  if (override_path && override_path[0]) {
    if (access(override_path, X_OK) == 0 && strlen(override_path) < size) {
      snprintf(out, size, "%s", override_path);
    }
  } else {
    static const char* const kCandidates[] = {
        "/fs/sda0/opt/mm/bin/audioconn",
        "/opt/mm/bin/audioconn",
    };
    for (size_t i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); ++i) {
      if (access(kCandidates[i], X_OK) == 0 && strlen(kCandidates[i]) < size) {
        snprintf(out, size, "%s", kCandidates[i]);
        break;
      }
    }
  }
  return out[0] != '\0';
}

int AudioRoute::run_audioconn(const char* path, char op, uint32_t conn_id, char* out_buf,
                              size_t out_size) {
  return run(path, op, &conn_id, 1, out_buf, out_size);
}

int AudioRoute::run(const char* path, char op, const uint32_t* args, int count, char* out_buf,
                    size_t out_size) {
  if (out_buf && out_size > 0) out_buf[0] = '\0';
  if (!path || count < 0 || count > 2) return -1;
  int pipefd[2] = {-1, -1};
  if (pipe(pipefd) != 0) return -1;
  (void)fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
  (void)fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);

  char flag_arg[4] = {'-', op, '\0', '\0'};
  char arg_text[2][16];
  char* argv[5] = {const_cast<char*>(path), flag_arg, NULL, NULL, NULL};
  for (int i = 0; i < count; ++i) {
    snprintf(arg_text[i], sizeof(arg_text[i]), "0x%x", static_cast<unsigned>(args[i]));
    argv[2 + i] = arg_text[i];
  }

  char* envp[kChildEnvMax];
  if (child_environment(environ, NULL, envp, kChildEnvMax) < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    if (out_buf && out_size > 1) snprintf(out_buf, out_size, "environment too large");
    return -1;
  }

  int nullfd = open("/dev/null", O_RDONLY);
  const int fds[3] = {nullfd, pipefd[1], pipefd[1]};
  pid_t pid = -1;
  const int spawn_err = spawn_child(path, argv, envp, fds, 3, false, &pid);
  if (nullfd >= 0) close(nullfd);
  if (spawn_err != 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    if (out_buf && out_size > 1) {
      snprintf(out_buf, out_size, "spawn errno %d (%s)", spawn_err, strerror(spawn_err));
    }
    return -1;
  }

  close(pipefd[1]);
  size_t used = 0;
  bool timed_out = false;
  const uint64_t deadline = monotonic_ms() + static_cast<uint64_t>(kChildTimeoutMs);
  for (;;) {
    uint64_t now = monotonic_ms();
    int left_ms = (now < deadline) ? static_cast<int>(deadline - now) : 0;
    if (left_ms <= 0) {
      timed_out = true;
      break;
    }
    struct pollfd pfd;
    pfd.fd = pipefd[0];
    pfd.events = POLLIN;
    pfd.revents = 0;
    int ready = poll(&pfd, 1, left_ms);
    if (ready < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (ready == 0) {
      timed_out = true;
      break;
    }
    char chunk[128];
    ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;
    if (out_buf && out_size > 1 && used + 1 < out_size) {
      size_t keep = static_cast<size_t>(n);
      size_t avail = out_size - 1 - used;
      if (keep > avail) keep = avail;
      memcpy(out_buf + used, chunk, keep);
      used += keep;
      out_buf[used] = '\0';
    }
  }
  close(pipefd[0]);
  if (timed_out) {
    (void)kill(pid, SIGKILL);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  if (timed_out) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* After its own was built: the rows it took the place of, once the table
 * shows it (none without a table, or when it does not within a second). */
size_t AudioRoute::took_place_of(const char* table, const uint16_t* before, int before_count,
                                 uint32_t conn, uint16_t* out) {
  if (!table[0] || before_count < 0) return 0;
  uint16_t after[kTableRows];
  for (unsigned waited = 0; waited <= kTableWaitMs; waited += kTablePollMs) {
    const int n = read_table(table, after, kTableRows);
    if (n >= 0 && has_row(after, static_cast<size_t>(n), conn)) {
      return displaced(before, static_cast<size_t>(before_count), after, static_cast<size_t>(n),
                       conn, out, kTableRows);
    }
    sleep_ms(kTablePollMs);
  }
  return 0;
}

/* What its own took the place of, built again as iDrive builds a source the
 * driver picks (ConnectionMaster's BuildHighSyncConnection). */
void AudioRoute::build_again(const char* path, uint32_t conn, const uint16_t* rows, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    char out[256];
    const int rc = run_audioconn(path, 'b', rows[i], out, sizeof(out));
    trim_output(out);
    log_info("audio route 0x%x released; 0x%x, which played before it, built again (rc=%d)%s%s",
             static_cast<unsigned>(conn), static_cast<unsigned>(rows[i]), rc, out[0] ? ": " : "",
             out);
  }
}

/* Called with mu_ held and built_ set; returns with it held. A release for
 * good builds again what its own took the place of. */
void AudioRoute::release(const char* path, uint32_t conn, bool for_good) {
  char table[sizeof(table_)];
  snprintf(table, sizeof(table), "%s", table_);
  uint16_t again[kTableRows];
  size_t again_count = 0;
  if (for_good) {
    again_count = displaced_count_;
    memcpy(again, displaced_, again_count * sizeof(again[0]));
    displaced_count_ = 0;
  }
  pthread_mutex_unlock(&mu_);
  if (again_count) again_count = still_to_build(table, conn, again, again_count);
  char out[256];
  const int rc = run_audioconn(path, 'r', conn, out, sizeof(out));
  trim_output(out);
  if (for_good) {
    log_debug("audio route 0x%x released rc=%d %s", static_cast<unsigned>(conn), rc, out);
  } else {
    log_info("audio route 0x%x released to build it again (rc=%d)", static_cast<unsigned>(conn), rc);
  }
  build_again(path, conn, again, again_count);
  if (for_good) {
    // The note outlives the source built again: while it holds, the manager
    // keeps iDrive from reading that the source left and came back, which it
    // counts as a new source, switching to its screen (car, manager 0.31.2:
    // the manager closed half a second after the build). Kept for a refresh:
    // the build that follows stays hidden too.
    for (unsigned waited = 0; again_count && waited <= kTableWaitMs; waited += kTablePollMs) {
      uint16_t now[kTableRows];
      const int n = read_table(table, now, kTableRows);
      size_t back = 0;
      for (size_t i = 0; n >= 0 && i < again_count; ++i) {
        back += has_row(now, static_cast<size_t>(n), again[i]) ? 1u : 0u;
      }
      if (back == again_count) break;
      sleep_ms(kTablePollMs);
    }
    note_route(conn, false);
  }
  pthread_mutex_lock(&mu_);
  built_ = false;
}

void AudioRoute::worker_loop() {
  pthread_mutex_lock(&mu_);
  for (;;) {
    while (!stop_requested_ && !(refresh_ && wanted_ && built_) &&
           ((wanted_ && (built_ || fail_streak_ > kMaxRetries)) || (!wanted_ && !built_))) {
      pthread_cond_wait(&cond_, &mu_);
    }
    const bool refresh = refresh_ && wanted_ && built_ && !stop_requested_;
    refresh_ = false;

    char path_copy[sizeof(path_)];
    snprintf(path_copy, sizeof(path_copy), "%s", path_);
    uint32_t conn_copy = conn_id_;

    if (stop_requested_) {
      if (built_) release(path_copy, conn_copy, true);
      break;
    }

    if (wanted_ && !built_) {
      char table[sizeof(table_)];
      snprintf(table, sizeof(table), "%s", table_);
      pthread_mutex_unlock(&mu_);
      uint16_t before[kTableRows], took[kTableRows];
      const int before_count = table[0] ? read_table(table, before, kTableRows) : -1;
      char out[256];
      note_route(conn_copy, true);  // before the car announces the connection
      int rc = run_audioconn(path_copy, 'b', conn_copy, out, sizeof(out));
      trim_output(out);
      if (rc != 0) note_route(conn_copy, false);
      const size_t took_count =
          rc == 0 ? took_place_of(table, before, before_count, conn_copy, took) : 0;
      pthread_mutex_lock(&mu_);
      if (took_count) {  // a refresh that displaced nothing keeps what was
        memcpy(displaced_, took, took_count * sizeof(took[0]));
        displaced_count_ = took_count;
        char list[96];
        rows_text(took, took_count, list, sizeof(list));
        log_info("audio route 0x%x took the place of %s, built again when it is released",
                 static_cast<unsigned>(conn_copy), list);
      }
      if (rc == 0) {
        built_ = true;
        fail_streak_ = 0;
        log_info("audio route 0x%x granted%s%s", static_cast<unsigned>(conn_copy),
                 out[0] ? ": " : "", out);
        if (stop_requested_ || !wanted_) {
          /* Mute or stop raced with the build: loop immediately to release it. */
          continue;
        }
      } else {
        ++fail_streak_;
        if (fail_streak_ == 1 || fail_streak_ > kMaxRetries) {
          log_info("audio route 0x%x build failed rc=%d (%s)%s", static_cast<unsigned>(conn_copy),
                   rc, out[0] ? out : "no output", fail_streak_ > kMaxRetries ? "; giving up" : "");
        } else {
          log_debug("audio route 0x%x retry %d/%d rc=%d (%s)", static_cast<unsigned>(conn_copy),
                    fail_streak_ - 1, kMaxRetries, rc, out);
        }
        if (fail_streak_ <= kMaxRetries && !stop_requested_ && wanted_) {
          unsigned delay = kRetryDelaysMs[fail_streak_ - 1];
          (void)sleep_ms_interruptible_locked(delay);
        }
      }
    } else if ((!wanted_ || refresh) && built_) {
      release(path_copy, conn_copy, !refresh);
      fail_streak_ = 0;
    }
  }
  pthread_mutex_unlock(&mu_);
}

}  // namespace app
}  // namespace nbt

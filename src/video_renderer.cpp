// SPDX-License-Identifier: MPL-2.0
#include "video_renderer.hpp"

#include <string.h>

namespace nbt {
namespace app {

bool renderer_should_start(bool coded, bool running, bool tried, unsigned uptime_s,
                           unsigned boot_s) {
  if (running || tried) return false;
  return !coded || uptime_s >= boot_s;
}

bool renderer_path_is(const char* exe, size_t size) {
  static const char kTail[] = "/mm-renderer";
  while (size && (exe[size - 1] == '\n' || exe[size - 1] == 0)) --size;
  const size_t tail = sizeof(kTail) - 1;
  return size >= tail && !memcmp(exe + size - tail, kTail, tail);
}

}  // namespace app
}  // namespace nbt

#ifdef __QNXNTO__

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace app {
namespace {

const char kRenderer[] = "/opt/conn/bin/carplay/mm-renderer";
const char kNote[] = "/dev/shmem/nbt-video-renderer.pid";
/* Connectivity's CarPlay writes it from the coding (NBT Manager's
 * docs/head-unit-interfaces.md, "Video decoding"). */
const char* const kCarplayIni[] = {"/var/opt/conn/carplay/carplay.ini",
                                   "/fs/sda1/opt/conn/carplay/carplay.ini", NULL};
const unsigned kBootS = 60;
/* Connectivity.cfg's environment and priority for the renderer. */
const char* const kEnv[] = {
    "LD_LIBRARY_PATH=/opt/conn/lib/carplay:/opt/conn/lib/carplay/mmedia:/boot/lib:/lib:/usr/lib:"
    "/opt/os/lib:/opt/sys/lib:/opt/core/lib:/opt/car/lib:/lib/graphics/omap5430",
    "MM_RENDERER_CONFIG=/opt/conn/etc/carplay/mm-renderer.conf",
    "MM_PLAYLIST_CONFIG=/opt/conn/etc/carplay/mm-playlist.conf",
    "MM_INIT=/opt/conn/lib/carplay/mm",
    "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin",
    NULL};
const int kPriority = 10;

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
bool g_tried = false;
pid_t g_ours = -1; /* started or adopted by this process: stopped at its exit */

bool is_renderer(pid_t pid) {
  char path[48], exe[256];
  snprintf(path, sizeof(path), "/proc/%d/exefile", static_cast<int>(pid));
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return false;
  const ssize_t n = read(fd, exe, sizeof(exe));
  close(fd);
  return n > 0 && renderer_path_is(exe, static_cast<size_t>(n));
}

bool any_running() {
  DIR* proc = opendir("/proc");
  if (!proc) return false;
  bool found = false;
  struct dirent* e;
  while (!found && (e = readdir(proc)) != NULL) {
    char* end = NULL;
    const long pid = strtol(e->d_name, &end, 10);
    if (end != e->d_name && !*end && pid > 1) found = is_renderer(static_cast<pid_t>(pid));
  }
  closedir(proc);
  return found;
}

bool coded() {
  for (const char* const* p = kCarplayIni; *p; ++p) {
    if (access(*p, F_OK) == 0) return true;
  }
  return false;
}

pid_t noted() {
  char text[16];
  const int fd = open(kNote, O_RDONLY);
  if (fd < 0) return -1;
  const ssize_t n = read(fd, text, sizeof(text) - 1);
  close(fd);
  if (n <= 0) return -1;
  text[n] = 0;
  const long pid = strtol(text, NULL, 10);
  return pid > 1 ? static_cast<pid_t>(pid) : -1;
}

void note(pid_t pid) {
  const int fd = open(kNote, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return;
  char text[16];
  const int n = snprintf(text, sizeof(text), "%d\n", static_cast<int>(pid));
  (void)!write(fd, text, static_cast<size_t>(n));
  close(fd);
}

void stop_ours() {
  pthread_mutex_lock(&g_lock);
  const pid_t pid = g_ours;
  g_ours = -1;
  pthread_mutex_unlock(&g_lock);
  if (pid <= 0 || !is_renderer(pid)) return;
  log_info("video: stopping the mm-renderer this application started (pid %d)",
           static_cast<int>(pid));
  kill(pid, SIGTERM);
  for (int i = 0; i < 10 && is_renderer(pid); ++i) usleep(50000);
  if (is_renderer(pid)) kill(pid, SIGKILL);
  (void)waitpid(pid, NULL, WNOHANG);
  unlink(kNote);
}

pid_t start() {
  struct inheritance inherit;
  memset(&inherit, 0, sizeof(inherit));
  /* Its own session, default signals, iDrive's priority; stdin, stdout and
   * stderr closed. -f keeps it in the foreground, so the pid is the
   * renderer's. */
  inherit.flags = SPAWN_SETSID | SPAWN_SETSIGDEF | SPAWN_SETSIGMASK | SPAWN_EXPLICIT_SCHED;
  sigfillset(&inherit.sigdefault);
  sigemptyset(&inherit.sigmask);
  inherit.policy = SCHED_RR;
  inherit.param.sched_priority = kPriority;
  const int fds[3] = {SPAWN_FDCLOSED, SPAWN_FDCLOSED, SPAWN_FDCLOSED};
  char* const argv[] = {const_cast<char*>(kRenderer), const_cast<char*>("-f"),
                        const_cast<char*>("-r"),
                        const_cast<char*>("/pps/services/multimedia/renderer"), NULL};
  return spawn(kRenderer, 3, fds, &inherit, argv, const_cast<char* const*>(kEnv));
}

}  // namespace

void renderer_ensure() {
  const char* off = getenv("NBT_VIDEO_RENDERER");
  if (off && !strcmp(off, "0")) return;
  pthread_mutex_lock(&g_lock);
  if (g_tried || g_ours > 0) {
    pthread_mutex_unlock(&g_lock);
    return;
  }
  const pid_t left = noted();
  if (left > 0 && is_renderer(left)) { /* one an earlier application started and left */
    g_ours = left;
    g_tried = true;
    pthread_mutex_unlock(&g_lock);
    atexit(&stop_ours);
    log_info("video: mm-renderer pid %d, started by an earlier application, is this one's now",
             static_cast<int>(left));
    return;
  }
  const bool is_coded = coded();
  const bool running = any_running();
  const unsigned uptime_s = static_cast<unsigned>(monotonic_ms() / 1000);
  if (!renderer_should_start(is_coded, running, false, uptime_s, kBootS)) {
    pthread_mutex_unlock(&g_lock);
    if (!running)
      log_info("video: no mm-renderer yet; iDrive starts its own with CarPlay (up %u s)", uptime_s);
    return;
  }
  g_tried = true;
  const pid_t pid = start();
  if (pid > 0) {
    g_ours = pid;
    note(pid);
  }
  pthread_mutex_unlock(&g_lock);
  if (pid <= 0) {
    log_info("video: starting mm-renderer failed (errno %d)", errno);
    return;
  }
  atexit(&stop_ours);
  log_info("video: started the car's mm-renderer (pid %d): %s", static_cast<int>(pid),
           is_coded ? "CarPlay is coded but iDrive started none" : "CarPlay is not coded");
}

}  // namespace app
}  // namespace nbt

#else

namespace nbt {
namespace app {
void renderer_ensure() {}
}  // namespace app
}  // namespace nbt

#endif

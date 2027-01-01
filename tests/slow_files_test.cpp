// SPDX-License-Identifier: MPL-2.0
/* An application whose files answer late keeps its heartbeat: the manager ends one that is silent
 * for 3 s. The settings looked at every second (Lifecycle::tick), and a guest whose save thread
 * waits for the disk: the runner's own server and host calls, with a guest in this process. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gl_runner.h"
#include "guest_port.h"
#include "host_files.h"
#include "host_sys.h"
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "run.h"

using nbt::app::Lifecycle;
using nbt::app::monotonic_ms;

namespace {

const unsigned kSlowMs = 2500, kSilentMs = 1600; /* beats come at 1 s, a late call's from 250 ms on */
volatile int g_slow_lstat_ms = 0;
int g_failures = 0;
char g_dir[] = "/tmp/nbt-slow-XXXXXX";

void check(bool ok, const char* what) {
  printf("%s: %s\n", ok ? "ok" : "FAILED", what);
  g_failures += !ok;
}

/* The longest silence on a ready pipe, as the manager sees it. */
struct Meter {
  int fd;
  uint64_t longest;
  pthread_t thread;
  static void* run(void* arg) {
    Meter* m = static_cast<Meter*>(arg);
    char bytes[64];
    uint64_t last = 0;
    while (read(m->fd, bytes, sizeof(bytes)) > 0) {
      const uint64_t now = monotonic_ms();
      if (last && now - last > m->longest) m->longest = now - last;
      last = now;
    }
    return NULL;
  }
};

struct App {
  Lifecycle lifecycle;
  Meter meter;
  bool start() {
    int ready[2];
    char lease_path[64], r[16], l[16];
    snprintf(lease_path, sizeof(lease_path), "%s/lease", g_dir);
    const int lease = open(lease_path, O_RDWR | O_CREAT, 0600);
    if (lease < 0 || pipe(ready)) return false;
    snprintf(r, sizeof(r), "%d", ready[1]);
    snprintf(l, sizeof(l), "%d", lease);
    char name[] = "app", ready_flag[] = "--ready-fd", lease_flag[] = "--lease-fd";
    char* argv[] = {name, ready_flag, r, lease_flag, l, NULL};
    if (lifecycle.init(5, argv)) return false;
    meter.fd = ready[0];
    meter.longest = 0;
    return pthread_create(&meter.thread, NULL, Meter::run, &meter) == 0;
  }
  uint64_t end() {
    lifecycle.close_fds();
    pthread_join(meter.thread, NULL);
    close(meter.fd);
    return meter.longest;
  }
};

void slow_settings() {
  char path[64];
  snprintf(path, sizeof(path), "%s/settings", g_dir);
  const int fd = open(path, O_WRONLY | O_CREAT, 0600);
  check(fd >= 0 && write(fd, "NBTVALUES1\n", 11) == 11 && close(fd) == 0, "the settings file");
  setenv("NBT_LAUNCH", "user", 1);
  setenv("NBT_BRIDGE_CAPS", "live-settings", 1);
  setenv("NBT_SETTINGS_FILE", path, 1);
  App app;
  check(app.start() && app.lifecycle.send_ready(), "an application with live settings");
  const uint64_t until = monotonic_ms() + kSlowMs + 1500;
  g_slow_lstat_ms = kSlowMs;
  while (monotonic_ms() < until) {
    app.lifecycle.tick(monotonic_ms(), NULL, NULL);
    usleep(20000);
  }
  check(app.end() < kSilentMs, "its settings answer late: the heartbeat goes on");
  unsetenv("NBT_SETTINGS_FILE");
  unlink(path);
}

/* --- a guest of two threads, its requests carried here instead of by messages --- */

struct Call {
  uint8_t message[sizeof(nbt_guest_req) + 512];
  int length;
  int64_t result;
  bool done;
  Call* next;
};
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_changed = PTHREAD_COND_INITIALIZER;
Call* g_queue = NULL;
Call* g_serving = NULL;
volatile bool g_over = false;
App* g_app;

int64_t ask(int op, int32_t a, int32_t b = 0, const void* payload = NULL, uint32_t size = 0) {
  Call call;
  memset(&call, 0, sizeof(call));
  nbt_guest_req req;
  memset(&req, 0, sizeof(req));
  req.type = NBT_GUEST_MSG_TYPE;
  req.op = static_cast<uint16_t>(op);
  req.a = a;
  req.b = b;
  req.len1 = size;
  memcpy(call.message, &req, sizeof(req));
  if (size) memcpy(call.message + sizeof(req), payload, size);
  call.length = static_cast<int>(sizeof(req) + size);
  pthread_mutex_lock(&g_lock);
  Call** end = &g_queue;
  while (*end) end = &(*end)->next;
  *end = &call;
  pthread_cond_broadcast(&g_changed);
  while (!call.done) pthread_cond_wait(&g_changed, &g_lock);
  pthread_mutex_unlock(&g_lock);
  return call.result;
}

void* save_thread(void*) {
  const char name[] = "game.srm";
  const int64_t fd = ask(NBT_GUEST_OPEN, NBT_O_WRONLY | NBT_O_CREAT, 0600, name, sizeof(name));
  const int32_t slot = static_cast<int32_t>(fd);
  check(fd >= 0 && ask(NBT_GUEST_WRITE, slot, 0, "saved", 5) == 5, "the guest writes its save");
  check(ask(NBT_GUEST_SYNC, slot) == 0 && ask(NBT_GUEST_CLOSE, slot) == 0, "and has it on the disk");
  return NULL;
}

void* guest(void*) {
  pthread_t saver;
  (void)ask(NBT_GUEST_APP_READY, 0);
  const bool started = pthread_create(&saver, NULL, save_thread, NULL) == 0;
  const uint64_t until = monotonic_ms() + kSlowMs + 800;
  while (monotonic_ms() < until) {
    (void)ask(NBT_GUEST_APP_TICK, 0);
    usleep(20000);
  }
  if (started) pthread_join(saver, NULL);
  g_over = true;
  return NULL;
}

int32_t app_ready() { return g_app->lifecycle.send_ready() ? 0 : -NBT_EIO; }
uint32_t app_tick(const char* text) {
  g_app->lifecycle.tick(monotonic_ms(), text, NULL);
  return 0;
}

int32_t (*g_sync)(int32_t);
int32_t slow_sync(int32_t slot) {
  usleep(kSlowMs * 1000);
  return g_sync(slot);
}

void slow_save_of_a_guest() {
  App app;
  g_app = &app;
  check(app.start(), "a guest's runner");
  static nbt_host_v1 host;
  check(runner_sys_init(g_dir, "") == 0, "its folder");
  runner_sys_fill(&host);
  g_sync = host.file_sync;
  host.file_sync = slow_sync;
  runner_files_beat(&host, app.lifecycle);
  host.app_ready = app_ready;
  host.app_tick = app_tick;
  char name[] = "guest";
  char* argv[] = {name, NULL};
  (void)runner_run_guest("guest", argv, &host, 0);
  check(app.end() < kSilentMs, "its save waits for the disk: the heartbeat goes on");
  char path[64];
  snprintf(path, sizeof(path), "%s/game.srm", g_dir);
  struct stat st;
  check(stat(path, &st) == 0 && st.st_size == 5, "the save is whole");
  unlink(path);
}

}  // namespace

/* This program's own lstat(), which the SDK then calls: late once. */
extern "C" int lstat(const char* path, struct stat* out) {
  const int ms = g_slow_lstat_ms;
  if (ms) {
    g_slow_lstat_ms = 0;
    usleep(static_cast<useconds_t>(ms) * 1000);
  }
  return fstatat(AT_FDCWD, path, out, AT_SYMLINK_NOFOLLOW);
}

extern "C" {

struct nbtgl_functions nbtgl_fn;
int nbtgl_load(void* (*)(const char*)) { return 0; }
int nbtgl_run(volatile uint8_t*, uint32_t) { return 0; }

int guest_port_open(char* spec, size_t size) {
  snprintf(spec, size, "NBT_GUEST_SOCKET=3");
  return 0;
}

pid_t guest_port_spawn(const char*, char* const[], char* const[], int) {
  const pid_t pid = fork(); /* only to be waited for */
  if (!pid) {
    pause();
    _exit(0);
  }
  pthread_t thread;
  if (pthread_create(&thread, NULL, guest, NULL) == 0) pthread_detach(thread);
  return pid;
}

int guest_port_receive(void* buf, size_t size, pid_t pid) {
  pthread_mutex_lock(&g_lock);
  Call* call = g_queue;
  if (call) {
    g_queue = call->next;
    g_serving = call;
  }
  pthread_mutex_unlock(&g_lock);
  if (!call) {
    usleep(1000);
    if (g_over) (void)kill(pid, SIGKILL);
    return 0;
  }
  if (static_cast<size_t>(call->length) > size) return -1;
  memcpy(buf, call->message, static_cast<size_t>(call->length));
  return call->length;
}

void guest_port_reply(const nbt_guest_rep* rep, const void*, size_t) {
  pthread_mutex_lock(&g_lock);
  g_serving->result = rep->result;
  g_serving->done = true;
  pthread_cond_broadcast(&g_changed);
  pthread_mutex_unlock(&g_lock);
}

void guest_port_refuse(void) {
  nbt_guest_rep rep;
  memset(&rep, 0, sizeof(rep));
  rep.result = -NBT_EINVAL;
  guest_port_reply(&rep, NULL, 0);
}

void guest_port_close(void) {}
}

int main() {
  if (!mkdtemp(g_dir)) return 1;
  slow_settings();
  slow_save_of_a_guest();
  char path[64];
  snprintf(path, sizeof(path), "%s/lease", g_dir);
  unlink(path);
  rmdir(g_dir);
  printf("slow-files: %d failed\n", g_failures);
  return g_failures != 0;
}

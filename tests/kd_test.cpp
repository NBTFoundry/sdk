// SPDX-License-Identifier: MPL-2.0
// The original NBT's window (nbt/app/video_kd.hpp) against the fake NVIDIA
// stack (tests/fake_kd.c): opening, every pixel layout and scale, refusals,
// cleanup, and the deadline that ends a process stuck in a driver call.
// Usage: sdk-kd-test <folder with the fake's libKD.so, libEGL.so, libGLESv2_CM.so>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "nbt/app/video_kd.hpp"

using nbt::app::KdDeadline;
using nbt::app::KdWindow;
using nbt::app::KdWindowConfig;
namespace kd = nbt::app::kd;

namespace {

int failures = 0, checks = 0;
const char* g_libs = NULL;
char g_device[256];
unsigned (*fake_pixel)(int, int) = NULL;
int (*fake_live)() = NULL;

#define CHECK(c)                                                     \
  do {                                                               \
    ++checks;                                                        \
    if (!(c)) {                                                      \
      ++failures;                                                    \
      fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); \
    }                                                                \
  } while (0)

KdWindowConfig config(unsigned id = 0x1290, KdDeadline* deadline = NULL) {
  KdWindowConfig c = {id, g_libs, g_device, deadline, 0, 0, 0};
  return c;
}

uint16_t rgb565(unsigned r, unsigned g, unsigned b) {
  return static_cast<uint16_t>((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}

/* A picture whose pixel x, y is (x, y, x ^ y) in 8 bits, XRGB8888. */
void fill(uint32_t* pixels, int width, int height) {
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      pixels[y * width + x] =
          0xee000000u | static_cast<uint32_t>((x & 255) << 16 | (y & 255) << 8 | ((x ^ y) & 255));
    }
  }
}

void test_wal_ids() {
  CHECK(kd::wal_id(1290) == 0x1290);
  CHECK(kd::wal_id(1291) == 0x1291);
  CHECK(kd::wal_id(1281) == 0x1281);
  CHECK(kd::wal_id(4752) == 0x4752);
  CHECK(kd::wal_id(256) == 0);  // 0x256: the firmware's range
  CHECK(kd::wal_id(0) == 0);
  CHECK(kd::wal_id(-1290) == 0);
  CHECK(kd::wal_id(99999999) == 0);  // past WalServer's automatic ids
}

void test_refusals() {
  KdWindow window;
  char why[160] = "";
  KdWindowConfig c = config();
  c.lib_dir = "/nonexistent";
  CHECK(!window.open(c, why, sizeof(why)) && strstr(why, "libKD.so absent"));
  c = config();
  c.wal_device = "/nonexistent/WAL";
  CHECK(!window.open(c, why, sizeof(why)) && strstr(why, "no WAL server"));
  CHECK(!window.open(config(0x100), why, sizeof(why)) && strstr(why, "not a private one"));
  setenv("NBT_FAKE_KD_FAIL", "surface", 1);
  CHECK(!window.open(config(), why, sizeof(why)) && strstr(why, "window surface"));
  CHECK(fake_live() == 0);
  setenv("NBT_FAKE_KD_FAIL", "config", 1);
  CHECK(!window.open(config(), why, sizeof(why)) && strstr(why, "no window config"));
  setenv("NBT_FAKE_KD_FAIL", "window", 1);
  CHECK(!window.open(config(), why, sizeof(why)) && strstr(why, "KD window not created"));
  unsetenv("NBT_FAKE_KD_FAIL");
  CHECK(!window.opened() && fake_live() == 0);

  // The affected NBT advertises a lockable window with no client API.
  setenv("NBT_FAKE_KD_L15184A", "1", 1);
  setenv("NBT_FAKE_KD_FAIL", "window", 1);
  CHECK(!window.open(config(), why, sizeof(why)) && strstr(why, "and a client API"));
  CHECK(!window.opened() && fake_live() == 0);
  unsetenv("NBT_FAKE_KD_FAIL");
  unsetenv("NBT_FAKE_KD_L15184A");
}

void test_rgb565_window() {
  KdWindow window;
  char why[160] = "";
  CHECK(window.open(config(), why, sizeof(why)));
  CHECK(window.width() == 1280 && window.height() == 480 && window.wal_id() == 0x1290);
  char what[64];
  window.describe(what, sizeof(what));
  CHECK(!strcmp(what, "config 1, 16-bit, 1280x480"));

  static uint32_t frame[1280 * 480];
  fill(frame, 1280, 480);
  CHECK(window.present(frame, kd::kXrgb8888, 1280, 480, 1280 * 4, why, sizeof(why)));
  CHECK(fake_pixel(0, 0) == rgb565(0, 0, 0));
  CHECK(fake_pixel(100, 50) == rgb565(100, 50, 100 ^ 50));
  CHECK(fake_pixel(1279, 479) == rgb565(1279 & 255, 479 & 255, (1279 ^ 479) & 255));

  // Half size: twice as large, each pixel 2 x 2.
  fill(frame, 640, 240);
  CHECK(window.present(frame, kd::kXrgb8888, 640, 240, 640 * 4, why, sizeof(why)));
  CHECK(fake_pixel(2 * 33, 2 * 17) == rgb565(33, 17, 33 ^ 17));
  CHECK(fake_pixel(2 * 33 + 1, 2 * 17 + 1) == rgb565(33, 17, 33 ^ 17));

  // A size that does not divide: centred on black.
  fill(frame, 600, 200);
  CHECK(window.present(frame, kd::kXrgb8888, 600, 200, 600 * 4, why, sizeof(why)));
  CHECK(fake_pixel(0, 0) == 0 && fake_pixel(39, 39) == 0 && fake_pixel(1279, 479) == 0);
  CHECK(fake_pixel(40, 40) == rgb565(0, 0, 0));
  CHECK(fake_pixel(40 + 2 * 5, 40 + 2 * 3) == rgb565(5, 3, 5 ^ 3));
  CHECK(fake_pixel(40 + 1200, 40) == 0);

  // 16-bit pictures go as they are; rows `pitch` apart.
  static uint16_t half[320 * 240 + 8];
  for (int i = 0; i < 320 * 240; ++i) half[i] = 0;
  half[0] = 0xf800;
  half[321] = 0x07e0;  // pitch 321 * 2: row 1 starts at 321
  CHECK(window.present(half, kd::kRgb565, 320, 2, 321 * 2, why, sizeof(why)));
  // scale min(1280/320, 480/2) = 4, at 0, (480 - 8) / 2
  CHECK(fake_pixel(0, 236) == 0xf800 && fake_pixel(3, 239) == 0xf800);
  CHECK(fake_pixel(0, 240) == 0x07e0 && fake_pixel(0, 235) == 0);

  CHECK(!window.present(frame, kd::kXrgb8888, 1281, 480, 1281 * 4, why, sizeof(why)));
  CHECK(strstr(why, "does not fit") != NULL);
  CHECK(!window.present(frame, kd::kXrgb8888, 10, 10, 8, why, sizeof(why)));

  setenv("NBT_FAKE_KD_FAIL", "lock", 1);
  CHECK(!window.present(frame, kd::kXrgb8888, 10, 10, 40, why, sizeof(why)));
  CHECK(strstr(why, "lock (EGL error 0x3002)") != NULL);
  unsetenv("NBT_FAKE_KD_FAIL");

  window.close();
  CHECK(!window.opened() && fake_live() == 0);
}

void test_deep_window_with_alpha() {
  setenv("NBT_FAKE_KD_DEEP_LOCK", "1", 1);
  KdWindow window;
  char why[160] = "";
  KdWindowConfig c = config();
  c.config_id = 2;  // 32-bit RGBA: red at bit 0, alpha at 24
  CHECK(window.open(c, why, sizeof(why)));
  static uint32_t frame[64 * 32];
  fill(frame, 64, 32);
  CHECK(window.present(frame, kd::kXrgb8888, 64, 32, 64 * 4, why, sizeof(why)));
  // scale min(20, 15) = 15: 960 x 480 at 160, 0
  const unsigned want = 0xff000000u | (5u ^ 7u) << 16 | 7u << 8 | 5u;
  CHECK(fake_pixel(160 + 15 * 5, 15 * 7) == want);
  CHECK(fake_pixel(0, 0) == 0xff000000u);  // black, opaque
  window.close();
  unsetenv("NBT_FAKE_KD_DEEP_LOCK");
  CHECK(fake_live() == 0);
}

/* 16-bit pictures into a 32-bit X, R, G, B bitmap (the desktop's test
 * window, a deep desktop): each component as the generic conversion has it,
 * alpha opaque where the bitmap has one. */
void test_rgb565_into_xrgb() {
  for (int deep = 0; deep < 2; ++deep) {
    uint32_t out[3 * 2 * 2];
    memset(out, 0x55, sizeof(out));
    kd::Bitmap b;
    memset(&b, 0, sizeof(b));
    b.pixels = reinterpret_cast<unsigned char*>(out);
    b.pitch = 3 * 2 * 4;
    b.bytes = 4;
    b.offset[0] = 16, b.offset[1] = 8, b.offset[2] = 0, b.offset[3] = 24;
    b.bits[0] = b.bits[1] = b.bits[2] = 8;
    b.bits[3] = deep ? 8 : 0;
    const uint16_t in[3] = {0xf800, 0x07e0, 0x8410};  // red, green, grey (16, 32, 16)
    kd::blit(b, 6, 2, in, kd::kRgb565, 3, 1, sizeof(in), 2, 0, 0);
    const uint32_t a = deep ? 0xff000000u : 0;
    const uint32_t grey = a | (16u * 255u / 31u) << 16 | (32u * 255u / 63u) << 8 | 16u * 255u / 31u;
    CHECK(out[0] == (a | 0xff0000u) && out[1] == (a | 0xff0000u) && out[2] == (a | 0x00ff00u));
    CHECK(out[4] == grey && out[5] == grey && out[6 + 5] == grey && out[6] == (a | 0xff0000u));
    CHECK(kd::pack(b, 131, 129, 131) == (a | 131u << 16 | 129u << 8 | 131u));
  }
}

void test_swap_wants_a_context() {
  setenv("NBT_FAKE_KD_SWAP_NEEDS_CURRENT", "1", 1);
  KdWindow window;
  char why[160] = "";
  CHECK(window.open(config(), why, sizeof(why)));
  static uint32_t frame[16];
  CHECK(window.present(frame, kd::kXrgb8888, 4, 4, 16, why, sizeof(why)));
  CHECK(window.present(frame, kd::kXrgb8888, 4, 4, 16, why, sizeof(why)));
  window.close();
  unsetenv("NBT_FAKE_KD_SWAP_NEEDS_CURRENT");
  CHECK(fake_live() == 0);
}

void test_gles_window_on_lock_only_driver() {
  setenv("NBT_FAKE_KD_L15184A", "1", 1);
  KdWindow window;
  char why[160] = "";
  CHECK(!window.open(config(), why, sizeof(why)) && window.lock_unavailable());
  CHECK(fake_live() == 0);
  CHECK(window.open(config(), why, sizeof(why), KdWindow::kGles2));
  CHECK(!window.lock_unavailable());
  char what[64];
  window.describe(what, sizeof(what));
  CHECK(!strcmp(what, "GLES config 2, 32-bit, 1280x480"));
  CHECK(window.swap_gles(why, sizeof(why)));
  setenv("NBT_FAKE_KD_FAIL", "swap", 1);
  CHECK(!window.swap_gles(why, sizeof(why)) && strstr(why, "GLES swap"));
  unsetenv("NBT_FAKE_KD_FAIL");
  window.close();
  CHECK(fake_live() == 0);
  unsetenv("NBT_FAKE_KD_L15184A");
}

void expired(void* context, const char* call, unsigned ms) {
  char line[128];
  const int n = snprintf(line, sizeof(line), "%s %u\n", call, ms);
  const int fd = open(static_cast<const char*>(context), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0) {
    ssize_t ignored = write(fd, line, static_cast<size_t>(n));
    (void)ignored;
    close(fd);
  }
}

/* In a child: `hang` makes that call stick; the deadline must end the child
 * with status 7 after writing which call it was. */
void expect_deadline(const char* hang, const char* call) {
  char path[] = "/tmp/kd-test-XXXXXX";
  const int fd = mkstemp(path);
  CHECK(fd >= 0);
  close(fd);
  const pid_t child = fork();
  if (child == 0) {
    setenv("NBT_FAKE_KD_HANG", hang, 1);
    KdDeadline deadline;
    if (!deadline.start(expired, path, 7)) _exit(90);
    KdWindow window;
    KdWindowConfig c = config(0x1290, &deadline);
    c.open_ms = 300;
    c.call_ms = 300;
    char why[160];
    static uint32_t frame[16];
    if (!window.open(c, why, sizeof(why))) _exit(91);
    (void)window.present(frame, kd::kXrgb8888, 4, 4, 16, why, sizeof(why));
    _exit(92);
  }
  int status = 0;
  for (int i = 0; i < 100 && waitpid(child, &status, WNOHANG) == 0; ++i) usleep(50000);
  if (waitpid(child, &status, WNOHANG) == 0) {
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
    CHECK(!"the deadline never ended the child");
  }
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 7);
  char text[128] = "";
  FILE* in = fopen(path, "r");
  if (in) {
    if (!fgets(text, sizeof(text), in)) text[0] = 0;
    fclose(in);
  }
  unlink(path);
  char want[128];
  snprintf(want, sizeof(want), "%s 300\n", call);
  CHECK(!strcmp(text, want));
}

/* iDrive takes the screen in the middle of a frame (a call, the reverse
 * camera): the manager stops the process and continues it seconds later. The
 * time it stood still is not the call's. `stuck`: the call never returns after
 * that either, and the deadline must still end the process. */
void expect_paused(bool stuck) {
  const pid_t child = fork();
  if (child == 0) {
    KdDeadline deadline;
    if (!deadline.start(expired, const_cast<char*>("/nonexistent/x"), 7)) _exit(90);
    deadline.arm("presenting a frame", 400);
    usleep(50000);
    raise(SIGSTOP);
    usleep(stuck ? 5000000 : 100000);
    deadline.disarm();
    _exit(0);
  }
  int status = 0;
  CHECK(waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status));
  usleep(1200000);
  CHECK(kill(child, SIGCONT) == 0);
  CHECK(waitpid(child, &status, 0) == child);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == (stuck ? 7 : 0));
}

void test_deadline() {
  expect_deadline("egl", "opening the display");
  expect_deadline("swap", "presenting a frame");
  expect_deadline("lock", "presenting a frame");
  expect_paused(false);
  expect_paused(true);
  // Disarmed in time: nothing happens.
  KdDeadline deadline;
  CHECK(deadline.start(expired, const_cast<char*>("/nonexistent/x"), 7));
  deadline.arm("quick", 200);
  deadline.disarm();
  usleep(400000);
  deadline.stop();
  CHECK(true);  // still running
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <fake library folder>\n", argv[0]);
    return 2;
  }
  g_libs = argv[1];
  snprintf(g_device, sizeof(g_device), "%s/WAL", g_libs);
  const int fd = open(g_device, O_WRONLY | O_CREAT, 0600);
  if (fd >= 0) close(fd);
  char path[512];
  snprintf(path, sizeof(path), "%s/libKD.so", g_libs);
  void* fake = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  void* pixel = fake ? dlsym(fake, "fake_kd_pixel") : NULL;
  void* live = fake ? dlsym(fake, "fake_kd_live") : NULL;
  if (!pixel || !live) {
    fprintf(stderr, "%s: not the fake stack\n", path);
    return 2;
  }
  memcpy(&fake_pixel, &pixel, sizeof(pixel));
  memcpy(&fake_live, &live, sizeof(live));
  test_wal_ids();
  test_refusals();
  test_rgb565_window();
  test_deep_window_with_alpha();
  test_rgb565_into_xrgb();
  test_swap_wants_a_context();
  test_gles_window_on_lock_only_driver();
  test_deadline();
  printf("kd: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}

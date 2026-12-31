// SPDX-License-Identifier: MPL-2.0
// Runner's CPU pixel path on the original NBT. The fake stack and tiny shader
// stand-ins exercise the calls and uploads, not the unit's actual GPU.
#include <dlfcn.h>
#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "video_kd_pixels.hpp"

using nbt::app::KdDeadline;
using nbt::app::KdPixels;
using nbt::app::KdWindowConfig;
namespace kd = nbt::app::kd;

namespace {

int checks, failures;
#define CHECK(c)                                                     \
  do {                                                               \
    ++checks;                                                        \
    if (!(c)) {                                                      \
      ++failures;                                                    \
      fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); \
    }                                                                \
  } while (0)

void fixture(const char* path, const char* data) {
  FILE* f = fopen(path, "wb");
  CHECK(f != NULL);
  if (f) {
    CHECK(fputs(data, f) >= 0);
    CHECK(fclose(f) == 0);
  }
}

// A stuck driver must still end the process in both phases of the fallback.
void stuck(KdWindowConfig c, const char* dir, const char* phase) {
  const pid_t pid = fork();
  if (pid == 0) {
    alarm(5);
    setenv("NBT_FAKE_KD_HANG", phase, 1);
    KdDeadline deadline;
    if (!deadline.start(NULL, NULL, 7)) _exit(90);
    c.deadline = &deadline;
    c.open_ms = c.call_ms = 300;
    KdPixels screen;
    char why[160];
    uint32_t pixel = 0;
    if (!screen.open(c, why, sizeof(why), dir)) _exit(91);
    (void)screen.present(&pixel, kd::kXrgb8888, 1, 1, 4, why, sizeof(why));
    _exit(92);
  }
  int status = 0;
  CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
        WEXITSTATUS(status) == 7);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  char path[512];
  snprintf(path, sizeof(path), "%s/libKD.so", argv[1]);
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    fprintf(stderr, "%s\n", dlerror());
    return 2;
  }
  auto pixel = reinterpret_cast<unsigned (*)(int, int)>(dlsym(lib, "fake_kd_pixel"));
  auto live = reinterpret_cast<int (*)()>(dlsym(lib, "fake_kd_live"));
  auto swaps = reinterpret_cast<int (*)()>(dlsym(lib, "fake_kd_swaps"));
  auto draws = reinterpret_cast<int (*)()>(dlsym(lib, "fake_gl_draws"));
  auto view = reinterpret_cast<int (*)(int, int, int, int)>(dlsym(lib, "fake_gl_viewport"));
  if (!pixel || !live || !swaps || !draws || !view) return 2;
  char dir[] = "/tmp/sdk-kd-pixels-XXXXXX";
  if (!mkdtemp(dir)) return 2;
  char vert[128], frag[128], trace[128];
  snprintf(vert, sizeof(vert), "%s/ContentShader_vertex.shd", dir);
  snprintf(frag, sizeof(frag), "%s/ContentShader_fragment.shd", dir);
  snprintf(trace, sizeof(trace), "%s/calls", dir);
  char why[160] = "", what[80];
  KdWindowConfig c = {kd::wal_id(1291), argv[1], dir, NULL, 0, 0, 0};
  KdPixels screen;
  const uint32_t red = 0x11ff0000;
  // A working lock path needs no shaders. Other failures must not switch modes.
  CHECK(screen.open(c, why, sizeof(why), dir));
  CHECK(screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  CHECK(pixel(640, 240) == 0xf800 && draws() == 0);
  setenv("NBT_FAKE_KD_FAIL", "lock", 1);
  CHECK(!screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  screen.close();
  setenv("NBT_FAKE_KD_FAIL", "surface", 1);
  CHECK(!screen.open(c, why, sizeof(why), dir) && strstr(why, "surface"));
  CHECK(live() == 0);
  unsetenv("NBT_FAKE_KD_FAIL");

  // L15184A has only a lockable config without a client API. Never realize it.
  setenv("NBT_FAKE_KD_L15184A", "1", 1);
  setenv("NBT_FAKE_KD_LOG", trace, 1);
  CHECK(!screen.open(c, why, sizeof(why), dir) && live() == 0);
  fixture(vert, "vertex");
  CHECK(!screen.open(c, why, sizeof(why), dir) && live() == 0);
  fixture(frag, "fragment");
  for (const char* fail : {"shader", "link"}) {
    setenv("NBT_FAKE_KD_FAIL", fail, 1);
    CHECK(!screen.open(c, why, sizeof(why), dir) && live() == 0);
  }
  unsetenv("NBT_FAKE_KD_FAIL");
  // An explicit config request must never silently choose a different config.
  c.config_id = 1;
  CHECK(!screen.open(c, why, sizeof(why), dir) && live() == 0);
  c.config_id = 0;
  CHECK(screen.open(c, why, sizeof(why), dir) && screen.uses_gles() && !*why);
  screen.describe(what, sizeof(what));
  CHECK(strstr(what, "GLES config 2") && screen.width() == 1280 && screen.height() == 480);
  int before = swaps();
  // Full-width menu, opaque despite the unused X byte, padded rows.
  static uint32_t menu[480][1281];
  menu[0][0] = 0xa0123456;
  menu[479][1279] = 0x00abcdef;
  CHECK(screen.present(menu, kd::kXrgb8888, 1280, 480, sizeof(menu[0]), why, sizeof(why)));
  CHECK(view(0, 0, 1280, 480) && swaps() == before + 1);
  CHECK(pixel(0, 0) == 0xff563412 && pixel(1279, 479) == 0xffefcdab);
  // A failed resize must not make the last valid size reuse a tiny buffer.
  setenv("NBT_FAKE_KD_FAIL", "texture", 1);
  CHECK(!screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  unsetenv("NBT_FAKE_KD_FAIL");
  CHECK(screen.present(menu, kd::kXrgb8888, 1280, 480, sizeof(menu[0]), why, sizeof(why)));
  CHECK(pixel(1279, 479) == 0xffefcdab && swaps() == before + 2);
  // A spare row belongs at the bottom as on the lock path. GL counts from below.
  CHECK(screen.present(menu, kd::kXrgb8888, 257, 241, sizeof(menu[0]), why, sizeof(why)));
  CHECK(view(511, 120, 257, 241));
  // Odd width and pitch, RGB565 primaries. Whole scale 240, centred.
  const unsigned char tiny[] = {0, 248, 224, 7, 31, 0, 42, 16, 132, 0, 0, 255, 255};
  CHECK(screen.present(tiny, kd::kRgb565, 3, 2, 7, why, sizeof(why)));
  CHECK(view(280, 0, 720, 480) && swaps() == before + 4 && draws() >= 4);
  CHECK(pixel(0, 0) == 0xff0000ff && pixel(1, 0) == 0xff00ff00 && pixel(2, 0) == 0xffff0000);
  CHECK(pixel(0, 1) == 0xff838183 && pixel(1, 1) == 0xff000000 && pixel(2, 1) == 0xffffffff);
  before = swaps();
  CHECK(!screen.present(NULL, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  CHECK(!screen.present(menu, kd::kXrgb8888, 1281, 480, 5124, why, sizeof(why)));
  CHECK(!screen.present(menu, kd::kXrgb8888, 1, 0, 4, why, sizeof(why)));
  CHECK(!screen.present(menu, kd::kXrgb8888, 2, 1, 7, why, sizeof(why)));
  CHECK(!screen.present(menu, kd::kXrgb8888, 1, 2, SIZE_MAX, why, sizeof(why)));
  for (const char* fail : {"texture", "upload", "draw", "swap"}) {
    setenv("NBT_FAKE_KD_FAIL", fail, 1);
    CHECK(!screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  }
  CHECK(swaps() == before);
  unsetenv("NBT_FAKE_KD_FAIL");
  CHECK(screen.open(c, why, sizeof(why), dir));
  CHECK(screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  CHECK(swaps() == before + 1 && pixel(0, 0) == 0xff0000ff);
  screen.close();
  CHECK(!screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  CHECK(live() == 0);
  {
    KdPixels temporary;
    CHECK(temporary.open(c, why, sizeof(why), dir));
  }
  CHECK(live() == 0);
  unsetenv("NBT_FAKE_KD_LOG");
  FILE* calls = fopen(trace, "r");
  bool unsafe = false, caption = false;
  if (calls) {
    char line[128];
    while (fgets(line, sizeof(line), calls)) {
      if (strstr(line, "window config 1") || strstr(line, "ERROR")) unsafe = true;
      if (strstr(line, "kdSetWindowPropertycv 69 4753")) caption = true;
    }
    fclose(calls);
  }
  CHECK(caption && !unsafe);
  stuck(c, dir, "shader");
  stuck(c, dir, "draw");
  unlink(trace);
  unlink(vert);
  unlink(frag);
  rmdir(dir);
  printf("kd-pixels: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}

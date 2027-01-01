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
#include "video_kd_rgba.hpp"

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

// An emulator at full speed and 5 pictures a second (NBTFoundry/manager#21): the log says which step.
void times() {
  nbt::app::KdTimes t;
  char line[200] = "";
  int lines = 0;
  for (uint64_t i = 0; i < 60; ++i) {  // 175 ms each, one of them 294
    const uint64_t from = 5000000 + i * 175000, more = i == 30 ? 119000 : 0;
    const uint64_t at[] = {from, from + 5000, from + 125000 + more, from + 126000 + more, from + 175000 + more};
    lines += t.add(at, line, sizeof(line));
  }
  CHECK(lines == 1);
  CHECK(!strcmp(line,
                "58 pictures in 10 s, 177 ms each: converting 5, uploading 122, drawing 1, "
                "swapping 49; slowest 294 ms (5, 239, 1, 49)"));
  nbt::app::KdTimes fast;  // 60 a second, waiting for its turn in the swap: nothing to say
  for (uint64_t i = 0; i < 2000; ++i) {
    const uint64_t at[] = {i * 16667, i * 16667 + 2000, i * 16667 + 4000, i * 16667 + 4100, i * 16667 + 16600};
    CHECK(!fast.add(at, line, sizeof(line)));
  }
}

// Every width, start and row length, against the lock path's own conversion.
void rgba() {
  static unsigned char in[3 * 200 + 16];
  static uint32_t out[3 * 41 + 5], want[3 * 41];
  unsigned seed = 1;
  for (unsigned char& c : in) c = static_cast<unsigned char>((seed = seed * 1103515245u + 12345u) >> 16);
  const kd::Bitmap whole = {reinterpret_cast<unsigned char*>(want), 0, 4, {0, 8, 16, 24}, {8, 8, 8, 8}};
  bool same = true;
  for (kd::Source source : {kd::kXrgb8888, kd::kRgb565}) {
    for (int w = 1; w <= 41; ++w) {
      for (size_t at = 0; at < 16; ++at) {
        for (size_t pitch : {static_cast<size_t>(w) * 4, static_cast<size_t>(w) * 4 + 3}) {
          kd::Bitmap bitmap = whole;
          bitmap.pitch = w * 4;
          kd::blit(bitmap, w, 3, in + at, source, w, 3, pitch, 1, 0, 0);
          memset(out, 0x5a, sizeof(out));
          nbt::app::to_rgba(out + at % 4, in + at, source, w, 3, pitch);
          same = same && !memcmp(out + at % 4, want, static_cast<size_t>(w) * 12) &&
                 out[at % 4 + static_cast<size_t>(w) * 3] == 0x5a5a5a5au;
        }
      }
    }
  }
  CHECK(same);
  // All 65536 colours of an RGB565 picture.
  static uint16_t colours[65536];
  static uint32_t got[65536], all[65536];
  for (unsigned i = 0; i < 65536; ++i) colours[i] = static_cast<uint16_t>(i);
  const kd::Bitmap bitmap = {reinterpret_cast<unsigned char*>(all), 256 * 4, 4, {0, 8, 16, 24}, {8, 8, 8, 8}};
  kd::blit(bitmap, 256, 256, colours, kd::kRgb565, 256, 256, 512, 1, 0, 0);
  nbt::app::to_rgba(got, colours, kd::kRgb565, 256, 256, 512);
  CHECK(!memcmp(got, all, sizeof(all)));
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
  auto uploads565 = reinterpret_cast<int (*)()>(dlsym(lib, "fake_gl_uploads565"));
  if (!uploads565 || !pixel || !live || !swaps || !draws || !view) return 2;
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
  times();
  rgba();
  screen.report_every(300);  // a slow unit, as the presenter itself sees it
  setenv("NBT_FAKE_GL_SLOW_UPLOAD_MS", "40", 1);
  unsigned uploading = 0;
  for (int i = 0; i < 12 && !*screen.late(); ++i) {
    CHECK(screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)));
  }
  CHECK(sscanf(screen.late(), "%*u pictures in %*u s, %*u ms each: converting %*u, uploading %u",
               &uploading) == 1 && uploading >= 40);
  CHECK(strstr(screen.late(), "; 1x1 XRGB8888, 4 bytes a row"));
  unsetenv("NBT_FAKE_GL_SLOW_UPLOAD_MS");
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
  CHECK(uploads565() == 1);
  // The same where the unit refuses such a texture: converted.
  before = uploads565();
  setenv("NBT_FAKE_KD_FAIL", "565", 1);
  CHECK(screen.present(&red, kd::kXrgb8888, 1, 1, 4, why, sizeof(why)) && pixel(0, 0) == 0xff0000ff);
  CHECK(screen.present(tiny, kd::kRgb565, 3, 2, 7, why, sizeof(why)));
  unsetenv("NBT_FAKE_KD_FAIL");
  CHECK(pixel(0, 0) == 0xff0000ff && pixel(1, 0) == 0xff00ff00 && pixel(2, 0) == 0xffff0000);
  CHECK(pixel(0, 1) == 0xff838183 && pixel(1, 1) == 0xff000000 && pixel(2, 1) == 0xffffffff);
  CHECK(uploads565() == before);
  // A game's picture, its rows already as GLES wants them; then one of the other kind, same size.
  static uint16_t game[224][256];
  game[0][0] = 0xf800;
  game[223][255] = 0x001f;
  CHECK(screen.present(game, kd::kRgb565, 256, 224, sizeof(game[0]), why, sizeof(why)));
  CHECK(uploads565() == before + 1 && pixel(0, 0) == 0xff0000ff && pixel(255, 223) == 0xffff0000);
  CHECK(screen.present(menu, kd::kXrgb8888, 256, 224, sizeof(menu[0]), why, sizeof(why)));
  CHECK(uploads565() == before + 1 && pixel(0, 0) == 0xff563412);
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

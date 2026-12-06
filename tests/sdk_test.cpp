// SPDX-License-Identifier: MPL-2.0
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/audio_a2i.hpp"
#include "nbt/app/audio_mix.hpp"
#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/audio_mixer.hpp"
#include "nbt/app/audio_route.hpp"
#include "nbt/app/back_gesture.hpp"
#include "nbt/app/bridge.hpp"
#include "nbt/app/child.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/completion.hpp"
#include "nbt/app/input_mixer.hpp"
#include "nbt/app/car_data.hpp"
#include "nbt/app/companion.hpp"
#include "nbt/app/diag.hpp"
#include "nbt/diag_wire.h"
#include "nbt/someip_wire.h"
#include "nbt/dsi_wire.h"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/parse.hpp"
#include "nbt/app/payload.h"
#include "nbt/app/settings.hpp"
#include "nbt/app/someip.hpp"
#include "nbt/app/dsi.hpp"
#include "nbt/app/version.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"
#include "nbt/gamepad/input.hpp"
#include "nbt/gles2/gles2_compat.h"
#include "nbt/gles2/gles2_matrix.h"
#include "../src/audio_voice.hpp"

using namespace nbt::app;

namespace {

int g_tests_run = 0;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

bool nearf(float a, float b, float eps = 1e-4f) {
  return fabsf(a - b) <= eps;
}

struct Recorded : public InputSink {
  InputAction items[64];
  int count;
  Recorded() : count(0) {}
  void clear() { count = 0; }
  void on_action(const InputAction& action) {
    if (count < 64) items[count++] = action;
  }
};

void make_temp_dir(char* path, size_t size, const char* name) {
  snprintf(path, size, "/tmp/nbt-sdk-%s-XXXXXX", name);
  CHECK(mkdtemp(path) != NULL);
}

void write_file(const char* path, const char* text, mode_t mode) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
  CHECK(fd >= 0);
  const size_t len = strlen(text);
  CHECK(write(fd, text, len) == static_cast<ssize_t>(len));
  CHECK(fchmod(fd, mode) == 0);
  CHECK(close(fd) == 0);
}

bool file_contains(const char* path, const char* text) {
  char buf[1024];
  FILE* in = fopen(path, "r");
  if (!in) return false;
  const size_t n = fread(buf, 1, sizeof(buf) - 1, in);
  fclose(in);
  buf[n] = '\0';
  return strstr(buf, text) != NULL;
}

void test_gles2_matrix_and_batch() {
  gles2_mat_reset();
  const float* m = gles2_mat_top(NBT_GL_MODELVIEW);
  CHECK(nearf(m[0], 1.0f) && nearf(m[5], 1.0f) && nearf(m[10], 1.0f) && nearf(m[15], 1.0f));

  gles2_mat_mode(NBT_GL_MODELVIEW);
  gles2_mat_push();
  gles2_mat_translate(10.0f, -5.0f, 2.0f);
  gles2_mat_scale(2.0f, 3.0f, 4.0f);
  m = gles2_mat_top(NBT_GL_MODELVIEW);
  CHECK(nearf(m[0], 2.0f) && nearf(m[5], 3.0f) && nearf(m[10], 4.0f));
  CHECK(nearf(m[12], 10.0f) && nearf(m[13], -5.0f) && nearf(m[14], 2.0f));
  gles2_mat_pop();
  m = gles2_mat_top(NBT_GL_MODELVIEW);
  CHECK(nearf(m[12], 0.0f) && nearf(m[0], 1.0f));

  /* Underflow and overflow are clamped safely. */
  gles2_mat_pop();
  gles2_mat_mode(NBT_GL_PROJECTION);
  for (int i = 0; i < 64; i++) gles2_mat_push();
  gles2_mat_reset();

  gles2_mat_mode(NBT_GL_PROJECTION);
  gles2_mat_load_identity();
  gles2_mat_ortho(0.0f, 320.0f, 200.0f, 0.0f, -1.0f, 1.0f);
  m = gles2_mat_top(NBT_GL_PROJECTION);
  CHECK(nearf(m[0], 2.0f / 320.0f));
  CHECK(nearf(m[5], -2.0f / 200.0f));
  CHECK(nearf(m[12], -1.0f));
  CHECK(nearf(m[13], 1.0f));

  float mvp[16];
  gles2_mat_mvp(mvp);
  CHECK(nearf(mvp[0], 2.0f / 320.0f) && nearf(mvp[12], -1.0f));

  /* Quad index fan expansion */
  unsigned short idx[16];
  CHECK(gles2_expand_quad_indices(0, idx, 16) == 0);
  CHECK(gles2_expand_quad_indices(3, idx, 16) == 0);
  CHECK(gles2_expand_quad_indices(4, idx, 16) == 6);
  CHECK(idx[0] == 0 && idx[1] == 1 && idx[2] == 2 && idx[3] == 0 && idx[4] == 2 && idx[5] == 3);
  CHECK(gles2_expand_quad_indices(8, idx, 16) == 12);
  CHECK(idx[6] == 4 && idx[11] == 7);
  CHECK(gles2_expand_quad_indices(8, idx, 8) == 0);
  g_tests_run++;
}

void test_readers() {
  /* Gamepad wire (24 bytes) and axis scaling. */
  uint8_t bytes[NBT_GAMEPAD_WIRE_SIZE + 1];
  nbt_gamepad_wire_state st;
  memset(&st, 0, sizeof(st));
  st.connected = 1;
  st.lx = -32768;
  CHECK(nbt_gamepad_wire_encode(&st, bytes, sizeof(bytes)) == 24);
  nbt_gamepad_wire_state back;
  CHECK(!nbt_gamepad_wire_decode(bytes, 24, &back) && back.lx == -32768);
  CHECK(nbt_gamepad_wire_decode(bytes, 23, &back) < 0);
  CHECK(nbt_gamepad_wire_decode(bytes, 25, &back) < 0);
  CHECK(nbt_gamepad_axis(6553, 6553) == 0);
  CHECK(nbt_gamepad_axis(-32768, 6553) == -32767);
  CHECK(nbt_gamepad_axis(32767, 6553) == 32767);

  /* Controller wire (16 bytes) and the reader: keys count once all were seen
   * up; a lost link releases them. */
  nbt_controller_wire_state cs;
  memset(&cs, 0, sizeof(cs));
  cs.sequence = 1;
  cs.connected = 1;
  uint8_t cbytes[NBT_CONTROLLER_WIRE_SIZE];
  CHECK(nbt_controller_wire_encode(&cs, cbytes, sizeof(cbytes)) == NBT_CONTROLLER_WIRE_SIZE);
  nbt::controller::Input input;
  nbt::controller::Event ev;
  CHECK(input.feed(cbytes, sizeof(cbytes), &ev) && !ev.pressed && !ev.released);
  cs.sequence = 2;
  cs.keys = NBT_CONTROLLER_BACK;
  cs.rotation = -2;
  CHECK(nbt_controller_wire_encode(&cs, cbytes, sizeof(cbytes)) == NBT_CONTROLLER_WIRE_SIZE);
  CHECK(input.feed(cbytes, sizeof(cbytes), &ev) && ev.pressed == NBT_CONTROLLER_BACK);
  CHECK(ev.rotation == -2);
  CHECK(!input.feed(cbytes, sizeof(cbytes) - 1, &ev));
  cs.sequence = 3;
  cs.keys = 0;
  cs.connected = 0;
  CHECK(nbt_controller_wire_encode(&cs, cbytes, sizeof(cbytes)) == NBT_CONTROLLER_WIRE_SIZE);
  CHECK(input.feed(cbytes, sizeof(cbytes), &ev) && ev.released == NBT_CONTROLLER_BACK);
  g_tests_run++;
}

void test_input_mixer() {
  Recorded rec;
  InputMixer mixer;
  mixer.set_sink(&rec);
  const InputAction down = {InputAction::kKeyDown, 42};
  const InputAction up = {InputAction::kKeyUp, 42};
  mixer.action(0, down);
  mixer.action(1, down);
  CHECK(rec.count == 1);
  mixer.action(1, up); /* source 0 still holds it */
  CHECK(rec.count == 1);
  mixer.release(0);
  CHECK(rec.count == 2 && rec.items[1].type == InputAction::kKeyUp && rec.items[1].value == 42);
  const InputAction app = {InputAction::kAppAction + 3, 7};
  mixer.action(2, app);
  CHECK(rec.count == 3 && rec.items[2].type == InputAction::kAppAction + 3);
  /* Out of range sources and keys are ignored. */
  mixer.action(InputMixer::kMaxSources, down);
  const InputAction bad = {InputAction::kKeyDown, InputMixer::kMaxKeys};
  mixer.action(0, bad);
  CHECK(rec.count == 3);
  mixer.action(3, down);
  mixer.release_all();
  CHECK(rec.count == 5 && rec.items[4].type == InputAction::kKeyUp);
  g_tests_run++;
}

void test_back_gesture() {
  BackGesture g;
  /* Default timings: tap, then a second tap within 350 ms is a double tap. */
  CHECK(g.update(true, 950) == BackGesture::kNone && g.held());
  CHECK(g.update(false, 990) == BackGesture::kTap);
  CHECK(g.update(true, 1050) == BackGesture::kNone);
  CHECK(g.update(false, 1090) == BackGesture::kDoubleTap);
  /* A third tap starts over. */
  CHECK(g.update(true, 1200) == BackGesture::kNone);
  CHECK(g.update(false, 1250) == BackGesture::kTap);
  /* Hold at 600 ms, long hold at 1400 ms, each once; no tap on release. */
  CHECK(g.update(true, 2000) == BackGesture::kNone);
  CHECK(g.poll(2599) == BackGesture::kNone);
  CHECK(g.poll(2650) == BackGesture::kHold);
  CHECK(g.poll(3300) == BackGesture::kNone);
  CHECK(g.poll(3450) == BackGesture::kLongHold);
  CHECK(g.poll(3500) == BackGesture::kNone);
  CHECK(g.update(false, 3500) == BackGesture::kNone);
  /* A release after 400 ms without a hold is nothing. */
  CHECK(g.update(true, 4000) == BackGesture::kNone);
  CHECK(g.update(false, 4450) == BackGesture::kNone);
  /* Without double taps (e.g. in a menu) every short release is a tap. */
  CHECK(g.update(true, 5000) == BackGesture::kNone);
  CHECK(g.update(false, 5050, false) == BackGesture::kTap);
  CHECK(g.update(true, 5100) == BackGesture::kNone);
  CHECK(g.update(false, 5150, false) == BackGesture::kTap);

  /* Custom timings, long hold off. */
  BackGestureConfig cfg;
  back_gesture_defaults(&cfg);
  CHECK(cfg.tap_max_ms == 400 && cfg.double_tap_ms == 350 && cfg.hold_ms == 600 &&
        cfg.long_hold_ms == 1400);
  cfg.tap_max_ms = 100;
  cfg.hold_ms = 200;
  cfg.long_hold_ms = 0;
  BackGesture c;
  c.configure(cfg);
  CHECK(c.update(true, 0) == BackGesture::kNone);
  CHECK(c.update(false, 150) == BackGesture::kNone);
  CHECK(c.update(true, 1000) == BackGesture::kNone);
  CHECK(c.poll(1200) == BackGesture::kHold);
  CHECK(c.poll(9000) == BackGesture::kNone);
  c.reset();
  CHECK(!c.held());
  g_tests_run++;
}

void test_parse_and_bridge() {
  int v = 0;
  CHECK(parse_int("42", 3, &v) && v == 42);
  CHECK(!parse_int("2", 3, &v) && !parse_int("4x", 0, &v) && !parse_int("", 0, &v));
  CHECK(!parse_int(NULL, 0, &v) && !parse_int("99999999999", 0, &v));
  CHECK(parse_int_range("4", 0, 4, &v) && v == 4 && !parse_int_range("5", 0, 4, &v));
  bool b = false;
  CHECK(parse_bool("on", &b) && b && parse_bool("off", &b) && !b);
  CHECK(parse_bool("yes", &b) && b && parse_bool("0", &b) && !b);
  CHECK(!parse_bool("maybe", &b) && !parse_bool(NULL, &b));

  CHECK(bridge_cap_has("show,status,gamepad", "gamepad"));
  CHECK(bridge_cap_has("show", "show") && !bridge_cap_has("showx", "show"));
  CHECK(!bridge_cap_has("show,status", "stat") && !bridge_cap_has(NULL, "show"));
  CHECK(!bridge_cap_has("show", NULL) && !bridge_cap_has("", "show"));

  char clean[kBridgeStatusMax + 1];
  CHECK(bridge_status_sanitize("E1M1\tH:100%", clean) == 11 && !strcmp(clean, "E1M1 H:100%"));
  CHECK(bridge_status_sanitize("0123456789012345678901234567", clean) == 24);
  CHECK(bridge_status_sanitize(NULL, clean) == 0 && clean[0] == '\0');
  char line[64];
  CHECK(bridge_status_format(12, "Menu", line, sizeof(line)) == 8 && !strcmp(line, "12 Menu\n"));
  CHECK(bridge_status_format(1, "", line, sizeof(line)) < 0);
  CHECK(bridge_status_format(1, "bad\n", line, sizeof(line)) < 0);
  CHECK(bridge_status_format(1, "0123456789012345678901234", line, sizeof(line)) < 0);
  CHECK(bridge_status_format(123456789, "x", line, 4) < 0);

  int sockets[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, sockets) == 0);
  char fd[24];
  snprintf(fd, sizeof(fd), "%d", sockets[1]);
  CHECK(datagram_input_fd(fd, sockets, 1) == sockets[1]);
  CHECK(fcntl(sockets[1], F_GETFL) & O_NONBLOCK);
  CHECK(datagram_input_fd(fd, sockets, 2) == -1);
  CHECK(datagram_input_fd("invalid", sockets, 2) == -1);
  int pipes[2];
  CHECK(pipe(pipes) == 0);
  snprintf(fd, sizeof(fd), "%d", pipes[0]);
  CHECK(datagram_input_fd(fd, NULL, 0) == -1); /* not a datagram socket */
  close(pipes[0]);
  close(pipes[1]);
  close(sockets[0]);
  close(sockets[1]);
  g_tests_run++;
}

void test_settings() {
  CHECK(setting_key_valid("turn_sens") && !setting_key_valid("Turn") && !setting_key_valid("1a"));
  CHECK(!setting_key_valid("a23456789012345678") && !setting_key_valid(""));
  CHECK(setting_value_valid("medium") && setting_value_valid("x-1") && !setting_value_valid("on!"));
  CHECK(!setting_value_valid("1234567890123") && !setting_value_valid(""));

  Settings s;
  CHECK(s.count() == 0 && s.get("sound") == NULL && !strcmp(s.get("sound", "on"), "on"));
  CHECK(s.set("sound", "on") && s.set("sound", "off") && s.count() == 1);
  CHECK(!strcmp(s.get("sound"), "off") && !s.set("BAD", "x") && !s.set("ok", "BAD"));

  /* The manager's format: header, terminated lines, all or nothing, last wins. */
  const char good[] = "NBTVALUES1\nturn_sens=high\nsound=on\nturn_sens=low\n";
  CHECK(s.parse_values(good, sizeof(good) - 1));
  CHECK(!strcmp(s.get("turn_sens"), "low") && !strcmp(s.get("sound"), "on") && s.count() == 2);
  const char* bad[] = {
      "NBTVALUES2\nsound=on\n",   "NBTVALUES1\nsound=on",   "NBTVALUES1\nsound\n",
      "NBTVALUES1\nSound=on\n",   "NBTVALUES1\nsound=ON\n", "NBTVALUES1\nsound=\n",
      "NBTVALUES1\nx=1\nbad=!\n", "NBTVALUES1\n=on\n",
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    Settings copy = s;
    CHECK(!copy.parse_values(bad[i], strlen(bad[i])));
    CHECK(copy.equals(s));
  }
  CHECK(s.parse_values("NBTVALUES1\n", 11) && s.count() == 2);
  const char with_nul[] = "NBTVALUES1\nsound=on\0\n";
  CHECK(!s.parse_values(with_nul, sizeof(with_nul) - 1));

  /* Capacity: kSettingsMax distinct keys. */
  Settings full;
  char key[16];
  for (unsigned i = 0; i < kSettingsMax; ++i) {
    snprintf(key, sizeof(key), "k%u", i);
    CHECK(full.set(key, "v"));
  }
  CHECK(!full.set("extra", "v") && full.set("k0", "w"));

  /* equals ignores order; merge overlays. */
  Settings a, b;
  CHECK(a.set("x", "1") && a.set("y", "2") && b.set("y", "2") && b.set("x", "1"));
  CHECK(a.equals(b));
  CHECK(b.set("x", "3") && !a.equals(b));
  a.merge(b);
  CHECK(!strcmp(a.get("x"), "3") && a.count() == 2);

  /* Environment: NBT_SETTING_<KEY>, lower-cased; invalid entries skipped. */
  setenv("NBT_SETTING_TURN_SENS", "high", 1);
  setenv("NBT_SETTING_BAD", "NOT VALID", 1);
  setenv("NBT_SETTINGS_FILE", "/nonexistent", 1);
  Settings env;
  CHECK(settings_load_env(&env) >= 1);
  CHECK(!strcmp(env.get("turn_sens"), "high") && env.get("bad") == NULL);
  CHECK(env.get("s_file") == NULL);
  unsetenv("NBT_SETTING_TURN_SENS");
  unsetenv("NBT_SETTING_BAD");
  unsetenv("NBT_SETTINGS_FILE");

  /* Files: private regular files only. */
  char dir[64];
  make_temp_dir(dir, sizeof(dir), "settings");
  char path[128], link_path[128], hard_path[128], fifo_path[128];
  snprintf(path, sizeof(path), "%s/settings", dir);
  snprintf(link_path, sizeof(link_path), "%s/link", dir);
  snprintf(hard_path, sizeof(hard_path), "%s/hard", dir);
  snprintf(fifo_path, sizeof(fifo_path), "%s/fifo", dir);
  const char* why = NULL;
  Settings f;
  CHECK(!settings_read_file(path, &f, &why) && why != NULL); /* missing */
  write_file(path, "NBTVALUES1\nsound=off\nbrightness=3\n", 0600);
  CHECK(settings_read_file(path, &f, &why) && why == NULL);
  CHECK(!strcmp(f.get("sound"), "off") && !strcmp(f.get("brightness"), "3"));
  CHECK(symlink(path, link_path) == 0);
  Settings g;
  CHECK(!settings_read_file(link_path, &g, &why) && g.count() == 0);
  CHECK(chmod(path, 0644) == 0);
  CHECK(!settings_read_file(path, &g, &why) && !strcmp(why, "unsafe settings file"));
  CHECK(chmod(path, 0600) == 0);
  CHECK(link(path, hard_path) == 0);
  CHECK(!settings_read_file(path, &g, &why) && !strcmp(why, "unsafe settings file"));
  CHECK(unlink(hard_path) == 0);
  CHECK(mkfifo(fifo_path, 0600) == 0);
  CHECK(!settings_read_file(fifo_path, &g, &why));
  write_file(path, "NBTVALUES1\nsound\n", 0600);
  CHECK(!settings_read_file(path, &g, &why) && !strcmp(why, "malformed settings file"));
  /* The manager's limit: the file must be shorter than 372 bytes. */
  char big[kSettingsFileMax + 1];
  memset(big, 0, sizeof(big));
  strcpy(big, "NBTVALUES1\n");
  size_t used = strlen(big);
  while (used + 16 < kSettingsFileMax) {
    used += static_cast<size_t>(snprintf(big + used, sizeof(big) - used, "k%02u=abcdefghij\n",
                                         static_cast<unsigned>(used % 97)));
  }
  while (used < kSettingsFileMax - 1) big[used++] = '\n';
  big[used] = '\0';
  write_file(path, big, 0600); /* 371 bytes: read, but blank lines are malformed */
  CHECK(!settings_read_file(path, &g, &why) && !strcmp(why, "malformed settings file"));
  big[used++] = '\n';
  big[used] = '\0';
  write_file(path, big, 0600); /* 372 bytes: too long */
  CHECK(!settings_read_file(path, &g, &why) &&
        !strcmp(why, "settings file unreadable or oversized"));
  CHECK(!settings_read_file(NULL, &g, &why));
  unlink(path);
  unlink(link_path);
  unlink(fifo_path);
  rmdir(dir);
  g_tests_run++;
}

void test_lifecycle() {
  char name[] = "app";
  char ready_flag[] = "--ready-fd";
  char lease_flag[] = "--lease-fd";

  /* Usage errors: an unpaired, repeated or malformed descriptor. */
  {
    char three[] = "3";
    char* argv[] = {name, ready_flag, three, NULL};
    Lifecycle lc;
    CHECK(lc.init(3, argv) == 2);
  }
  {
    char seven[] = "7";
    char* argv[] = {name, ready_flag, seven, lease_flag, seven, NULL};
    Lifecycle lc;
    CHECK(lc.init(5, argv) == 2);
  }
  {
    char bad[] = "x";
    char seven[] = "7";
    char* argv[] = {name, ready_flag, bad, lease_flag, seven, NULL};
    Lifecycle lc;
    CHECK(lc.init(5, argv) == 2);
  }
  CHECK(Lifecycle::is_bridge_arg("--ready-fd") && Lifecycle::is_bridge_arg("--lease-fd"));
  CHECK(!Lifecycle::is_bridge_arg("-iwad") && !Lifecycle::is_bridge_arg(NULL));

  /* A user launch without bridge descriptors; a bad NBT_SURFACE is an error. */
  char* argv[] = {name, NULL};
  setenv("NBT_SURFACE", "0", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 1);
  }
  setenv("NBT_SURFACE", "12", 1);

  /* User mode: status, controller and gamepad descriptors; check mode: none. */
  char dir[64];
  make_temp_dir(dir, sizeof(dir), "lifecycle");
  char status_path[128];
  snprintf(status_path, sizeof(status_path), "%s/status", dir);
  int ready[2], controller[2], gamepad[2], touch[2], mic[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, touch) == 0);
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, mic) == 0);
  CHECK(pipe(ready) == 0);
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, controller) == 0);
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, gamepad) == 0);
  char lease_path[128];
  snprintf(lease_path, sizeof(lease_path), "%s/lease", dir);
  const int lease = open(lease_path, O_RDWR | O_CREAT, 0600);
  const int status = open(status_path, O_RDWR | O_CREAT, 0600);
  CHECK(lease >= 0 && status >= 0);
  char ready_text[16], lease_text[16], status_text[16], controller_text[16], gamepad_text[16];
  snprintf(ready_text, sizeof(ready_text), "%d", ready[1]);
  snprintf(lease_text, sizeof(lease_text), "%d", lease);
  snprintf(status_text, sizeof(status_text), "%d", status);
  snprintf(controller_text, sizeof(controller_text), "%d", controller[1]);
  snprintf(gamepad_text, sizeof(gamepad_text), "%d", gamepad[1]);
  char touch_text[16];
  snprintf(touch_text, sizeof(touch_text), "%d", touch[1]);
  setenv("NBT_TOUCH_FD", touch_text, 1);
  char mic_text[16];
  snprintf(mic_text, sizeof(mic_text), "%d", mic[1]);
  setenv("NBT_MIC_FD", mic_text, 1);
  char* full_argv[] = {name, ready_flag, ready_text, lease_flag, lease_text, NULL};
  setenv("NBT_BRIDGE_CAPS", "show,status,controller,gamepad,live-settings,touch,mic", 1);
  setenv("NBT_STATUS_FD", status_text, 1);
  setenv("NBT_CONTROLLER_FD", controller_text, 1);
  setenv("NBT_GAMEPAD_FD", gamepad_text, 1);
  setenv("NBT_DATA_DIR", dir, 1);

  setenv("NBT_LAUNCH", "check", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(5, full_argv) == 0 && lc.is_check_mode() && !lc.is_user_mode());
    CHECK(lc.status_fd() == -1 && lc.controller_fd() == -1 && lc.gamepad_fd() == -1 &&
          lc.touch_fd() == -1 && lc.mic_fd() == -1);
    CHECK(!lc.can_show() && lc.surface_id() == 0);
    lc.close_fds();
  }
  /* The check launch closed ready and lease: new ones for the user launch. */
  CHECK(pipe(ready) == 0);
  const int lease2 = open(lease_path, O_RDWR);
  CHECK(lease2 >= 0);
  snprintf(ready_text, sizeof(ready_text), "%d", ready[1]);
  snprintf(lease_text, sizeof(lease_text), "%d", lease2);

  /* A controller descriptor equal to another bridge descriptor is refused. */
  setenv("NBT_LAUNCH", "user", 1);
  setenv("NBT_CONTROLLER_FD", ready_text, 1);
  char settings_path[128];
  snprintf(settings_path, sizeof(settings_path), "%s/settings", dir);
  write_file(settings_path, "NBTVALUES1\nsound=off\n", 0600);
  setenv("NBT_SETTINGS_FILE", settings_path, 1);
  setenv("NBT_SETTING_SOUND", "on", 1);
  setenv("NBT_SETTING_BRIGHTNESS", "2", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(5, full_argv) == 0 && lc.is_user_mode() && lc.can_show());
    CHECK(lc.surface_id() == 12 && lc.status_fd() == status && lc.controller_fd() == -1);
    CHECK(lc.touch_fd() == touch[1] && lc.mic_fd() == mic[1]);
    CHECK(lc.gamepad_fd() == gamepad[1] && lc.has_cap("live-settings") && !lc.has_cap("most"));
    CHECK(!strcmp(lc.data_dir(), dir));
    unsetenv("NBT_LANGUAGE");
    CHECK(!strcmp(lc.language(), "en"));
    const char* languages[] = {"en", "fr", "de", "it", "es", "zh", "ja"};
    for (unsigned i = 0; i < sizeof(languages) / sizeof(languages[0]); ++i) {
      setenv("NBT_LANGUAGE", languages[i], 1);
      CHECK(!strcmp(lc.language(), languages[i]));
    }
    setenv("NBT_LANGUAGE", "auto", 1);
    CHECK(!strcmp(lc.language(), "en"));
    setenv("NBT_LANGUAGE", "../../fr", 1);
    CHECK(!strcmp(lc.language(), "en"));
    unsetenv("NBT_LANGUAGE");
    /* The file overlays the environment. */
    CHECK(!strcmp(lc.settings().get("sound"), "off") &&
          !strcmp(lc.settings().get("brightness"), "2"));
    CHECK(lc.settings_generation() == 0);

    /* tick: heartbeat and status at most once a second; settings reload. */
    bool changed = true;
    lc.tick(5000, "Main\tMenu", &changed);
    CHECK(!changed);
    char buf[8];
    CHECK(read(ready[0], buf, sizeof(buf)) == 1 && buf[0] == 'R');
    char got[64];
    ssize_t n = pread(status, got, sizeof(got) - 1, 0);
    CHECK(n > 0);
    got[n] = '\0';
    CHECK(!strcmp(got, "5000 Main Menu\n"));
    write_file(settings_path, "NBTVALUES1\nsound=on\n", 0600);
    lc.tick(5500, "Ignored", &changed);
    CHECK(!changed); /* within the second */
    lc.tick(6000, "E1M1", &changed);
    CHECK(changed && lc.settings_generation() == 1 && !strcmp(lc.settings().get("sound"), "on"));
    n = pread(status, got, sizeof(got) - 1, 0);
    got[n] = '\0';
    CHECK(!strcmp(got, "6000 E1M1\n")); /* the longer old line was truncated */
    /* An unsafe file leaves the last values. */
    write_file(settings_path, "NBTVALUES1\nsound=off\n", 0644);
    lc.tick(7000, NULL, &changed);
    CHECK(!changed && !strcmp(lc.settings().get("sound"), "on"));

    /* SIGUSR1 asks to show (SIGTERM is covered by tests/test_smoke.py). */
    CHECK(!lc.consume_show_requested());
    raise(SIGUSR1);
    CHECK(lc.consume_show_requested() && !lc.consume_show_requested());

    /* A failed heartbeat (the manager closed its end) stops the application. */
    CHECK(!lc.stopping());
    close(ready[0]);
    lc.tick(9000, NULL, &changed);
    CHECK(lc.stopping());

    lc.close_fds();
    CHECK(lc.status_fd() == -1 && lc.gamepad_fd() == -1);
  }
  /* close_fds closed every bridge descriptor. */
  CHECK(fcntl(status, F_GETFD) < 0 && fcntl(gamepad[1], F_GETFD) < 0);
  CHECK(fcntl(ready[1], F_GETFD) < 0 && fcntl(lease2, F_GETFD) < 0);
  CHECK(fcntl(touch[1], F_GETFD) < 0 && fcntl(mic[1], F_GETFD) < 0);
  close(touch[0]);
  close(mic[0]);
  unsetenv("NBT_TOUCH_FD");
  unsetenv("NBT_MIC_FD");
  close(controller[0]);
  close(controller[1]);
  close(gamepad[0]);
  const char* vars[] = {
      "NBT_SURFACE",       "NBT_BRIDGE_CAPS",       "NBT_STATUS_FD", "NBT_CONTROLLER_FD",
      "NBT_GAMEPAD_FD",    "NBT_DATA_DIR",          "NBT_LAUNCH",    "NBT_SETTINGS_FILE",
      "NBT_SETTING_SOUND", "NBT_SETTING_BRIGHTNESS"};
  for (size_t i = 0; i < sizeof(vars) / sizeof(vars[0]); ++i) unsetenv(vars[i]);
  /* request_stop() refreshes the heartbeat once, only after send_ready(). */
  {
    int p1[2], p2[2];
    CHECK(pipe(p1) == 0 && pipe(p2) == 0);
    CHECK(fcntl(p1[0], F_SETFL, O_NONBLOCK) == 0 && fcntl(p2[0], F_SETFL, O_NONBLOCK) == 0);
    const int l1 = open(lease_path, O_RDWR);
    const int l2 = open(lease_path, O_RDWR);
    CHECK(l1 >= 0 && l2 >= 0);
    char r1[16], l1s[16], r2[16], l2s[16];
    snprintf(r1, sizeof(r1), "%d", p1[1]);
    snprintf(l1s, sizeof(l1s), "%d", l1);
    snprintf(r2, sizeof(r2), "%d", p2[1]);
    snprintf(l2s, sizeof(l2s), "%d", l2);
    setenv("NBT_LAUNCH", "user", 1);
    setenv("NBT_SURFACE", "12", 1);
    {
      char* a1[] = {name, ready_flag, r1, lease_flag, l1s, NULL};
      Lifecycle lc_pre;
      CHECK(lc_pre.init(5, a1) == 0 && !lc_pre.stopping());
      lc_pre.request_stop();
      CHECK(lc_pre.stopping());
      char ch = 0;
      CHECK(read(p1[0], &ch, 1) < 0 && errno == EAGAIN);
      lc_pre.close_fds();
    }
    {
      char* a2[] = {name, ready_flag, r2, lease_flag, l2s, NULL};
      Lifecycle lc_post;
      CHECK(lc_post.init(5, a2) == 0 && lc_post.send_ready());
      char ch = 0;
      CHECK(read(p2[0], &ch, 1) == 1 && ch == 'R');
      lc_post.request_stop();
      CHECK(lc_post.stopping());
      CHECK(read(p2[0], &ch, 1) == 1 && ch == 'R');
      lc_post.request_stop();
      CHECK(read(p2[0], &ch, 1) < 0 && errno == EAGAIN);
      lc_post.close_fds();
    }
    unsetenv("NBT_LAUNCH");
    unsetenv("NBT_SURFACE");
    close(p1[0]);
    close(p2[0]);
  }
  unlink(settings_path);
  unlink(status_path);
  unlink(lease_path);
  rmdir(dir);
  signal(SIGTERM, SIG_DFL);
  signal(SIGUSR1, SIG_DFL);
  g_tests_run++;
}

void fake_music(void* dest, unsigned nsamp) {
  int16_t* p = static_cast<int16_t*>(dest);
  for (unsigned i = 0; i < nsamp; i++) {
    p[i * 2 + 0] = 500;
    p[i * 2 + 1] = -500;
  }
}

void test_audio_mixer() {
  AudioMixer mixer;
  CHECK(mixer.init(22050, false));
  CHECK(!mixer.audio_active() && mixer.sample_rate() == 22050);
  mixer.set_music_renderer(&fake_music);
  CHECK(mixer.music_renderer() == &fake_music);

  uint8_t sfx8[256];
  memset(sfx8, 228, sizeof(sfx8)); /* +100 above the 128 midpoint */
  int slot = mixer.start_channel(0, sfx8, 256, 11025, 8, 120, 40, (11025u << 16) / 22050u);
  CHECK(slot == 0);
  CHECK(mixer.is_channel_playing(0));
  CHECK(mixer.any_channel_playing());

  int16_t out[64 * 2];
  int active = mixer.mix_frames(out, 64);
  CHECK(active == 1);
  CHECK(out[0] > 500 && out[1] < out[0]); /* left louder than right */

  int16_t sfx16[8] = {1000, 1000, 1000, 1000, 1000, 1000, 1000, 1000};
  CHECK(mixer.start_channel(-1, sfx16, 8, 22050, 16, 127, 127, 0) == 1);
  CHECK(mixer.start_channel(-1, sfx16, 8, 22050, 12, 127, 127, 0) == -1);
  mixer.update_channel(1, 0, 0, 0);
  mixer.stop_channel(1);
  CHECK(!mixer.is_channel_playing(1) && !mixer.is_channel_playing(99));

  mixer.set_muted(true);
  CHECK(mixer.is_muted());
  mixer.mix_frames(out, 64);
  for (int i = 0; i < 64 * 2; i++) CHECK(out[i] == 0);
  mixer.set_muted(false);

  mixer.stop_all_channels();
  CHECK(!mixer.any_channel_playing());
  mixer.shutdown();

  CHECK(clamp_qnx_rate(22050, 22050, 44100) == 22050);
  CHECK(clamp_qnx_rate(22050, 44100, 48000) == 44100);
  CHECK(clamp_qnx_rate(48000, 8000, 44100) == 44100);
  CHECK(clamp_qnx_rate(22050, 0, 0) == 22050);
  CHECK(choose_qnx_frag_size(2048, 512, 8192) == 2048);
  CHECK(choose_qnx_frag_size(4000, 1024, 3000) == 2048);
  CHECK(choose_qnx_frag_size(2048, 4096, 8192) == 4096);
  CHECK(choose_qnx_frag_size(1024, 1500, 3000) == 2048);

  /* NBT_NO_AUDIO=1: no device, the mixer still mixes. */
  setenv("NBT_NO_AUDIO", "1", 1);
  AudioPcm pcm;
  CHECK(!pcm.open(22050, NULL, NULL, false) && !pcm.active());
  unsetenv("NBT_NO_AUDIO");
  g_tests_run++;
}

/* Renders a ramp: frame i holds (i, -i) as 16-bit values. */
void ramp_render(void* context, int16_t* out_lr, int frames) {
  int* next = static_cast<int*>(context);
  for (int i = 0; i < frames; ++i, ++*next) {
    out_lr[2 * i] = static_cast<int16_t>(*next);
    out_lr[2 * i + 1] = static_cast<int16_t>(-*next);
  }
}

void test_audio_a2i() {
  A2iParams p;
  a2i_fill_params(&p, "input_stereo_0", 44100, 2048, 8);
  CHECK(p.magic == 0x02000000u && p.direction == 0 && p.one == 1 && p.buffers == 8);
  CHECK(p.buffer_bytes == 2048 && p.channels == 2 && p.sample_bytes == 2 && p.rate == 44100);
  CHECK(p.stereo == 1 && p.format == 0 && p.cookie == 0x05555555u && p.timeout_ms == 185);
  CHECK(!strcmp(p.endpoint, "input_stereo_0") && p.zero_20 == 0 && p.zero_2c == 0);
  a2i_fill_params(&p, "input_stereo_0", 44100, 1024, 3); /* short buffers: the same timeout */
  CHECK(p.buffers == 3 && p.buffer_bytes == 1024 && p.timeout_ms == 185);
  CHECK(a2i_endpoint_valid("input_stereo_0") && a2i_endpoint_valid("input_stereo_AirPlayMain"));
  CHECK(!a2i_endpoint_valid("") && !a2i_endpoint_valid(NULL) && !a2i_endpoint_valid("input/"));
  CHECK(!a2i_endpoint_valid("../x") && !a2i_endpoint_valid("a_name_that_is_far_too_long_0123"));
  CHECK(a2i_endpoint_valid("/input_mono_0") && a2i_endpoint_valid("/output_mono_AirPlayUL"));
  CHECK(!a2i_endpoint_valid("/") && !a2i_endpoint_valid("//input") && !a2i_endpoint_valid("a/b"));
  /* The microphone's: capture, mono, its own cookie and timeout. */
  const A2iFormat mic = {1, 16000, 512, 2, 0, 2000};
  a2i_fill_format(&p, "/output_mono_AirPlayUL", mic, true);
  CHECK(p.direction == 1 && p.channels == 1 && p.stereo == 0 && p.rate == 16000);
  CHECK(p.buffer_bytes == 512 && p.buffers == 2 && p.cookie == 0 && p.timeout_ms == 2000);
  const A2iFormat prompt = {1, 44100, 512, 2, kA2iCookie, 0};
  a2i_fill_format(&p, "/input_mono_0", prompt, false);
  CHECK(p.direction == 0 && p.channels == 1 && p.stereo == 0 && p.timeout_ms == 185);

  /* NBT_AUDIO_A2I: AudioPcm plays through the library at 44100 Hz. */
  const char* fake = getenv("NBT_TEST_FAKE_A2I");
  CHECK(fake && fake[0]);
  void* lib = dlopen(fake, RTLD_NOW | RTLD_LOCAL); /* keeps its state past AudioPcm's dlclose */
  CHECK(lib != NULL);
  typedef void (*CountsFn)(int*);
  typedef void (*ParamsFn)(A2iParams*);
  typedef unsigned (*CapturedFn)(const unsigned char**);
  CountsFn counts = reinterpret_cast<CountsFn>(dlsym(lib, "fake_a2i_counts"));
  ParamsFn params = reinterpret_cast<ParamsFn>(dlsym(lib, "fake_a2i_params"));
  CapturedFn captured = reinterpret_cast<CapturedFn>(dlsym(lib, "fake_a2i_captured"));
  CHECK(counts && params && captured);
  setenv("NBT_A2I_LIB", fake, 1);
  setenv("NBT_AUDIO_A2I", "input_stereo_0", 1);
  setenv("NBT_AUDIO_CONN", "0", 1);
  int next = 1;
  {
    AudioPcm pcm;
    CHECK(pcm.open(22050, ramp_render, &next, false));
    CHECK(pcm.active() && pcm.sample_rate() == 44100 && pcm.frag_frames() == 512);
    const unsigned char* data = NULL;
    for (int i = 0; i < 2000 && captured(&data) < 8 * 2048 + 4 * 2048; ++i) usleep(1000);
    pcm.close();
    CHECK(!pcm.active());
  }
  int c[5];
  counts(c);
  CHECK(c[0] == 1 && c[1] == 1 && c[2] == 1 && c[3] == 1 && c[4] == 8);
  params(&p);
  CHECK(!strcmp(p.endpoint, "input_stereo_0") && p.rate == 44100 && p.buffer_bytes == 2048);
  const unsigned char* data = NULL;
  const unsigned bytes = captured(&data);
  CHECK(bytes >= 12 * 2048);
  for (unsigned i = 0; i < 8 * 2048; ++i) CHECK(data[i] == 0); /* primed silence */
  const int16_t* lr = reinterpret_cast<const int16_t*>(data + 8 * 2048);
  for (int i = 0; i < 4 * 512; ++i) {
    CHECK(lr[2 * i] == static_cast<int16_t>(i + 1) &&
          lr[2 * i + 1] == static_cast<int16_t>(-(i + 1)));
  }
  /* Recording: the first cookie the library takes, then its buffers. */
  {
    setenv("NBT_FAKE_A2I_COOKIE", "abababa", 1);
    A2iInput in;
    const uint32_t cookies[] = {kA2iCookieCapture, kA2iCookieFactory};
    CHECK(in.open("/output_mono_AirPlayUL", mic, cookies, 2) && in.cookie() == kA2iCookieFactory);
    unsetenv("NBT_FAKE_A2I_COOKIE");
    int16_t expect = 0;
    for (int b = 0; b < 3; ++b) {
      const uint8_t* got = NULL;
      CHECK(in.read(&got) == 512);
      for (int i = 0; i < 256; ++i, ++expect) {
        int16_t v;
        memcpy(&v, got + 2 * i, 2);
        CHECK(v == expect);
      }
    }
    in.close();
    CHECK(!in.is_open());
    setenv("NBT_FAKE_A2I_CAPTURE", "0", 1);
    CHECK(!in.open("/output_mono_AirPlayUL", mic, cookies, 2));
    unsetenv("NBT_FAKE_A2I_CAPTURE");
  }
  /* The mixer's: 256-frame buffers, three of them. */
  {
    AudioPcm pcm;
    pcm.set_fragment_frames(256);
    pcm.set_a2i_buffers(3);
    CHECK(pcm.open(44100, ramp_render, &next, false));
    CHECK(pcm.active() && pcm.frag_frames() == 256 && pcm.stalls() == 0);
    usleep(50000);
    pcm.close();
  }
  counts(c);
  CHECK(c[0] == 2 && c[1] == 2 && c[2] == 2 && c[3] == 2);
  params(&p);
  CHECK(p.buffer_bytes == 1024 && p.buffers == 3);
  /* Another client stopped the input (iDrive's media player, stopped when
   * the connection is built; car, video-probe 0.0.4 and 0.0.7: silent for
   * minutes): it is started again at once, without opening it anew. */
  {
    typedef void (*StopFn)();
    typedef unsigned (*WritesFn)();
    StopFn stop_device = reinterpret_cast<StopFn>(dlsym(lib, "fake_a2i_stop_device"));
    WritesFn writes = reinterpret_cast<WritesFn>(dlsym(lib, "fake_a2i_writes"));
    CHECK(stop_device && writes);
    AudioPcm pcm;
    pcm.set_fragment_frames(256);
    pcm.set_a2i_buffers(3);
    CHECK(pcm.open(44100, ramp_render, &next, false));
    usleep(30000);
    counts(c);
    const int opens = c[0], starts = c[1];
    stop_device();
    for (int i = 0; i < 500; ++i) {
      counts(c);
      if (c[1] > starts) break;
      usleep(2000);
    }
    CHECK(c[1] == starts + 1 && c[0] == opens);
    const unsigned back = writes();
    usleep(100000);
    CHECK(writes() > back + 20); /* sound flows again */
    pcm.close();
  }
  /* The head unit in standby: the output takes nothing. Sound goes on when
   * it is back (car, 0.12.0: it never did), the output is opened anew
   * meanwhile and the connection built again after. */
  {
    char dir[64], off[96], script[96], calls[96];
    make_temp_dir(dir, sizeof(dir), "standby");
    snprintf(off, sizeof(off), "%s/off", dir);
    snprintf(script, sizeof(script), "%s/audioconn", dir);
    snprintf(calls, sizeof(calls), "%s/calls.log", dir);
    FILE* sf = fopen(script, "w");
    CHECK(sf != NULL);
    fprintf(sf, "#!/bin/sh\necho \"$*\" >> \"%s\"\nexit 0\n", calls);
    fclose(sf);
    CHECK(chmod(script, 0700) == 0);
    setenv("NBT_AUDIOCONN", script, 1);
    setenv("NBT_AUDIO_CONN", "0x1d0", 1);
    setenv("NBT_FAKE_A2I_OFF", off, 1);
    counts(c);
    const int opens_before = c[0];
    AudioPcm pcm;
    pcm.set_fragment_frames(256);
    pcm.set_a2i_buffers(3);
    CHECK(pcm.open(44100, ramp_render, &next, true));
    typedef unsigned (*WritesFn)();
    WritesFn writes = reinterpret_cast<WritesFn>(dlsym(lib, "fake_a2i_writes"));
    CHECK(writes != NULL);
    for (int i = 0; i < 400 && !file_contains(calls, "-b 0x1d0"); ++i) usleep(5000);
    CHECK(file_contains(calls, "-b 0x1d0"));
    write_file(off, "", 0600);
    usleep(200000); /* what was under way is through */
    const unsigned at_standby = writes();
    for (int i = 0; i < 1000; ++i) { /* until the output was opened anew twice */
      counts(c);
      if (c[0] >= opens_before + 3) break;
      usleep(10000);
    }
    CHECK(c[0] >= opens_before + 3);
    CHECK(writes() == at_standby);
    CHECK(unlink(off) == 0);
    for (int i = 0; i < 600 && !file_contains(calls, "-b 0x1d0\n-r 0x1d0\n-b 0x1d0"); ++i) {
      usleep(5000);
    }
    CHECK(file_contains(calls, "-b 0x1d0\n-r 0x1d0\n-b 0x1d0"));
    counts(c);
    const int opens_after = c[0];
    const unsigned back = writes();
    usleep(150000);
    CHECK(writes() > back + 20); /* sound flows again */
    counts(c);
    CHECK(c[0] == opens_after); /* and no more opening */
    pcm.close();
    CHECK(file_contains(calls, "-b 0x1d0\n-r 0x1d0\n-b 0x1d0\n-r 0x1d0"));
    unsetenv("NBT_FAKE_A2I_OFF");
    unsetenv("NBT_AUDIOCONN");
    setenv("NBT_AUDIO_CONN", "0", 1);
    unlink(script);
    unlink(calls);
    rmdir(dir);
  }
  /* A name that is no io-amp input: no device. */
  setenv("NBT_AUDIO_A2I", "../input", 1);
  {
    AudioPcm pcm;
    CHECK(!pcm.open(22050, ramp_render, &next, false) && !pcm.active());
  }
  unsetenv("NBT_AUDIO_A2I");
  unsetenv("NBT_A2I_LIB");
  unsetenv("NBT_AUDIO_CONN");
  dlclose(lib);
  g_tests_run++;
}

void test_log() {
  char dir[64];
  make_temp_dir(dir, sizeof(dir), "log");
  char log_file[128];
  snprintf(log_file, sizeof(log_file), "%s/stderr", dir);
  fflush(stderr);
  const int saved_stderr = dup(STDERR_FILENO);
  const int capture = open(log_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  CHECK(saved_stderr >= 0 && capture >= 0);
  dup2(capture, STDERR_FILENO);
  close(capture);
  CHECK(!strcmp(log_tag(), "app"));
  log_init("sdktest");
  CHECK(!strcmp(log_tag(), "sdktest"));
  log_info("plain %d", 7);
  log_set_debug(false);
  CHECK(!log_debug_enabled());
  log_debug("suppressed_debug_line");
  log_set_debug(true);
  CHECK(log_debug_enabled());
  log_debug("enabled_debug_line");
  log_stage("unit_test");
  CHECK(!strcmp(log_current_stage(), "unit_test"));
  log_init("a-very-long-tag-that-is-cut-short");
  CHECK(strlen(log_tag()) == 23);
  setenv("NBT_ROLE", "service", 1); /* an application's service says so */
  log_init("sdktest");
  CHECK(!strcmp(log_tag(), "sdktest:service"));
  unsetenv("NBT_ROLE");
  fflush(stderr);
  dup2(saved_stderr, STDERR_FILENO);
  close(saved_stderr);
  FILE* lfp = fopen(log_file, "r");
  CHECK(lfp != NULL);
  char lbuf[512];
  const size_t lread = fread(lbuf, 1, sizeof(lbuf) - 1, lfp);
  fclose(lfp);
  lbuf[lread] = '\0';
  CHECK(strstr(lbuf, "[sdktest] plain 7\n") != NULL);
  CHECK(strstr(lbuf, "suppressed_debug_line") == NULL);
  CHECK(strstr(lbuf, "[sdktest][dbg] enabled_debug_line") != NULL);
  CHECK(strstr(lbuf, "[sdktest] stage: unit_test") != NULL);
  log_set_debug(false);
  log_init("sdktest");
  unlink(log_file);
  rmdir(dir);
  g_tests_run++;
}

void test_audio_route() {
  CHECK(AudioRoute::parse_conn_env(NULL, 0xb8u) == 0xb8u);
  CHECK(AudioRoute::parse_conn_env("", 0xb8u) == 0xb8u);
  CHECK(AudioRoute::parse_conn_env("0", 0xb8u) == 0u);
  CHECK(AudioRoute::parse_conn_env("0xc7", 0xb8u) == 0xc7u);
  CHECK(AudioRoute::parse_conn_env("bogus", 0xb8u) == 0xb8u);

  /* audio-conn in the data folder names another connection. */
  char dir[64];
  make_temp_dir(dir, sizeof(dir), "conn");
  char file[128];
  snprintf(file, sizeof(file), "%s/audio-conn", dir);
  CHECK(AudioRoute::conn_file(dir, 0xb8u) == 0xb8u); /* absent */
  CHECK(AudioRoute::conn_file(NULL, 0xb8u) == 0xb8u);
  write_file(file, "0x9a\n", 0600);
  CHECK(AudioRoute::conn_file(dir, 0xb8u) == 0x9au);
  write_file(file, "browser\n", 0600); /* not a number */
  CHECK(AudioRoute::conn_file(dir, 0xb8u) == 0xb8u);
  CHECK(unlink(file) == 0);
  CHECK(mkdir(file, 0700) == 0); /* not a regular file */
  CHECK(AudioRoute::conn_file(dir, 0xb8u) == 0xb8u);
  CHECK(rmdir(file) == 0 && rmdir(dir) == 0);

  char tmp_dir[64];
  make_temp_dir(tmp_dir, sizeof(tmp_dir), "route");
  char script_path[128], log_path[128];
  snprintf(script_path, sizeof(script_path), "%s/audioconn", tmp_dir);
  snprintf(log_path, sizeof(log_path), "%s/calls.log", tmp_dir);
  FILE* sf = fopen(script_path, "w");
  CHECK(sf != NULL);
  fprintf(sf, "#!/bin/sh\necho \"$* ld=$LD_PRELOAD\" >> \"%s\"\nexit 0\n", log_path);
  fclose(sf);
  CHECK(chmod(script_path, 0700) == 0);

  setenv("NBT_AUDIOCONN", script_path, 1);
  setenv("LD_PRELOAD", "fake_preload.so", 1);
  /* The manager's note: there, private, from before the build to the release. */
  char note_path[128], note[64], expected[64];
  snprintf(note_path, sizeof(note_path), "%s/route-note", tmp_dir);
  setenv("NBT_AUDIO_ROUTE_NOTE", note_path, 1);
  AudioRoute route;
  CHECK(route.configure());
  CHECK(route.conn_id() == 0xb8u);
  route.start();
  route.set_wanted(true);
  for (int i = 0; i < 60 && !route.built(); ++i) usleep(25000);
  CHECK(route.built());
  FILE* nf = fopen(note_path, "r");
  CHECK(nf != NULL);
  const size_t note_length = fread(note, 1, sizeof(note) - 1, nf);
  fclose(nf);
  note[note_length] = '\0';
  snprintf(expected, sizeof(expected), "NBTROUTE1 %ld b8\n", static_cast<long>(getpid()));
  CHECK(strcmp(note, expected) == 0);
  struct stat note_stat;
  CHECK(stat(note_path, &note_stat) == 0 && (note_stat.st_mode & 0777) == 0600);

  route.set_wanted(false);
  for (int i = 0; i < 60 && route.built(); ++i) usleep(25000);
  CHECK(!route.built());
  for (int i = 0; i < 60 && access(note_path, F_OK) == 0; ++i) usleep(25000);
  CHECK(access(note_path, F_OK) != 0);

  route.set_wanted(true);
  for (int i = 0; i < 60 && !route.built(); ++i) usleep(25000);
  CHECK(route.built());

  CHECK(access(note_path, F_OK) == 0);
  route.stop();
  CHECK(!route.built());
  CHECK(access(note_path, F_OK) != 0);
  unsetenv("NBT_AUDIO_ROUTE_NOTE");
  unsetenv("NBT_AUDIOCONN");
  unsetenv("LD_PRELOAD");

  FILE* lf = fopen(log_path, "r");
  CHECK(lf != NULL);
  char lbuf[512];
  const size_t lread = fread(lbuf, 1, sizeof(lbuf) - 1, lf);
  fclose(lf);
  lbuf[lread] = '\0';
  CHECK(strcmp(lbuf, "-b 0xb8 ld=\n-r 0xb8 ld=\n-b 0xb8 ld=\n-r 0xb8 ld=\n") == 0);
  /* No argument: the connections' list. */
  char list_out[64];
  CHECK(AudioRoute::run(script_path, 'l', NULL, 0, list_out, sizeof(list_out)) == 0);
  lf = fopen(log_path, "r");
  CHECK(lf != NULL);
  const size_t lread2 = fread(lbuf, 1, sizeof(lbuf) - 1, lf);
  fclose(lf);
  lbuf[lread2] = '\0';
  CHECK(strstr(lbuf, "\n-l ld=\n") != NULL);
  CHECK(AudioRoute::run(script_path, 'l', NULL, 3, list_out, sizeof(list_out)) == -1);

  /* A missing audioconn binary fails configure() cleanly. */
  setenv("NBT_AUDIOCONN", "/nonexistent/audioconn_missing", 1);
  AudioRoute missing_route;
  CHECK(!missing_route.configure());
  CHECK(!missing_route.built());

  /* A failing audioconn leaves the route unbuilt and stops cleanly. */
  char fail_script[128];
  snprintf(fail_script, sizeof(fail_script), "%s/audioconn_fail", tmp_dir);
  FILE* ff = fopen(fail_script, "w");
  CHECK(ff != NULL);
  fprintf(ff, "#!/bin/sh\necho failed >&2\nexit 1\n");
  fclose(ff);
  CHECK(chmod(fail_script, 0700) == 0);
  setenv("NBT_AUDIOCONN", fail_script, 1);
  AudioRoute fail_route;
  CHECK(fail_route.configure());
  fail_route.start();
  fail_route.set_wanted(true);
  usleep(120000);
  CHECK(!fail_route.built());
  fail_route.stop();
  CHECK(!fail_route.built());
  unsetenv("NBT_AUDIOCONN");
  unlink(fail_script);

  unlink(log_path);
  unlink(script_path);
  rmdir(tmp_dir);
  g_tests_run++;
}

/* `path`'s text, at most size - 1 bytes; "" when missing. */
void read_text(const char* path, char* out, size_t size) {
  out[0] = '\0';
  FILE* fp = fopen(path, "r");
  if (!fp) return;
  const size_t n = fread(out, 1, size - 1, fp);
  fclose(fp);
  out[n] = '\0';
}

/* Waits up to 3 s for `path` to read `text`. */
bool wait_text(const char* path, const char* text) {
  char got[512];
  for (int i = 0; i < 120; ++i) {
    read_text(path, got, sizeof(got));
    if (!strcmp(got, text)) return true;
    usleep(25000);
  }
  fprintf(stderr, "  %s: \"%s\", expected \"%s\"\n", path, got, text);
  return false;
}

/* The media connection takes the place of the driver's music (ConnectionMaster
 * keeps one entertainment source): released for good, the route builds that
 * one again, unless another source has taken its place since. */
void test_audio_route_builds_again() {
  uint16_t rows[AudioRoute::kTableRows];
  static const char kTable[] = "NBTTABLE1 1c1 c7\n";
  CHECK(AudioRoute::parse_table(kTable, sizeof(kTable) - 1, rows, 20) == 2 && rows[0] == 0x1c1 &&
        rows[1] == 0xc7);
  CHECK(AudioRoute::parse_table("NBTTABLE1\n", 10, rows, 20) == 0);
  CHECK(AudioRoute::parse_table("NBTTABLE1 1c1\nNBTTABLE1 1c1 c7\n", 32, rows, 20) == 1);
  static const char* const bad[] = {"NBTTABLE1 1c1", "NBTTABLE2 1c1\n", "NBTTABLE1  1c1\n",
                                    "NBTTABLE1 1C1\n", "NBTTABLE1 12345\n", "NBTTABLE1 1c1 \n",
                                    "NBTTABLE11c1\n", ""};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
    CHECK(AudioRoute::parse_table(bad[i], strlen(bad[i]), rows, 20) < 0);
  }
  CHECK(AudioRoute::parse_table(kTable, sizeof(kTable) - 1, rows, 1) < 0);
  const uint16_t before[] = {0x1c1, 0xc7, 0x90}, after[] = {0x1c1, 0x1d0, 0x90};
  uint16_t out[4];
  CHECK(AudioRoute::displaced(before, 3, after, 3, 0x1d0, out, 4) == 1 && out[0] == 0xc7);
  CHECK(AudioRoute::displaced(after, 3, after, 3, 0x1d0, out, 4) == 0);

  char dir[64], script[128], calls[128], table[128];
  make_temp_dir(dir, sizeof(dir), "again");
  snprintf(script, sizeof(script), "%s/audioconn", dir);
  snprintf(calls, sizeof(calls), "%s/calls", dir);
  snprintf(table, sizeof(table), "%s/table", dir);
  /* ConnectionMaster as the capture shim publishes its table. */
  FILE* sf = fopen(script, "w");
  CHECK(sf != NULL);
  fprintf(sf,
          "#!/bin/sh\necho \"$*\" >> \"%s\"\ncase \"$1 $2\" in\n"
          "\"-b 0x1d0\") echo 'NBTTABLE1 1c1 1d0' > \"%s\" ;;\n"
          "\"-r 0x1d0\") echo 'NBTTABLE1 1c1' > \"%s\" ;;\n"
          "\"-b 0xc7\") echo 'NBTTABLE1 1c1 c7' > \"%s\" ;;\nesac\nexit 0\n",
          calls, table, table, table);
  fclose(sf);
  CHECK(chmod(script, 0700) == 0);
  setenv("NBT_AUDIOCONN", script, 1);
  setenv("NBT_AUDIO_CONN", "0x1d0", 1);
  setenv("NBT_AUDIO_TABLE", table, 1);

  /* Bluetooth audio playing: built again after the route's own. */
  write_file(table, kTable, 0600);
  {
    AudioRoute route;
    CHECK(route.configure());
    route.start();
    route.set_wanted(true);
    CHECK(wait_text(table, "NBTTABLE1 1c1 1d0\n"));
    usleep(100000);  // the build reads the table again
    route.stop();
    CHECK(wait_text(calls, "-b 0x1d0\n-r 0x1d0\n-b 0xc7\n"));
    CHECK(wait_text(table, kTable));
  }
  /* Built again (a refresh) displacing nothing: what it took first is kept. */
  unlink(calls);
  {
    AudioRoute route;
    CHECK(route.configure());
    route.start();
    route.set_wanted(true);
    CHECK(wait_text(calls, "-b 0x1d0\n"));
    usleep(100000);
    route.refresh();
    CHECK(wait_text(calls, "-b 0x1d0\n-r 0x1d0\n-b 0x1d0\n"));
    usleep(100000);
    route.set_wanted(false);
    CHECK(wait_text(calls, "-b 0x1d0\n-r 0x1d0\n-b 0x1d0\n-r 0x1d0\n-b 0xc7\n"));
    route.stop();
  }
  /* The driver picked the radio since: kept, nothing built again. */
  unlink(calls);
  {
    AudioRoute route;
    CHECK(route.configure());
    route.start();
    route.set_wanted(true);
    CHECK(wait_text(calls, "-b 0x1d0\n"));
    usleep(100000);
    write_file(table, "NBTTABLE1 1c1 1\n", 0600);
    route.stop();
    CHECK(wait_text(calls, "-b 0x1d0\n-r 0x1d0\n"));
  }
  /* No table (an older manager): released as before. */
  unlink(calls);
  unlink(table);
  {
    AudioRoute route;
    CHECK(route.configure());
    route.start();
    route.set_wanted(true);
    CHECK(wait_text(calls, "-b 0x1d0\n"));
    route.stop();
    CHECK(wait_text(calls, "-b 0x1d0\n-r 0x1d0\n"));
  }
  unsetenv("NBT_AUDIOCONN");
  unsetenv("NBT_AUDIO_CONN");
  unsetenv("NBT_AUDIO_TABLE");
  unlink(calls);
  unlink(table);
  unlink(script);
  rmdir(dir);
  g_tests_run++;
}

/* The output a child wrote to `fd` until it closed it. */
void read_all(int fd, char* out, size_t size) {
  size_t used = 0;
  for (;;) {
    const ssize_t n = read(fd, out + used, size - 1 - used);
    if (n <= 0) break;
    used += static_cast<size_t>(n);
    if (used + 1 >= size) break;
  }
  out[used] = '\0';
}

void test_child() {
  char e1[] = "PATH=/bin";
  char e2[] = "LD_PRELOAD=/opt/sys/lib/libEGL_X.gpp.so";
  char e3[] = "FOO=bar";
  char e4[] = "MODE=old";
  char* src_env[5] = {e1, e2, e3, e4, NULL};
  char f1[] = "MODE=new";
  char* first[2] = {f1, NULL};
  char* out_env[5];
  CHECK(child_environment(src_env, NULL, out_env, 5) == 3);
  CHECK(strcmp(out_env[0], e1) == 0 && strcmp(out_env[1], e3) == 0 && out_env[3] == NULL);
  CHECK(child_environment(src_env, first, out_env, 5) == 3); /* MODE from `first` only */
  CHECK(out_env[0] == f1 && out_env[1] == e1 && out_env[2] == e3 && out_env[3] == NULL);
  CHECK(child_environment(src_env, first, out_env, 3) == -1); /* does not fit */
  CHECK(child_environment(src_env, NULL, out_env, 5, true) == 4);
  CHECK(out_env[1] == e2 && out_env[4] == NULL);             /* LD_PRELOAD kept */
  CHECK(child_environment(src_env, first, out_env, 5) == 3); /* the children below: no preload */

  /* The map: 0 = /dev/null, 1 and 2 = a pipe, 3 = another pipe; nothing else. */
  int out_pipe[2], extra_pipe[2];
  CHECK(pipe(out_pipe) == 0 && pipe(extra_pipe) == 0);
  const int null_fd = open("/dev/null", O_RDONLY);
  const int leak = open("/dev/null", O_RDONLY); /* not in the map */
  CHECK(null_fd >= 0 && leak >= 0);
  char script[160];
  snprintf(script, sizeof(script),
           "echo out$FOO; echo three >&3; if [ -e /proc/self/fd/%d ]; then echo leak; fi", leak);
  char sh[] = "/bin/sh", dash_c[] = "-c";
  char* argv[] = {sh, dash_c, script, NULL};
  const int fds[4] = {null_fd, out_pipe[1], out_pipe[1], extra_pipe[1]};
  pid_t pid = -1;
  CHECK(spawn_child("/bin/sh", argv, out_env, fds, 4, true, &pid) == 0 && pid > 0);
  close(out_pipe[1]);
  close(extra_pipe[1]);
  char text[64];
  read_all(out_pipe[0], text, sizeof(text));
  CHECK(strcmp(text, "outbar\n") == 0);
  read_all(extra_pipe[0], text, sizeof(text));
  CHECK(strcmp(text, "three\n") == 0);
  int status = -1;
  CHECK(stop_child(pid, true, 2000, 1000) >= 0);
  CHECK(child_exited(pid, &status)); /* already reaped: ECHILD counts as exited */
  close(out_pipe[0]);
  close(extra_pipe[0]);
  close(leak);

  /* A program that cannot be executed is an error, as spawn() reports it. */
  char missing[] = "/nonexistent/program";
  char* argv2[] = {missing, NULL};
  CHECK(spawn_child(missing, argv2, out_env, fds, 1, false, &pid) == ENOENT);
  CHECK(spawn_child(missing, argv2, out_env, fds, 0, false, &pid) == EINVAL);

  /* A child that ignores nothing ends with SIGTERM; one that ignores it, with SIGKILL. */
  char sleeper[] = "exec sleep 30";
  char trapper[] = "trap '' TERM; while :; do sleep 1; done";
  char* argv3[] = {sh, dash_c, sleeper, NULL};
  CHECK(spawn_child("/bin/sh", argv3, out_env, fds, 1, true, &pid) == 0);
  CHECK(!child_exited(pid, NULL));
  status = stop_child(pid, true, 50, 2000);
  CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);
  char* argv4[] = {sh, dash_c, trapper, NULL};
  CHECK(spawn_child("/bin/sh", argv4, out_env, fds, 1, true, &pid) == 0);
  usleep(200000); /* the trap is set */
  status = stop_child(pid, true, 50, 300);
  CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
  close(null_fd);

  /* This executable, and the payload it does not carry. */
  char exe[512];
  CHECK(own_executable(exe, sizeof(exe)) && exe[0] == '/');
  char dir[64], path[160];
  make_temp_dir(dir, sizeof(dir), "child");
  const char* why = NULL;
  CHECK(extract_own_payload(dir, "companion", path, sizeof(path), &why) == 0);
  CHECK(extract_own_payload(dir, "../escape", path, sizeof(path), &why) == -1);

  /* An appended payload: <executable><payload><"NBTPAYLD"><size>. */
  char carrier[160], copy[160];
  snprintf(carrier, sizeof(carrier), "%s/carrier", dir);
  snprintf(copy, sizeof(copy), "%s/copy", dir);
  const char body[] = "#!/bin/sh\necho hi\n";
  const uint64_t size = sizeof(body) - 1;
  FILE* f = fopen(carrier, "wb");
  CHECK(f != NULL);
  CHECK(fwrite("\177ELF-not-really", 1, 15, f) == 15 && fwrite(body, 1, size, f) == size);
  uint8_t trailer[NBT_PAYLOAD_TRAILER_SIZE];
  memcpy(trailer, NBT_PAYLOAD_TRAILER_MAGIC, 8);
  for (int i = 0; i < 8; ++i) trailer[8 + i] = static_cast<uint8_t>(size >> (8 * i));
  CHECK(fwrite(trailer, 1, sizeof(trailer), f) == sizeof(trailer) && fclose(f) == 0);
  CHECK(nbt_payload_extract(carrier, copy, &why) == 1);
  struct stat st;
  CHECK(stat(copy, &st) == 0 && st.st_size == static_cast<off_t>(size) &&
        (st.st_mode & 0777) == 0700);
  CHECK(unlink(copy) == 0);
  trailer[8] = 0xff; /* larger than the file */
  f = fopen(carrier, "r+b");
  CHECK(f != NULL && fseek(f, -8, SEEK_END) == 0 && fwrite(trailer + 8, 1, 8, f) == 8 &&
        fclose(f) == 0);
  CHECK(nbt_payload_extract(carrier, copy, &why) == -1);
  CHECK(unlink(copy) != 0); /* nothing left behind */
  CHECK(unlink(carrier) == 0 && rmdir(dir) == 0);
  g_tests_run++;
}

void test_host_keys() {
  CHECK(host_key_from_x11_keysym(0xff1b) == kHostKeyEscape);    /* XK_Escape */
  CHECK(host_key_from_x11_keysym(0xff0d) == kHostKeyReturn);    /* XK_Return */
  CHECK(host_key_from_x11_keysym(0xff52) == kHostKeyUp);        /* XK_Up */
  CHECK(host_key_from_x11_keysym(0xffe4) == kHostKeyRightCtrl); /* XK_Control_R */
  CHECK(host_key_from_x11_keysym('a') == 'a');
  CHECK(host_key_from_x11_keysym('A') == 'a');
  CHECK(host_key_from_x11_keysym(' ') == ' ');
  CHECK(host_key_from_x11_keysym(0xffbe) == kHostKeyNone); /* XK_F1: unmapped */
  CHECK(strlen(NBT_APP_SDK_VERSION) > 0);
  g_tests_run++;
}

}  // namespace

// Capability companion (bridge 1.9): the page on fd 11, written when it
// changes, and the phone's events read in order.
void test_companion() {
  using nbt::app::Companion;
  char dir[] = "/tmp/nbt-sdk-companion-XXXXXX", page_path[96], events_path[96], text[4097];
  CHECK(mkdtemp(dir) != NULL);
  snprintf(page_path, sizeof(page_path), "%s/page", dir);
  snprintf(events_path, sizeof(events_path), "%s/events", dir);
  unsetenv("NBT_COMPANION_FD");
  {
    Companion none;
    CHECK(!none.init() && !none.available() && !none.publish());
  }
  const int page = open(page_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(page >= 0 && dup2(page, 11) == 11 && close(page) == 0);
  setenv("NBT_COMPANION_FD", "11", 1);
  setenv("NBT_COMPANION_EVENTS", events_path, 1);
  Companion c;
  CHECK(c.init() && c.available());
  const char* const modes[] = {"eco", "sport"};
  c.begin();
  CHECK(c.title("Boost") && c.text("1.2 bar") && c.button("go", "Go"));
  CHECK(c.toggle("log", "Log", true) && c.choice("mode", "Mode", "sport", modes, 2));
  CHECK(c.progress("Oil", 75) && c.search("Search the web", "BMW P0171"));
  CHECK(!c.title("") && !c.text("a\tb") && !c.button("Go", "Go") && !c.progress("Oil", 101));
  CHECK(!c.search("", "P0171") && !c.search("Search", "a\tb") && !c.search("Search", NULL));
  CHECK(!c.choice("mode", "Mode", "race", modes, 2) && !c.choice("mode", "Mode", "eco", modes, 0));
  CHECK(c.publish());
  const char expected[] =
      "1\ntitle\tBoost\ntext\t1.2 bar\nbutton\tgo\tGo\ntoggle\tlog\tLog\t1\n"
      "choice\tmode\tMode\tsport\teco,sport\nprogress\tOil\t75\n"
      "search\tSearch the web\tBMW P0171\n";
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) == static_cast<ssize_t>(strlen(expected)) &&
        !strcmp(text, expected));
  uint64_t sequence = 0;
  CHECK(!nbt_companion_page_check(text, strlen(text), &sequence) && sequence == 1);
  c.begin();
  CHECK(c.title("Boost") && c.text("1.2 bar") && c.button("go", "Go"));
  CHECK(c.toggle("log", "Log", true) && c.choice("mode", "Mode", "sport", modes, 2));
  CHECK(c.progress("Oil", 75) && c.search("Search the web", "BMW P0171") && c.publish());
  CHECK(pread(11, text, 2, 0) == 2 && !memcmp(text, "1\n", 2)); /* unchanged, not rewritten */
  c.begin();
  CHECK(c.title("Done") && c.publish());
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) == 13 && !strcmp(text, "2\ntitle\tDone\n"));
  c.begin();
  for (unsigned i = 0; i < NBT_COMPANION_WIDGETS_MAX; ++i) CHECK(c.text("x"));
  CHECK(!c.text("x")); /* 33 */
  Companion::Event event;
  CHECK(!c.next(&event));
  const int events = open(events_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  const char lines[] = "1\tgo\t\n2\tmode\teco\nbad\n3\tlog\t0\n";
  CHECK(events >= 0 && write(events, lines, strlen(lines)) == static_cast<ssize_t>(strlen(lines)) &&
        close(events) == 0);
  CHECK(c.next(&event) && !strcmp(event.id, "go") && !event.value[0]);
  CHECK(c.next(&event) && !strcmp(event.id, "mode") && !strcmp(event.value, "eco"));
  CHECK(c.next(&event) && !strcmp(event.id, "log") && !strcmp(event.value, "0"));
  CHECK(!c.next(&event));
  // A list (bridge 1.11): one line, as many rows as fit; window requests.
  const Companion::Row rows[] = {{"0", "Alpha"}, {"1", "Beta"}, {"2", "Gamma"}};
  c.begin();
  CHECK(c.list("games", "Games", 12, 9, rows, 3) == 3 && c.publish());
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) > 0 &&
        !strcmp(text, "3\nlist\tgames\tGames\t12\t9\t0\tAlpha\t1\tBeta\t2\tGamma\n"));
  CHECK(!nbt_companion_page_check(text, strlen(text), &sequence) && sequence == 3);
  c.begin();
  CHECK(c.list("games", "Games", 0, 0, NULL, 0) == 0);  /* empty */
  CHECK(c.list("games", "Games", 2, 0, rows, 3) == -1); /* more rows than the total */
  CHECK(c.list("games", "Games", 3, 4, rows, 0) == -1); /* first past the end */
  const Companion::Row at[] = {{"@1", "x"}}, tab[] = {{"k", "a\tb"}};
  CHECK(c.list("games", "Games", 1, 0, at, 1) == -1 &&
        c.list("games", "Games", 1, 0, tab, 1) == -1);
  static char names[200][100];
  static Companion::Row many[200];
  for (unsigned i = 0; i < 200; ++i) {
    snprintf(names[i], sizeof(names[i]), "%u %090u", i, i);
    char* key = names[i] + 95;
    snprintf(key, 5, "%u", i);
    many[i].key = key;
    many[i].text = names[i];
  }
  c.begin();
  const int fit = c.list("games", "Games", 200, 0, many, 200);
  CHECK(fit > 20 && fit < 50); /* about 100 bytes a row in 4 KiB */
  CHECK(c.text("after") && c.publish());
  c.begin();
  CHECK(c.list("games", "Games", 200, 0, rows, 3) == 3); /* at most NBT_COMPANION_ROWS_MAX */
  unsigned first = 0;
  Companion::Event ask;
  snprintf(ask.id, sizeof(ask.id), "games");
  snprintf(ask.value, sizeof(ask.value), "@40");
  CHECK(Companion::window(ask, &first) && first == 40);
  const char* const not_windows[] = {"40", "@", "@04", "@4x", "@99999999999", ""};
  for (size_t i = 0; i < sizeof(not_windows) / sizeof(not_windows[0]); ++i) {
    snprintf(ask.value, sizeof(ask.value), "%s", not_windows[i]);
    CHECK(!Companion::window(ask, &first));
  }
  CHECK(!nbt_companion_window_parse("@0", 2, &first) && first == 0);
  close(11);
  unlink(page_path);
  unlink(events_path);
  rmdir(dir);
  unsetenv("NBT_COMPANION_FD");
  unsetenv("NBT_COMPANION_EVENTS");
  g_tests_run++;
}

/* Bridge 1.6: the hold request and answer, the network rules, car data. */
// Capability diag (bridge 1.8): requests out, answers matched by id, the
// helpers unwrap positive and negative answers.
struct DiagCancelCtx {
  int peer_fd;
  nbt::app::Diag* diag;
};

static void* cancel_diag_after_request(void* arg) {
  DiagCancelCtx* ctx = static_cast<DiagCancelCtx*>(arg);
  struct pollfd p = {ctx->peer_fd, POLLIN, 0};
  if (poll(&p, 1, 2000) == 1) {
    uint8_t buf[64];
    (void)recv(ctx->peer_fd, buf, sizeof(buf), 0);
  }
  ctx->diag->cancel();
  return NULL;
}

void test_diag() {
  using nbt::app::Diag;
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  CHECK(dup2(pair[0], 10) == 10);
  setenv("NBT_DIAG_FD", "10", 1);
  Diag diag;
  CHECK(diag.init() && diag.available());
  // A stale answer (another id) is skipped; id 1 answers the first request.
  uint8_t wire[64];
  const uint8_t stale[] = {0x62, 0x00, 0x00};
  int n = nbt_diag_reply_encode(0x12, 99, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, stale, 3, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  const uint8_t value[] = {0x62, 0xf4, 0x0c, 0x1a, 0xf8};
  n = nbt_diag_reply_encode(0x12, 1, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, value, 5, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  uint8_t out[16], nrc = 0;
  size_t size = 0;
  CHECK(diag.read(0x12, 0xf40c, out, sizeof(out), &size, &nrc) == Diag::kOk);
  CHECK(size == 2 && out[0] == 0x1a && out[1] == 0xf8 && nrc == 0);
  CHECK(diag.last_via() == Diag::kViaGateway);
  ssize_t got = recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT);
  nbt_diag_request request;
  CHECK(got == 9 && !nbt_diag_request_decode(wire, static_cast<size_t>(got), &request));
  CHECK(request.ecu == 0x12 && request.id == 1 && request.size == 3 && request.uds[0] == 0x22);
  // A negative answer: kOk with its code.
  const uint8_t negative[] = {0x7f, 0x14, 0x22};
  n = nbt_diag_reply_encode(0x12, 2, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, negative, 3, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.clear(0x12, &nrc) == Diag::kOk && nrc == 0x22);
  CHECK(recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) == 10);
  // A refusal comes back as such.
  n = nbt_diag_reply_encode(0x40, 3, NBT_DIAG_REFUSED, NBT_DIAG_VIA_NONE, NULL, 0, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.codes(0x40, 0xff, out, sizeof(out), &size) == Diag::kRefused && size == 0);
  CHECK(diag.last_via() == Diag::kViaNone);
  // A unit the MOST tunnel does not reach: no route, by that path.
  n = nbt_diag_reply_encode(0x19, 4, NBT_DIAG_NO_ROUTE, NBT_DIAG_VIA_MOST, NULL, 0, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.read(0x19, 0xf150, out, sizeof(out), &size) == Diag::kNoRoute);
  CHECK(diag.last_via() == Diag::kViaMost);
  /* cancel() aborts a waiting request promptly and rejects further ones. */
  while (recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) > 0) {
  }
  DiagCancelCtx ctx = {pair[1], &diag};
  pthread_t th;
  CHECK(pthread_create(&th, NULL, cancel_diag_after_request, &ctx) == 0);
  const uint64_t t0 = monotonic_ms();
  CHECK(diag.request(0x12, value, 3, out, sizeof(out), &size, 5000) == Diag::kCancelled &&
        size == 0);
  CHECK(monotonic_ms() - t0 < 1000);
  pthread_join(th, NULL);
  CHECK(diag.request(0x12, value, 3, out, sizeof(out), &size, 5000) == Diag::kCancelled);
  CHECK(recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) < 0);
  close(10);
  close(pair[0]);
  close(pair[1]);
  unsetenv("NBT_DIAG_FD");
  Diag none;
  CHECK(!none.init() && none.request(0x12, value, 3, out, 16, &size) == Diag::kNoChannel);
  ++g_tests_run;
}

// A manager's side of `someip`: "kombi" opens and echoes each request as a
// response, "down" is unreachable, "slow" never answers, anything else is
// not in the policy. Every datagram is recorded.
struct FakeSomeipHost {
  int fd;
  volatile bool stop;
  pthread_mutex_t mutex;
  uint8_t kinds[64], links[64];
  size_t sizes[64];
  int count;
};

void* fake_someip_host(void* arg) {
  FakeSomeipHost* h = static_cast<FakeSomeipHost*>(arg);
  static uint8_t data[NBT_SOMEIP_WIRE_MAX + 1], out[NBT_SOMEIP_WIRE_MAX],
      reply[NBT_SOMEIP_MESSAGE_MAX];
  while (!h->stop) {
    struct pollfd p = {h->fd, POLLIN, 0};
    if (poll(&p, 1, 20) <= 0) continue;
    const ssize_t n = recv(h->fd, data, sizeof(data), 0);
    nbt_someip_datagram d;
    if (n <= 0 || nbt_someip_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    pthread_mutex_lock(&h->mutex);
    if (h->count < 64) {
      h->kinds[h->count] = d.kind;
      h->links[h->count] = d.link;
      h->sizes[h->count++] = d.size;
    }
    pthread_mutex_unlock(&h->mutex);
    int m = -1;
    if (d.kind == NBT_SOMEIP_OPEN && d.link < 7) {
      const uint8_t refused[4] = {0, 0, 0, ECONNREFUSED};
      if (d.size == 5 && !memcmp(d.payload, "kombi", 5)) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_OK, NULL, 0, out,
                                   sizeof(out));
      } else if (d.size == 4 && !memcmp(d.payload, "down", 4)) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_UNREACHABLE, refused, 4,
                                   out, sizeof(out));
      } else if (!(d.size == 4 && !memcmp(d.payload, "slow", 4))) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_UNDECLARED, NULL, 0, out,
                                   sizeof(out));
      }
    } else if (d.kind == NBT_SOMEIP_SEND && d.link < 7) {
      memcpy(reply, d.payload, d.size);
      reply[14] = 0x80;  // a response
      m = nbt_someip_wire_encode(NBT_SOMEIP_RECV, d.link, 0, reply, d.size, out, sizeof(out));
    }
    if (m > 0) CHECK(send(h->fd, out, static_cast<size_t>(m), 0) == m);
  }
  return NULL;
}

// Whether the host got `kind` on `link` (of `size` bytes, when not -1),
// waiting up to a second.
bool someip_host_got(FakeSomeipHost* h, uint8_t kind, uint8_t link, long size = -1) {
  for (int tries = 0; tries < 100; ++tries) {
    pthread_mutex_lock(&h->mutex);
    bool found = false;
    for (int i = 0; i < h->count && !found; ++i) {
      found = h->kinds[i] == kind && h->links[i] == link &&
              (size < 0 || h->sizes[i] == static_cast<size_t>(size));
    }
    pthread_mutex_unlock(&h->mutex);
    if (found) return true;
    usleep(10000);
  }
  return false;
}

void someip_forget(FakeSomeipHost* h) {
  pthread_mutex_lock(&h->mutex);
  h->count = 0;
  pthread_mutex_unlock(&h->mutex);
}

size_t someip_request(uint8_t* out, uint16_t method, uint8_t body) {
  const uint8_t message[] = {0xb0,
                             0x06,
                             static_cast<uint8_t>(method >> 8),
                             static_cast<uint8_t>(method),
                             0,
                             0,
                             0,
                             9,
                             0,
                             0,
                             0,
                             1,
                             1,
                             1,
                             0,
                             0,
                             body};
  memcpy(out, message, sizeof(message));
  return sizeof(message);
}

// Reads `size` bytes from a link, or fewer at its end; waits up to a second.
ssize_t someip_read(int fd, uint8_t* out, size_t size) {
  size_t got = 0;
  while (got < size) {
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, 1000) <= 0) break;
    const ssize_t n = read(fd, out + got, size - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  return static_cast<ssize_t>(got);
}

void test_someip() {
  using nbt::app::Someip;
  unsetenv("NBT_SOMEIP_FD");
  Someip none;
  CHECK(!none.init() && !none.available());
  CHECK(none.connect("kombi", 100) < 0 && errno == ENOTCONN);
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_SOMEIP_FD", number, 1);
  FakeSomeipHost host;
  memset(&host, 0, sizeof(host));
  host.fd = pair[1];
  pthread_mutex_init(&host.mutex, NULL);
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, fake_someip_host, &host) == 0);
  Someip someip;
  CHECK(someip.init() && someip.available());

  // A request written in two parts leaves as one message; the answer reads back.
  const int a = someip.connect("kombi", 1000);
  CHECK(a >= 0 && someip_host_got(&host, NBT_SOMEIP_OPEN, 0, 5));
  uint8_t request[32], answer[32];
  const size_t size = someip_request(request, 0x0002, 0x2a);
  CHECK(write(a, request, 5) == 5);
  usleep(20000);
  CHECK(write(a, request + 5, size - 5) == static_cast<ssize_t>(size - 5));
  CHECK(someip_host_got(&host, NBT_SOMEIP_SEND, 0, static_cast<long>(size)));
  CHECK(someip_read(a, answer, size) == static_cast<ssize_t>(size));
  CHECK(answer[14] == 0x80 && answer[16] == 0x2a && !memcmp(answer, request, 14));

  // Refusals: not in the policy, unreachable, no answer in time.
  CHECK(someip.connect("radio", 1000) < 0 && errno == EACCES);
  CHECK(someip.connect("down", 1000) < 0 && errno == ECONNREFUSED);
  someip_forget(&host);
  CHECK(someip.connect("slow", 100) < 0 && errno == ETIMEDOUT);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 1));  // let go
  CHECK(someip.connect("", 100) < 0 && errno == EINVAL);

  // Not a message: the link closes, both ways.
  someip_forget(&host);
  const int b = someip.connect("kombi", 1000);
  CHECK(b >= 0);
  const uint8_t junk[8] = {0xb0, 0x06, 0, 2, 0, 0, 0, 2};
  CHECK(write(b, junk, sizeof(junk)) == 8);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 1));
  CHECK(someip_read(b, answer, 1) == 0);
  close(b);

  // The unit ends link 0: the application reads the end.
  uint8_t closed[8];
  const int n = nbt_someip_wire_encode(NBT_SOMEIP_CLOSED, 0, NBT_SOMEIP_ENDED, NULL, 0, closed,
                                       sizeof(closed));
  CHECK(n > 0 && send(pair[1], closed, static_cast<size_t>(n), 0) == n);
  CHECK(someip_read(a, answer, 1) == 0);
  close(a);

  // The application closes its end: the manager is told.
  someip_forget(&host);
  const int c = someip.connect("kombi", 1000);
  CHECK(c >= 0);
  close(c);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 0));

  // Last words on link 7, whatever came before.
  someip_forget(&host);
  uint8_t first[32], second[32];
  const uint8_t* messages[] = {first, second};
  const size_t sizes[] = {someip_request(first, 0x0010, 1), someip_request(second, 0x0010, 2)};
  CHECK(someip.send_now("kombi", messages, sizes, 2));
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 7) && someip_host_got(&host, NBT_SOMEIP_OPEN, 7));
  int sends = 0;
  for (int tries = 0; tries < 100 && sends < 2; ++tries) {
    usleep(10000);
    pthread_mutex_lock(&host.mutex);
    sends = 0;
    for (int i = 0; i < host.count; ++i)
      sends += host.kinds[i] == NBT_SOMEIP_SEND && host.links[i] == 7;
    pthread_mutex_unlock(&host.mutex);
  }
  CHECK(sends == 2);

  // Seven links at most.
  int links[7];
  for (int i = 0; i < 7; ++i) {
    links[i] = -1;
    for (int tries = 0; tries < 100 && links[i] < 0; ++tries) {
      links[i] = someip.connect("kombi", 1000);
      if (links[i] < 0) usleep(10000);  // closed links free up on the thread
    }
    CHECK(links[i] >= 0);
  }
  CHECK(someip.connect("kombi", 100) < 0 && errno == EMFILE);
  someip_forget(&host);
  someip.stop();
  CHECK(!someip.available() && someip_host_got(&host, NBT_SOMEIP_CLOSE, 6));
  CHECK(someip_read(links[0], answer, 1) == 0);
  for (int i = 0; i < 7; ++i) close(links[i]);
  host.stop = true;
  pthread_join(thread, NULL);
  pthread_mutex_destroy(&host.mutex);
  close(pair[1]);
  unsetenv("NBT_SOMEIP_FD");
  ++g_tests_run;
}

// A manager's side of `dsi`: "A.Gap" opens and attaches at once, a request
// comes back as DATA (id | 0x80000000, its bytes), request 0x14 is refused,
// "A.Slow" never answers, anything else is not in the policy.
struct FakeDsiHost {
  int fd;
  volatile bool stop;
  volatile int closes;
};

void* fake_dsi_host(void* arg) {
  FakeDsiHost* h = static_cast<FakeDsiHost*>(arg);
  static uint8_t data[NBT_DSI_WIRE_MAX + 1], out[NBT_DSI_WIRE_MAX];
  while (!h->stop) {
    struct pollfd p = {h->fd, POLLIN, 0};
    if (poll(&p, 1, 20) <= 0) continue;
    const ssize_t n = recv(h->fd, data, sizeof(data), 0);
    nbt_dsi_datagram d;
    if (n <= 0 || nbt_dsi_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    int m = -1, m2 = -1;
    uint8_t second[16];
    if (d.kind == NBT_DSI_OPEN) {
      if (d.size == 5 && !memcmp(d.body, "A.Gap", 5)) {
        m = nbt_dsi_wire_encode(NBT_DSI_OPENED, d.client, NBT_DSI_OK, 0, 0, 0, NULL, 0, out,
                                sizeof(out));
        m2 = nbt_dsi_wire_encode(NBT_DSI_ATTACHED, d.client, 0, 0, 0, 0, NULL, 0, second,
                                 sizeof(second));
      } else if (!(d.size == 6 && !memcmp(d.body, "A.Slow", 6))) {
        m = nbt_dsi_wire_encode(NBT_DSI_OPENED, d.client, NBT_DSI_UNDECLARED, 0, 0, 0, NULL, 0, out,
                                sizeof(out));
      }
    } else if (d.kind == NBT_DSI_REQUEST && d.id == 0x14) {
      m = nbt_dsi_wire_encode(NBT_DSI_REFUSED, d.client, NBT_DSI_NO_REQUEST, d.id, 0, 0, NULL, 0,
                              out, sizeof(out));
    } else if (d.kind == NBT_DSI_REQUEST || d.kind == NBT_DSI_NOTIFY) {
      m = nbt_dsi_wire_encode(NBT_DSI_DATA, d.client, 0, d.id | 0x80000000u, 0x101, 7, d.body,
                              d.size, out, sizeof(out));
    } else if (d.kind == NBT_DSI_CLOSE) {
      ++h->closes;
    }
    if (m > 0) CHECK(send(h->fd, out, static_cast<size_t>(m), 0) == m);
    if (m2 > 0) CHECK(send(h->fd, second, static_cast<size_t>(m2), 0) == m2);
  }
  return NULL;
}

struct DsiSeen {
  pthread_mutex_t mutex;
  int attached, messages, refused;
  uint32_t id, type, sequence, refused_id;
  unsigned reason;
  uint8_t body[16];
  size_t size;
};

void dsi_attached(int, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->attached;
  pthread_mutex_unlock(&s->mutex);
}

void dsi_message(int, uint32_t type, uint32_t id, uint32_t sequence, const uint8_t* body,
                 size_t size, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->messages;
  s->type = type;
  s->id = id;
  s->sequence = sequence;
  s->size = size < sizeof(s->body) ? size : sizeof(s->body);
  if (s->size) memcpy(s->body, body, s->size);
  pthread_mutex_unlock(&s->mutex);
}

void dsi_refused(int, unsigned reason, uint32_t id, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->refused;
  s->reason = reason;
  s->refused_id = id;
  pthread_mutex_unlock(&s->mutex);
}

// Waits up to a second for `*counter` to reach `want`.
bool dsi_wait(DsiSeen* s, const int* counter, int want) {
  for (int tries = 0; tries < 100; ++tries) {
    pthread_mutex_lock(&s->mutex);
    const bool done = *counter >= want;
    pthread_mutex_unlock(&s->mutex);
    if (done) return true;
    usleep(10000);
  }
  return false;
}

void test_dsi() {
  using nbt::app::Dsi;
  unsetenv("NBT_DSI_FD");
  DsiSeen seen;
  memset(&seen, 0, sizeof(seen));
  pthread_mutex_init(&seen.mutex, NULL);
  Dsi::Handlers handlers;
  memset(&handlers, 0, sizeof(handlers));
  handlers.attached = dsi_attached;
  handlers.message = dsi_message;
  handlers.refused = dsi_refused;
  handlers.user = &seen;
  Dsi none;
  CHECK(!none.init() && !none.available());
  CHECK(none.open("A.Gap", handlers, 100) < 0 && errno == ENOTCONN);
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_DSI_FD", number, 1);
  FakeDsiHost host;
  memset(&host, 0, sizeof(host));
  host.fd = pair[1];
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, fake_dsi_host, &host) == 0);
  Dsi dsi;
  CHECK(dsi.init() && dsi.available());
  const int gap = dsi.open("A.Gap", handlers, 1000);
  CHECK(gap == 0 && dsi_wait(&seen, &seen.attached, 1));
  const uint8_t body[3] = {1, 2, 3};
  CHECK(dsi.request(gap, 0x13, body, 3) && dsi_wait(&seen, &seen.messages, 1));
  pthread_mutex_lock(&seen.mutex);
  CHECK(seen.id == 0x80000013u && seen.type == 0x101 && seen.sequence == 7 && seen.size == 3 &&
        !memcmp(seen.body, body, 3));
  pthread_mutex_unlock(&seen.mutex);
  CHECK(dsi.notify(gap, 0x80000001u) && dsi_wait(&seen, &seen.messages, 2));
  CHECK(dsi.request(gap, 0x14, NULL, 0) && dsi_wait(&seen, &seen.refused, 1));
  CHECK(seen.reason == NBT_DSI_NO_REQUEST && seen.refused_id == 0x14);
  CHECK(dsi.open("B.Other", handlers, 1000) < 0 && errno == EACCES);
  CHECK(dsi.open("A.Slow", handlers, 100) < 0 && errno == ETIMEDOUT);
  CHECK(dsi.open("A.B.C", handlers, 100) < 0 && errno == EINVAL);  // the manager's codec refuses it
  CHECK(dsi.open("", handlers, 100) < 0 && errno == EINVAL);
  for (int i = 1; i < 8; ++i) CHECK(dsi.open("A.Gap", handlers, 1000) == i);
  CHECK(dsi.open("A.Gap", handlers, 100) < 0 && errno == EMFILE);
  dsi.close(3);
  CHECK(dsi.open("A.Gap", handlers, 1000) == 3);
  CHECK(!dsi.request(8, 1, NULL, 0) && !dsi.request(-1, 1, NULL, 0));
  dsi.stop();
  CHECK(!dsi.available());
  for (int tries = 0; tries < 100 && host.closes < 10; ++tries) usleep(10000);
  CHECK(host.closes >= 10);  // the timed-out open, close(3) and the eight on stop()
  host.stop = true;
  pthread_join(thread, NULL);
  close(pair[1]);
  pthread_mutex_destroy(&seen.mutex);
  unsetenv("NBT_DSI_FD");
  ++g_tests_run;
}

void test_bridge_16() {
  char dir[64], hold_path[128], state_path[128], value_path[160], fd_text[16];
  make_temp_dir(dir, sizeof(dir), "bridge16");
  snprintf(hold_path, sizeof(hold_path), "%s/hold", dir);
  snprintf(state_path, sizeof(state_path), "%s/state", dir);
  const int hold = open(hold_path, O_RDWR | O_CREAT, 0600);
  CHECK(hold >= 3);
  snprintf(fd_text, sizeof(fd_text), "%d", hold);
  setenv("NBT_LAUNCH", "user", 1);
  setenv("NBT_BRIDGE_CAPS", "hold,car-data,net", 1);
  setenv("NBT_HOLD_FD", fd_text, 1);
  setenv("NBT_HOLD_STATE", state_path, 1);
  setenv("NBT_NET", "tcp:5277@uap0+wfd0", 1);
  setenv("NBT_CDS_DIR", dir, 1);
  char name[] = "app";
  char* argv[] = {name, NULL};
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0);
    CHECK(!lc.is_service());
    CHECK(!strcmp(lc.net_rules(), "tcp:5277@uap0+wfd0"));
    CHECK(lc.request_hold(Lifecycle::kHold));
    char text[32] = "";
    CHECK(pread(hold, text, sizeof(text) - 1, 0) == 7 && !strcmp(text, "1 hold\n"));
    CHECK(lc.request_hold(Lifecycle::kPeek));
    memset(text, 0, sizeof(text));
    CHECK(pread(hold, text, sizeof(text) - 1, 0) == 7 && !strcmp(text, "2 peek\n"));
    uint64_t seq = 0;
    CHECK(lc.hold_state(&seq) == 0);
    const int state = open(state_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK(state >= 0 && write(state, "5 aside\n", 8) == 8 && close(state) == 0);
    CHECK(lc.hold_state(&seq) == 2 && seq == 5);
    /* Not granted `panel`: no surfaces. */
    CHECK(!lc.panel_surfaces(NULL, NULL, NULL));
    lc.close_fds(); /* closes the hold descriptor */
  }
  /* The panel (bridge 1.17): with `hold` and `panel`, three surfaces. */
  const int again = open(hold_path, O_RDWR);
  CHECK(again >= 0 && (again == hold || (dup2(again, hold) == hold && close(again) == 0)));
  setenv("NBT_BRIDGE_CAPS", "hold,panel", 1);
  setenv("NBT_PANEL", "1282,1281,1283", 1);
  {
    Lifecycle lc;
    int picture = 0, overlay = 0, bar = 0;
    CHECK(lc.init(1, argv) == 0 && lc.panel_surfaces(&picture, &overlay, &bar) && picture == 1282 &&
          overlay == 1281 && bar == 1283);
  }
  const char* const bad_panels[] = {"1282,1281", "1282,1281,1283,1", "0,1281,1283",
                                    "1282,1281,70000", "1282,1281,1283x"};
  for (unsigned i = 0; i < sizeof(bad_panels) / sizeof(bad_panels[0]); ++i) {
    setenv("NBT_PANEL", bad_panels[i], 1);
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.panel_surfaces(NULL, NULL, NULL));
  }
  setenv("NBT_PANEL", "1282,1281,1283", 1);
  setenv("NBT_BRIDGE_CAPS", "panel", 1); /* no hold */
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.panel_surfaces(NULL, NULL, NULL));
  }
  unsetenv("NBT_PANEL");
  close(hold);
  setenv("NBT_BRIDGE_CAPS", "hold,car-data,net", 1);
  CarData cars;
  CHECK(cars.init());
  char value[201];
  uint64_t seq = 0;
  CHECK(!cars.read("driving.gear", value, sizeof(value), &seq));
  snprintf(value_path, sizeof(value_path), "%s/nbt-bridge1-cds-driving.gear", dir);
  const int fd = open(value_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0 && write(fd, "3 {\"gear\":2}\n", 13) == 13 && close(fd) == 0);
  CHECK(cars.read("driving.gear", value, sizeof(value), &seq) && seq == 3 &&
        !strcmp(value, "{\"gear\":2}"));
  CHECK(!cars.read("../driving.gear", value, sizeof(value), &seq));
  CHECK(!cars.read("driving.gear", value, 4, &seq)); /* too small */
  /* An application's service (bridge 1.9): `service` without `show`. */
  setenv("NBT_BRIDGE_CAPS", "show,service", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.is_service());
  }
  setenv("NBT_BRIDGE_CAPS", "car-data,service", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && lc.is_service());
  }
  /* Without the grants: nothing. */
  setenv("NBT_BRIDGE_CAPS", "", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.request_hold(Lifecycle::kHold) && !lc.net_rules()[0]);
  }
  unsetenv("NBT_HOLD_FD");
  unsetenv("NBT_HOLD_STATE");
  unsetenv("NBT_NET");
  unsetenv("NBT_CDS_DIR");
  unsetenv("NBT_BRIDGE_CAPS");
  unsetenv("NBT_LAUNCH");
}

/* NBT Manager's audio mixer: an AudioPcm (NBT_AUDIO_MIXER) and a raw client
 * play at once; the mix is their sum. */
static void constant_render(void* context, int16_t* out, int frames) {
  const int16_t value = *static_cast<const int16_t*>(context);
  for (int i = 0; i < 2 * frames; ++i) out[i] = value;
}

/* The manager's request to end a mixer nobody plays through: its answer's
 * digit, or 0 when it gave none. */
static char mix_end(int port) {
  struct sockaddr_in where;
  memset(&where, 0, sizeof(where));
  where.sin_family = AF_INET;
  where.sin_port = htons(static_cast<uint16_t>(port));
  where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  char reply[16] = {0};
  size_t have = 0;
  if (fd >= 0 && connect(fd, reinterpret_cast<struct sockaddr*>(&where), sizeof(where)) == 0 &&
      send(fd, "NBTMIXE\n", 8, 0) == 8) {
    while (have < 10) {
      const ssize_t n = recv(fd, reply + have, 10 - have, 0);
      if (n <= 0) break;
      have += static_cast<size_t>(n);
    }
  }
  if (fd >= 0) close(fd);
  return have == 10 && !memcmp(reply, "NBTMIXE ", 8) && reply[9] == '\n' ? reply[8] : 0;
}

/* The manager host's hold: a connection to the mixer at `port` that has
 * been answered "NBTMIXH 1\n", or -1. */
static int mix_hold(int port) {
  struct sockaddr_in where;
  memset(&where, 0, sizeof(where));
  where.sin_family = AF_INET;
  where.sin_port = htons(static_cast<uint16_t>(port));
  where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  char reply[10];
  size_t have = 0;
  if (fd >= 0 && connect(fd, reinterpret_cast<struct sockaddr*>(&where), sizeof(where)) == 0 &&
      send(fd, "NBTMIXH\n", 8, 0) == 8) {
    while (have < sizeof(reply)) {
      const ssize_t n = recv(fd, reply + have, sizeof(reply) - have, 0);
      if (n <= 0) break;
      have += static_cast<size_t>(n);
    }
  }
  if (have == sizeof(reply) && !memcmp(reply, "NBTMIXH 1\n", sizeof(reply))) return fd;
  if (fd >= 0) close(fd);
  return -1;
}

/* Whether `pid` ended (status 0) within `ms`. */
static bool ends_within(pid_t pid, int ms) {
  int status = -1;
  for (int waited = 0; waited <= ms; waited += 20) {
    const pid_t got = waitpid(pid, &status, WNOHANG);
    if (got == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    usleep(20000);
  }
  return false;
}


/* Linear interpolation between rates. */
static void test_resampler() {
  nbt::app::Resampler r;
  int16_t out[nbt::app::Resampler::kMaxOut];
  r.reset(16000, 44100);
  int total = 0;
  for (int i = 0; i < 1600; ++i) {
    const int n = r.feed(3000, out);
    for (int k = 0; k < n; ++k) CHECK(out[k] == 3000);
    total += n;
  }
  CHECK(total >= 4405 && total <= 4410); /* 0.1 s at 44100 */
  r.reset(44100, 44100);                  /* the same rate: one for one, a sample late */
  CHECK(r.feed(1, out) == 0);
  CHECK(r.feed(2, out) == 1 && out[0] == 1);
  r.reset(22050, 44100); /* halfway between */
  CHECK(r.feed(0, out) == 0);
  CHECK(r.feed(100, out) == 2 && out[0] == 0 && out[1] == 50);
  r.reset(48000, 16000); /* one in three */
  total = 0;
  for (int i = 0; i < 4800; ++i) total += r.feed(0, out);
  CHECK(total >= 1599 && total <= 1601);
  g_tests_run++;
}

/* Reads `path` into `out` (at most `max` bytes): its size. */
static size_t read_whole(const char* path, void* out, size_t max) {
  FILE* in = fopen(path, "rb");
  if (!in) return 0;
  const size_t n = fread(out, 1, max, in);
  fclose(in);
  return n;
}

static int count_text(const char* path, const char* text) {
  static char buf[65536];
  const size_t n = read_whole(path, buf, sizeof(buf) - 1);
  buf[n] = '\0';
  int count = 0;
  for (const char* at = strstr(buf, text); at; at = strstr(at + 1, text)) ++count;
  return count;
}

struct VoiceMixer {
  char dir[64], capture[96], events[96], dump[96], calls[96], off[96], address[32];
  int port;
  pid_t pid;
};

/* A mixer with the faked A2I library and audioconn, its output in a file;
 * `env` "NAME=value" pairs for it. */
static void voice_mixer(VoiceMixer* m, int salt, const char* const* env) {
  make_temp_dir(m->dir, sizeof(m->dir), "voice");
  snprintf(m->capture, sizeof(m->capture), "%s/mix", m->dir);
  snprintf(m->events, sizeof(m->events), "%s/events", m->dir);
  snprintf(m->dump, sizeof(m->dump), "%s/dump", m->dir);
  snprintf(m->calls, sizeof(m->calls), "%s/calls", m->dir);
  snprintf(m->off, sizeof(m->off), "%s/off", m->dir);
  char script[96], text[256];
  snprintf(script, sizeof(script), "%s/audioconn", m->dir);
  snprintf(text, sizeof(text),
           "#!/bin/sh\necho \"$*\" >> \"%s\"\n[ \"$1\" = -b ] && exit ${NBT_TEST_GRANT:-0}\nexit 0\n",
           m->calls);
  write_file(script, text, 0700);
  m->port = 40000 + (getpid() + salt) % 5000;
  snprintf(m->address, sizeof(m->address), "127.0.0.1:%d", m->port);
  m->pid = fork();
  CHECK(m->pid >= 0);
  if (m->pid == 0) {
    setenv("NBT_MIX_CAPTURE", m->capture, 1);
    setenv("NBT_A2I_LIB", getenv("NBT_TEST_FAKE_A2I"), 1);
    setenv("NBT_FAKE_A2I_EVENTS", m->events, 1);
    setenv("NBT_FAKE_A2I_DUMP", m->dump, 1);
    setenv("NBT_FAKE_A2I_OFF", m->off, 1);
    setenv("NBT_AUDIOCONN", script, 1);
    for (; env && *env; ++env) putenv(const_cast<char*>(*env));
    _exit(nbt::app::mix_serve(m->address, 300));
  }
}

static void voice_mixer_end(VoiceMixer* m) {
  CHECK(ends_within(m->pid, 4000));
  char cmd[128];
  snprintf(cmd, sizeof(cmd), "rm -rf %s", m->dir);
  CHECK(system(cmd) == 0);
}

static bool open_prompts(nbt::app::MixPrompts* prompts, const char* address) {
  for (int i = 0; i < 100; ++i) {
    if (prompts->open(address)) return true;
    usleep(20000);
  }
  return false;
}

/* `seconds` of `value` (mono) or (value, other) at `rate`. */
static void send_prompt(nbt::app::MixPrompts* prompts, int rate, int channels, int16_t value,
                        int16_t other, double seconds) {
  CHECK(prompts->begin(rate, channels));
  static int16_t pcm[2 * 48000];
  const int frames = static_cast<int>(rate * seconds);
  for (int i = 0; i < frames; ++i) {
    pcm[channels * i] = value;
    if (channels == 2) pcm[2 * i + 1] = other;
  }
  CHECK(prompts->write(pcm, static_cast<size_t>(frames) * 2u * static_cast<size_t>(channels)));
  CHECK(prompts->end());
}

/* The focus changes reported so far, as digits ("1230" = asked, held, being
 * given back, none). */
static void take_focus(nbt::app::MixPrompts* prompts, char* seen, size_t size) {
  size_t used = strlen(seen);
  for (int f = prompts->take_focus(); f >= 0; f = prompts->take_focus()) {
    if (used + 1 < size) seen[used++] = static_cast<char>('0' + f);
  }
  seen[used] = '\0';
}

static bool wait_played(nbt::app::MixPrompts* prompts, int where, unsigned count, int ms) {
  for (int waited = 0; waited < ms; waited += 10) {
    if (prompts->played(where) >= count) return true;
    usleep(10000);
  }
  return false;
}

/* Frames of the mix whose left sample is within 12 of `value`. */
static size_t mix_frames_at(const char* capture, int value) {
  static int16_t mix[2 * 44100 * 8];
  const size_t frames = read_whole(capture, mix, sizeof(mix)) / 4;
  size_t count = 0;
  for (size_t i = 0; i < frames; ++i) count += abs(mix[2 * i] - value) <= 12;
  return count;
}

/* A prompt plays on the navigation prompter with its focus, given back
 * after; everything else is lowered meanwhile. */
static void test_audio_mix_prompts() {
  VoiceMixer m;
  voice_mixer(&m, 2, NULL);
  nbt::app::MixPrompts prompts;
  CHECK(open_prompts(&prompts, m.address));
  setenv("NBT_AUDIO_MIXER", m.address, 1);
  int16_t level = 1000;
  nbt::app::AudioPcm pcm;
  CHECK(pcm.open(44100, constant_render, &level, false));
  usleep(200000);
  send_prompt(&prompts, 16000, 1, 3000, 0, 0.3);
  CHECK(wait_played(&prompts, nbt::app::kMixPromptPrompter, 1, 5000));
  char focus[16] = "";
  take_focus(&prompts, focus, sizeof(focus));
  CHECK(strcmp(focus, "1230") == 0); /* asked, held, given back, none: before 'D' */
  usleep(700000); /* the other sound back up */
  pcm.close();
  unsetenv("NBT_AUDIO_MIXER");
  CHECK(prompts.played(nbt::app::kMixPromptMix) == 0);
  prompts.close();
  CHECK(file_contains(m.calls, "-b 0x1a 0x1\n-r 0x1a 0x1\n"));
  CHECK(count_text(m.events, "open play /input_mono_0 44100 1 5555555") == 1);
  CHECK(count_text(m.events, "close play /input_mono_0") == 1);
  static int16_t dump[44100 * 4];
  const size_t samples = read_whole(m.dump, dump, sizeof(dump)) / 2;
  size_t voiced = 0;
  for (size_t i = 0; i < samples; ++i) voiced += dump[i] == 3000;
  CHECK(voiced >= 13200 && voiced <= 13240); /* 0.3 s at 44100 */
  CHECK(mix_frames_at(m.capture, 1000) > 8000);       /* before and after */
  CHECK(mix_frames_at(m.capture, 1000 / 4) > 10000); /* lowered by 12 dB meanwhile */
  CHECK(mix_frames_at(m.capture, 3000) == 0);         /* not in the mix */
  voice_mixer_end(&m);
  g_tests_run++;
}

/* The focus refused: the prompt plays in the mix, and so do the next ones
 * for a while, without asking again. Without a prompter: in the mix. */
static void test_audio_mix_prompts_in_the_mix() {
  const char* const refused[] = {"NBT_TEST_GRANT=1", NULL};
  VoiceMixer m;
  voice_mixer(&m, 3, refused);
  nbt::app::MixPrompts prompts;
  CHECK(open_prompts(&prompts, m.address));
  send_prompt(&prompts, 22050, 2, 3000, 1000, 0.2); /* stereo: the two halves */
  CHECK(wait_played(&prompts, nbt::app::kMixPromptMix, 1, 5000));
  send_prompt(&prompts, 48000, 1, 2000, 0, 0.2);
  CHECK(wait_played(&prompts, nbt::app::kMixPromptMix, 2, 5000));
  char focus[16] = "";
  take_focus(&prompts, focus, sizeof(focus));
  CHECK(strcmp(focus, "10") == 0); /* asked, refused; not asked again */
  prompts.close();
  CHECK(count_text(m.calls, "-b 0x1a 0x1") == 1 && count_text(m.calls, "-r") == 0);
  CHECK(mix_frames_at(m.capture, 2000) > 2 * 8800 - 200);
  voice_mixer_end(&m);

  const char* const none[] = {"NBT_PROMPT_EP=0", NULL};
  voice_mixer(&m, 4, none);
  CHECK(open_prompts(&prompts, m.address));
  send_prompt(&prompts, 44100, 1, 2500, 0, 0.1);
  CHECK(wait_played(&prompts, nbt::app::kMixPromptMix, 1, 5000));
  CHECK(prompts.take_focus() == -1); /* no prompter: no focus */
  prompts.close();
  CHECK(access(m.calls, F_OK) != 0 && mix_frames_at(m.capture, 2500) >= 4400);
  voice_mixer_end(&m);
  g_tests_run++;
}

/* The prompter stops taking sound mid-prompt (the car's own prompt took
 * it): the rest is dropped and the focus given back. */
static void test_audio_mix_prompt_dropped() {
  VoiceMixer m;
  voice_mixer(&m, 5, NULL);
  nbt::app::MixPrompts prompts;
  CHECK(open_prompts(&prompts, m.address));
  send_prompt(&prompts, 16000, 1, 3000, 0, 3.0);
  struct stat st;
  for (int i = 0; i < 300 && (stat(m.dump, &st) != 0 || st.st_size < 20000); ++i) usleep(10000);
  write_file(m.off, "", 0600);
  CHECK(wait_played(&prompts, nbt::app::kMixPromptDropped, 1, 5000));
  char focus[16] = "";
  take_focus(&prompts, focus, sizeof(focus));
  CHECK(strcmp(focus, "1230") == 0);
  prompts.close();
  CHECK(file_contains(m.calls, "-b 0x1a 0x1\n-r 0x1a 0x1\n"));
  CHECK(count_text(m.events, "close play /input_mono_0") == 1);
  voice_mixer_end(&m);
  g_tests_run++;
}

/* A microphone connection: "NBTMIXM <rate>\n", then its records. */
static int mic_connect(int port, char* reply, size_t size) {
  struct sockaddr_in where;
  memset(&where, 0, sizeof(where));
  where.sin_family = AF_INET;
  where.sin_port = htons(static_cast<uint16_t>(port));
  where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  size_t have = 0;
  if (fd >= 0 && connect(fd, reinterpret_cast<struct sockaddr*>(&where), sizeof(where)) == 0 &&
      send(fd, "NBTMIXM\n", 8, 0) == 8) {
    while (have + 1 < size && (!have || reply[have - 1] != '\n')) {
      const ssize_t n = recv(fd, reply + have, 1, 0);
      if (n <= 0) break;
      have += static_cast<size_t>(n);
    }
  }
  reply[have] = '\0';
  if (!have && fd >= 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool recv_all(int fd, void* out, size_t size) {
  uint8_t* at = static_cast<uint8_t*>(out);
  while (size) {
    const ssize_t n = recv(fd, at, size, 0);
    if (n <= 0) return false;
    at += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

/* The recorded samples in order, to each client; the microphone closed
 * when the last left; "0" when it does not open. */
static void test_audio_mix_mic() {
  const char* const factory[] = {"NBT_FAKE_A2I_COOKIE=abababa", NULL};
  VoiceMixer m;
  voice_mixer(&m, 6, factory);
  char reply[32];
  int fd = -1;
  for (int i = 0; i < 100 && fd < 0; ++i) {
    fd = mic_connect(m.port, reply, sizeof(reply));
    if (fd < 0) usleep(20000);
  }
  CHECK(fd >= 0 && !strcmp(reply, "NBTMIXM 16000\n"));
  int16_t expect = -1;
  for (int r = 0; r < 6; ++r) {
    uint8_t record[4 + 512];
    CHECK(recv_all(fd, record, 4) && record[0] == 'M' && (record[2] | record[3] << 8) == 512);
    CHECK(recv_all(fd, record + 4, 512));
    int16_t first;
    memcpy(&first, record + 4, 2);
    if (expect < 0) expect = first;
    for (int i = 0; i < 256; ++i, ++expect) {
      int16_t v;
      memcpy(&v, record + 4 + 2 * i, 2);
      CHECK(v == expect);
    }
  }
  const int second = mic_connect(m.port, reply, sizeof(reply)); /* already recording */
  CHECK(second >= 0 && !strcmp(reply, "NBTMIXM 16000\n"));
  uint8_t head[4];
  CHECK(recv_all(second, head, 4) && head[0] == 'M');
  close(fd);
  close(second);
  for (int i = 0; i < 300 && !count_text(m.events, "close capture"); ++i) usleep(10000);
  CHECK(count_text(m.events, "refused capture /output_mono_AirPlayUL 16000 1 0") == 1);
  CHECK(count_text(m.events, "open capture /output_mono_AirPlayUL 16000 1 abababa") == 1);
  CHECK(count_text(m.events, "close capture") == 1);
  voice_mixer_end(&m);

  const char* const broken[] = {"NBT_FAKE_A2I_CAPTURE=0", NULL};
  voice_mixer(&m, 7, broken);
  fd = -1;
  for (int i = 0; i < 100 && fd < 0; ++i) {
    fd = mic_connect(m.port, reply, sizeof(reply));
    if (fd < 0) usleep(20000);
  }
  CHECK(fd >= 0 && !strcmp(reply, "NBTMIXM 0\n"));
  char byte;
  CHECK(recv(fd, &byte, 1, 0) == 0); /* and the mixer closes it */
  close(fd);
  voice_mixer_end(&m);
  g_tests_run++;
}

/* A hold keeps the mixer past its idle time without opening the output; it
 * does not make the mixer busy; the mixer ends its idle time after the hold. */
static void test_audio_mix_hold() {
  char capture[] = "/tmp/nbt-mix-XXXXXX";
  const int capture_fd = mkstemp(capture);
  CHECK(capture_fd >= 0);
  close(capture_fd);
  const int port = 40000 + (getpid() + 1) % 5000;
  char address[32];
  snprintf(address, sizeof(address), "127.0.0.1:%d", port);
  const pid_t mixer = fork();
  CHECK(mixer >= 0);
  if (mixer == 0) {
    setenv("NBT_MIX_CAPTURE", capture, 1);
    _exit(nbt::app::mix_serve(address, 300));
  }
  int hold = -1;
  for (int i = 0; i < 100 && hold < 0; ++i) {  // until it listens
    hold = mix_hold(port);
    if (hold < 0) usleep(20000);
  }
  CHECK(hold >= 0);
  CHECK(!ends_within(mixer, 1500)); /* five idle times: held */
  struct stat st;
  CHECK(stat(capture, &st) == 0 && st.st_size == 0); /* no output opened */
  close(hold);
  CHECK(ends_within(mixer, 3000)); /* its idle time after the hold */
  /* A hold alone: "NBTMIXE" ends it, and the holder sees the end. */
  const pid_t asked = fork();
  CHECK(asked >= 0);
  if (asked == 0) _exit(nbt::app::mix_serve(address, 60000));
  hold = -1;
  for (int i = 0; i < 100 && hold < 0; ++i) {
    hold = mix_hold(port);
    if (hold < 0) usleep(20000);
  }
  CHECK(hold >= 0);
  CHECK(mix_end(port) == '1');
  CHECK(ends_within(asked, 3000));
  char byte;
  CHECK(recv(hold, &byte, 1, 0) == 0);
  close(hold);
  unlink(capture);
  g_tests_run++;
}

static void test_audio_mix() {
  char capture[] = "/tmp/nbt-mix-XXXXXX";
  const int capture_fd = mkstemp(capture);
  CHECK(capture_fd >= 0);
  close(capture_fd);
  char address[32];
  snprintf(address, sizeof(address), "127.0.0.1:%d", 40000 + getpid() % 5000);
  const pid_t mixer = fork();
  CHECK(mixer >= 0);
  if (mixer == 0) {
    setenv("NBT_MIX_CAPTURE", capture, 1);
    _exit(nbt::app::mix_serve(address, 800));
  }
  int rate = 0, fd = -1;
  bool pull = false;                         // a raw client of an older SDK: version 1, pushed
  for (int i = 0; i < 100 && fd < 0; ++i) {  // until it listens
    fd = nbt::app::mix_connect(address, &rate, &pull);
    if (fd < 0) usleep(20000);
  }
  CHECK(fd >= 0 && rate == nbt::app::kMixRate && !pull);
  CHECK(nbt::app::mix_connect("127.0.0.1", &rate, &pull) < 0); /* no port */
  setenv("NBT_AUDIO_MIXER", address, 1);
  int16_t level = 500;
  {
    nbt::app::AudioPcm pcm;
    CHECK(pcm.open(22050, constant_render, &level, true) && pcm.sample_rate() == rate);
    int16_t frames[2 * 441];
    for (int i = 0; i < 2 * 441; ++i) frames[i] = 1500;
    const uint8_t route = 1;
    CHECK(nbt::app::mix_send(fd, 'R', &route, 1));
    for (int i = 0; i < 20; ++i) CHECK(nbt::app::mix_send(fd, 'P', frames, sizeof(frames)));
    usleep(300000);
    CHECK(mix_end(40000 + getpid() % 5000) == '0'); /* somebody plays: it stays */
    pcm.close();
  }
  unsetenv("NBT_AUDIO_MIXER");
  close(fd);
  int status = -1;
  CHECK(waitpid(mixer, &status, 0) == mixer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  /* Nobody plays: it ends at once, long before its idle time. */
  const pid_t idle = fork();
  CHECK(idle >= 0);
  if (idle == 0) _exit(nbt::app::mix_serve(address, 60000)); /* no client: no output opened */
  char ended = 0;
  for (int i = 0; i < 100 && ended != '1'; ++i) {
    ended = mix_end(40000 + getpid() % 5000);
    if (ended != '1') usleep(20000);
  }
  CHECK(ended == '1');
  CHECK(waitpid(idle, &status, 0) == idle && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  FILE* in = fopen(capture, "rb");
  CHECK(in != NULL);
  int16_t sample[2];
  bool both = false, too_loud = false;
  while (fread(sample, 4, 1, in) == 1) {
    both = both || (sample[0] == 2000 && sample[1] == 2000);
    too_loud = too_loud || sample[0] > 2000 || sample[1] > 2000;
  }
  fclose(in);
  unlink(capture);
  CHECK(both && !too_loud);
  g_tests_run++;
}

/* A guest's sound as nbt-runner plays it (guest/media.c, runner/guest_server.c):
 * a producer thread keeps two of the runner's fragments in a ring, the
 * playback thread drains it and plays silence when it is behind. `level` is
 * what the producer writes; the time it first wrote a non-zero frame is kept. */
struct GuestRing {
  enum { kFrames = 8192 };
  int16_t ring[2 * kFrames];
  volatile uint32_t wr, rd;
  volatile bool run;
  volatile int16_t level;
  volatile uint64_t first_write_us;
  int frag;
};

static uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

static void* guest_producer(void* arg) {
  GuestRing* g = static_cast<GuestRing*>(arg);
  while (g->run) {
    const uint32_t queued = g->wr - __atomic_load_n(&g->rd, __ATOMIC_ACQUIRE);
    const uint32_t target = static_cast<uint32_t>(g->frag) * 2;
    if (queued >= target) {
      usleep(2000);
      continue;
    }
    const int16_t level = g->level;
    uint32_t wr = g->wr;
    for (uint32_t i = 0; i < target - queued; ++i, ++wr) {
      g->ring[2 * (wr % GuestRing::kFrames)] = level;
      g->ring[2 * (wr % GuestRing::kFrames) + 1] = level;
    }
    if (level && !g->first_write_us) g->first_write_us = now_us();
    __atomic_store_n(&g->wr, wr, __ATOMIC_RELEASE);
  }
  return NULL;
}

static void guest_ring_render(void* context, int16_t* out, int frames) {
  GuestRing* g = static_cast<GuestRing*>(context);
  uint32_t rd = g->rd;
  const uint32_t avail = __atomic_load_n(&g->wr, __ATOMIC_ACQUIRE) - rd;
  for (int i = 0; i < frames; ++i) {
    const bool have = static_cast<uint32_t>(i) < avail;
    out[2 * i] = have ? g->ring[2 * (rd % GuestRing::kFrames)] : 0;
    out[2 * i + 1] = have ? g->ring[2 * (rd % GuestRing::kFrames) + 1] : 0;
    if (have) ++rd;
  }
  __atomic_store_n(&g->rd, rd, __ATOMIC_RELEASE);
}

/* What the mixer played of a guest: its frames as the output took them, and
 * the time it took frame 0 (µs, CLOCK_MONOTONIC). The guest plays `level`
 * from `level_after_ms` on, silence before. */
struct GuestPlay {
  enum { kMax = 44100 * 4 };
  int16_t mix[2 * kMax];
  size_t frames;
  uint64_t t0_us, first_write_us;
  int frag;
};

static void play_guest(GuestPlay* out, unsigned level_after_ms, unsigned total_ms) {
  char capture[] = "/tmp/nbt-mix-XXXXXX";
  const int capture_fd = mkstemp(capture);
  CHECK(capture_fd >= 0);
  close(capture_fd);
  char address[32];
  snprintf(address, sizeof(address), "127.0.0.1:%d", 45000 + (getpid() + total_ms) % 5000);
  const pid_t mixer = fork();
  CHECK(mixer >= 0);
  if (mixer == 0) {
    setenv("NBT_MIX_CAPTURE", capture, 1);
    _exit(nbt::app::mix_serve(address, 300));
  }
  int rate = 0, probe = -1;
  for (int i = 0; i < 100 && probe < 0; ++i) {  // until it listens
    bool pull = true;
    probe = nbt::app::mix_connect(address, &rate, &pull);
    if (probe < 0) usleep(20000);
  }
  CHECK(probe >= 0);
  setenv("NBT_AUDIO_MIXER", address, 1);
  static GuestRing guest;
  memset(&guest, 0, sizeof(guest));
  {
    nbt::app::AudioPcm pcm;
    guest.frag = nbt::app::kMixFragFrames;  // what the runner tells the guest
    guest.level = level_after_ms ? 0 : 700;
    guest.run = true;
    pthread_t producer;
    CHECK(pthread_create(&producer, NULL, guest_producer, &guest) == 0);
    close(probe);
    CHECK(pcm.open(44100, guest_ring_render, &guest, true));
    out->frag = pcm.frag_frames();
    usleep(level_after_ms * 1000);
    guest.level = 700;
    usleep((total_ms - level_after_ms) * 1000);
    pcm.close();
    guest.run = false;
    pthread_join(producer, NULL);
  }
  unsetenv("NBT_AUDIO_MIXER");
  int status = -1;
  CHECK(waitpid(mixer, &status, 0) == mixer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  FILE* in = fopen(capture, "rb");
  CHECK(in != NULL);
  out->frames = fread(out->mix, 4, GuestPlay::kMax, in);
  fclose(in);
  unlink(capture);
  char t0_path[64];
  snprintf(t0_path, sizeof(t0_path), "%s.t0", capture);
  FILE* t0 = fopen(t0_path, "r");
  unsigned long long value = 0;
  CHECK(t0 != NULL && fscanf(t0, "%llu", &value) == 1);
  fclose(t0);
  unlink(t0_path);
  out->t0_us = value;
  out->first_write_us = guest.first_write_us;
}

/* The mixer serves each client as steadily as the output plays: a guest's
 * sound comes out without gaps once it has started (it stuttered in the car
 * while the mixer read clients in bursts, up to 100 ms apart). */
static void test_audio_mix_steady() {
  static GuestPlay play;
  play_guest(&play, 0, 1500);
  CHECK(play.frag == nbt::app::kMixFragFrames);  // the mixer asks (version 2)
  size_t first = play.frames, last = 0;
  for (size_t i = 0; i < play.frames; ++i) {
    if (!play.mix[2 * i]) continue;
    if (first == play.frames) first = i;
    last = i;
  }
  CHECK(first < play.frames && last - first > static_cast<size_t>(nbt::app::kMixRate));
  size_t gaps = 0, silent = 0;
  for (size_t i = first + nbt::app::kMixRate / 4; i < last; ++i) {  // once started
    if (play.mix[2 * i]) continue;
    ++silent;
    if (play.mix[2 * i - 2]) ++gaps;
  }
  if (silent) printf("audio mix: %zu gaps, %zu silent frames\n", gaps, silent);
  CHECK(silent == 0);
  g_tests_run++;
}

/* From the guest's render to the output: its two fragments (11.6 ms) and the
 * mixer's 11.6 ms at most, plus a fragment's scheduling; the device's own
 * queue comes after (17 ms on the head unit at the first level). */
static void test_audio_mix_delay() {
  static GuestPlay play;
  play_guest(&play, 500, 1000);
  size_t first = play.frames;
  for (size_t i = 0; i < play.frames && first == play.frames; ++i) {
    if (play.mix[2 * i]) first = i;
  }
  CHECK(first < play.frames && play.first_write_us);
  const uint64_t taken_us = play.t0_us + (first / nbt::app::kMixFragFrames + 1) *
                                             nbt::app::kMixFragFrames * 1000000u /
                                             nbt::app::kMixRate;
  const long delay_ms = static_cast<long>(taken_us - play.first_write_us) / 1000;
  printf("audio mix: %ld ms from a guest's render to the output\n", delay_ms);
  CHECK(delay_ms >= 0 && delay_ms <= 35);
  g_tests_run++;
}

/* AudioPace: an output that plays on is never flagged, whatever the writer's
 * jitter and the two clocks' drift; one that stood still for a fragment is,
 * once. */
static void test_audio_pace() {
  nbt::app::AudioPace pace;
  const int rate = 44100, frag = 256, queue = 3 * frag;
  pace.reset(rate, frag);
  // The device plays at 44100 * 1.0005 by our clock; a write returns when a
  // fragment's room is free, up to 3 ms late (scheduling), never early.
  uint64_t device_us = 1000;  // the device's own time, moved by gaps
  uint64_t gap_us = 0;
  uint64_t written = 0;
  unsigned flagged = 0, flagged_before_gap = 0;
  unsigned seed = 12345;
  for (int i = 0; i < 172 * 12; ++i) {
    if (i == 172 * 6) {
      flagged_before_gap = flagged;
      gap_us += 6000;  // the output stood still for 6 ms: a little over a fragment
    }
    // Room for this write once the device has played enough of what is queued.
    const int64_t must_have_played = static_cast<int64_t>(written) + frag - queue;
    uint64_t at = device_us;
    if (must_have_played > 0) {
      const uint64_t t = static_cast<uint64_t>(must_have_played) * 1000000u * 10000u /
                             (static_cast<uint64_t>(rate) * 10005u) +
                         1000 + gap_us;
      if (t > at) at = t;
    }
    seed = seed * 1103515245u + 12345u;
    device_us = at + (seed >> 16) % 3000;
    written += frag;
    if (pace.wrote(frag, device_us)) ++flagged;
  }
  CHECK(flagged_before_gap == 0);
  CHECK(flagged == 1);
  g_tests_run++;
}

/* The mixer's output levels and its state file. */
static void test_audio_mix_levels() {
  CHECK(nbt::app::mix_level(0).frags == 2 && nbt::app::mix_level(0).a2i_buffers == 3);
  CHECK(nbt::app::mix_level(-1).frags == 2);
  for (int i = 1; i < nbt::app::kMixLevels; ++i) {
    CHECK(nbt::app::mix_level(i).frags > nbt::app::mix_level(i - 1).frags);
    CHECK(nbt::app::mix_level(i).a2i_buffers > nbt::app::mix_level(i - 1).a2i_buffers);
  }
  CHECK(nbt::app::mix_level(99).frags == nbt::app::mix_level(nbt::app::kMixLevels - 1).frags);
  unsetenv("NBT_MIX_STATE");
  CHECK(nbt::app::mix_state_path() == NULL && nbt::app::mix_state_read() == 0);
  nbt::app::mix_state_write(2);  // nowhere: nothing happens
  char state[] = "/tmp/nbt-mix-state-XXXXXX";
  const int fd = mkstemp(state);
  CHECK(fd >= 0);
  close(fd);
  setenv("NBT_MIX_STATE", state, 1);
  CHECK(nbt::app::mix_state_read() == 0);  // empty
  nbt::app::mix_state_write(2);
  CHECK(nbt::app::mix_state_read() == 2);
  const nbt::app::MixState counted = {1, 7, 3};
  nbt::app::mix_state_save(counted);
  nbt::app::MixState back = nbt::app::mix_state_load();
  CHECK(back.level == 1 && back.gaps == 7 && back.grown == 3);
  nbt::app::mix_state_write(2);  // the level alone: the counts stay
  back = nbt::app::mix_state_load();
  CHECK(back.level == 2 && back.gaps == 7 && back.grown == 3);
  FILE* out = fopen(state, "w");
  CHECK(out != NULL);
  fputs("17\n", out);  // no such level, a file of an SDK before the counts
  fclose(out);
  CHECK(nbt::app::mix_state_read() == 0);
  back = nbt::app::mix_state_load();
  CHECK(back.level == 0 && back.gaps == 0 && back.grown == 0);
  unlink(state);
  unsetenv("NBT_MIX_STATE");
  g_tests_run++;
}

/* The mixer's state after a client played `play_ms` through an A2I output
 * that stands still for 12 ms every `gap_ms` (never: NULL). */
static nbt::app::MixState mix_state_after(const char* gap_ms, unsigned play_ms) {
  const char* fake = getenv("NBT_TEST_FAKE_A2I");
  CHECK(fake && fake[0]);
  char state[] = "/tmp/nbt-mix-state-XXXXXX";
  const int state_fd = mkstemp(state);
  CHECK(state_fd >= 0);
  close(state_fd);
  char address[32];
  snprintf(address, sizeof(address), "127.0.0.1:%d", 35000 + (getpid() + play_ms) % 5000);
  const pid_t mixer = fork();
  CHECK(mixer >= 0);
  if (mixer == 0) {
    setenv("NBT_A2I_LIB", fake, 1);
    setenv("NBT_AUDIO_A2I", "input_stereo_0", 1);
    setenv("NBT_AUDIO_CONN", "0", 1);
    setenv("NBT_FAKE_A2I_PACE", "1", 1);
    if (gap_ms) setenv("NBT_FAKE_A2I_GAP_MS", gap_ms, 1);
    setenv("NBT_MIX_STATE", state, 1);
    _exit(nbt::app::mix_serve(address, 300));
  }
  setenv("NBT_AUDIO_MIXER", address, 1);
  int16_t level = 500;
  {
    nbt::app::AudioPcm pcm;
    bool open = false;
    for (int i = 0; i < 100 && !open; ++i) {  // until it listens
      open = pcm.open(44100, constant_render, &level, true) && pcm.frag_frames() == 256;
      if (!open) {
        pcm.close();
        usleep(20000);
      }
    }
    CHECK(open);
    usleep(play_ms * 1000);
    pcm.close();
  }
  unsetenv("NBT_AUDIO_MIXER");
  int status = -1;
  CHECK(waitpid(mixer, &status, 0) == mixer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  setenv("NBT_MIX_STATE", state, 1);
  FILE* in = fopen(state, "r");  // written from the start, gaps or not
  CHECK(in != NULL && fgetc(in) != EOF);
  if (in) fclose(in);
  const nbt::app::MixState result = nbt::app::mix_state_load();
  unsetenv("NBT_MIX_STATE");
  unlink(state);
  return result;
}

/* An output that plays on keeps the first level; one that keeps playing gaps
 * gets the next, kept in the state file. */
static void test_audio_mix_steps() {
  const nbt::app::MixState steady = mix_state_after(NULL, 4500);
  CHECK(steady.level == 0 && steady.gaps == 0 && steady.grown == 0);
  const nbt::app::MixState gaps = mix_state_after("400", 6500);
  CHECK(gaps.level == 1 && gaps.gaps >= 3);
  g_tests_run++;
}

static void test_audio_mix_fast_fail_and_nonblocking_close() {
  /* 1. Silent listener: mix_connect() fails fast (~400 ms) without retrying v1. */
  {
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(listener >= 0);
    const int on = 1;
    CHECK(setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(listener, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t addr_len = sizeof(addr);
    CHECK(getsockname(listener, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) == 0);
    CHECK(listen(listener, 4) == 0);

    int pipefd[2];
    CHECK(pipe(pipefd) == 0);
    const pid_t peer = fork();
    CHECK(peer >= 0);
    if (peer == 0) {
      close(pipefd[0]);
      int accepted[4] = {-1, -1, -1, -1};
      int count = 0;
      const uint64_t end = nbt::app::monotonic_ms() + 1200;
      while (nbt::app::monotonic_ms() < end && count < 4) {
        struct pollfd p = {listener, POLLIN, 0};
        if (poll(&p, 1, 50) > 0 && (p.revents & POLLIN)) {
          accepted[count] = accept(listener, NULL, NULL);
          if (accepted[count] >= 0) {
            const char byte = 1;
            (void)write(pipefd[1], &byte, 1);
            ++count;
          }
        }
      }
      for (int i = 0; i < count; ++i) close(accepted[i]);
      close(listener);
      close(pipefd[1]);
      _exit(0);
    }
    close(listener);
    close(pipefd[1]);
    char address[32];
    snprintf(address, sizeof(address), "127.0.0.1:%u", static_cast<unsigned>(ntohs(addr.sin_port)));
    int rate = 0;
    bool pull = true;
    const uint64_t started = nbt::app::monotonic_ms();
    const int fd = nbt::app::mix_connect(address, &rate, &pull);
    const uint64_t elapsed = nbt::app::monotonic_ms() - started;
    CHECK(fd < 0 && elapsed < 800);
    int status = -1;
    CHECK(waitpid(peer, &status, 0) == peer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    char accepts[8];
    CHECK(read(pipefd[0], accepts, sizeof(accepts)) == 1);
    close(pipefd[0]);
  }

  /* 2. Older mixer that closes immediately on v2 still falls back to v1. */
  {
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(listener >= 0);
    const int on = 1;
    CHECK(setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(listener, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t addr_len = sizeof(addr);
    CHECK(getsockname(listener, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) == 0);
    CHECK(listen(listener, 4) == 0);

    const pid_t peer = fork();
    CHECK(peer >= 0);
    if (peer == 0) {
      char buf[16];
      const int c1 = accept(listener, NULL, NULL);
      if (c1 >= 0) {
        (void)recv(c1, buf, 8, 0);
        close(c1);
      }
      const int c2 = accept(listener, NULL, NULL);
      if (c2 >= 0) {
        const ssize_t n = recv(c2, buf, 8, 0);
        if (n == 8 && !memcmp(buf, "NBTMIX1\n", 8)) {
          (void)send(c2, "NBTMIX1 44100\n", 14, 0);
          (void)recv(c2, buf, 1, 0);
        }
        close(c2);
      }
      close(listener);
      _exit(0);
    }
    close(listener);
    char address[32];
    snprintf(address, sizeof(address), "127.0.0.1:%u", static_cast<unsigned>(ntohs(addr.sin_port)));
    int rate = 0;
    bool pull = true;
    const int fd = nbt::app::mix_connect(address, &rate, &pull);
    CHECK(fd >= 0 && rate == 44100 && !pull);
    close(fd);
    int status = -1;
    CHECK(waitpid(peer, &status, 0) == peer && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  }

  /* 3. Slow output teardown runs off Mixer::serve(), so new connects stay fast. */
  {
    const char* fake = getenv("NBT_TEST_FAKE_A2I");
    CHECK(fake && fake[0]);
    char tmpdir[] = "/tmp/nbt-mix-nb-XXXXXX";
    CHECK(mkdtemp(tmpdir) != NULL);
    char script[256], marker[256];
    snprintf(script, sizeof(script), "%s/audioconn", tmpdir);
    snprintf(marker, sizeof(marker), "%s/released", tmpdir);
    FILE* f = fopen(script, "w");
    CHECK(f != NULL);
    fprintf(f, "#!/bin/sh\nif [ \"$1\" = \"-r\" ]; then\n  : > \"%s\"\n  sleep 1.2\nfi\nexit 0\n",
            marker);
    fclose(f);
    CHECK(chmod(script, 0700) == 0);

    const int probe = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(probe >= 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(probe, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t addr_len = sizeof(addr);
    CHECK(getsockname(probe, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) == 0);
    const int port = ntohs(addr.sin_port);
    close(probe);
    char address[32];
    snprintf(address, sizeof(address), "127.0.0.1:%d", port);

    const pid_t mixer = fork();
    CHECK(mixer >= 0);
    if (mixer == 0) {
      setenv("NBT_A2I_LIB", fake, 1);
      setenv("NBT_AUDIO_A2I", "input_stereo_0", 1);
      setenv("NBT_AUDIO_CONN", "0xb8", 1);
      setenv("NBT_AUDIOCONN", script, 1);
      _exit(nbt::app::mix_serve(address, 60000));
    }

    int rate = 0, fd1 = -1;
    bool pull = true;
    for (int i = 0; i < 100 && fd1 < 0; ++i) {
      fd1 = nbt::app::mix_connect(address, &rate, &pull);
      if (fd1 < 0) usleep(20000);
    }
    CHECK(fd1 >= 0 && pull);
    const uint8_t route = 1;
    CHECK(nbt::app::mix_send(fd1, 'R', &route, 1));
    int16_t silence[2 * 256];
    memset(silence, 0, sizeof(silence));
    CHECK(nbt::app::mix_send(fd1, 'P', silence, sizeof(silence)));
    usleep(300000);
    close(fd1);

    struct stat st;
    for (int i = 0; i < 300 && stat(marker, &st) != 0; ++i) usleep(20000);
    CHECK(stat(marker, &st) == 0);

    const uint64_t started = nbt::app::monotonic_ms();
    pull = true;
    const int fd2 = nbt::app::mix_connect(address, &rate, &pull);
    const uint64_t elapsed = nbt::app::monotonic_ms() - started;
    CHECK(fd2 >= 0 && elapsed < 400);
    close(fd2);
    usleep(50000);
    CHECK(mix_end(port) == '1');
    CHECK(ends_within(mixer, 4000));
    unlink(marker);
    unlink(script);
    rmdir(tmpdir);
  }
  g_tests_run++;
}

int video_tests(); /* tests/video_test.cpp */
int accessory_tests(); /* tests/accessory_test.cpp */
int car_link_tests(); /* tests/car_link_test.cpp */

static void* completion_waiter(void* arg) {
  nbt::app::Completion* c = static_cast<nbt::app::Completion*>(arg);
  CHECK(c->wait(1000) == nbt::app::Completion::kCompleted);
  return NULL;
}

static void test_completion() {
  nbt::app::Completion c;
  CHECK(c.valid());
  CHECK(c.wait(0) == nbt::app::Completion::kTimeout);
  pthread_t a, b;
  CHECK(pthread_create(&a, NULL, completion_waiter, &c) == 0);
  CHECK(pthread_create(&b, NULL, completion_waiter, &c) == 0);
  c.complete();
  CHECK(pthread_join(a, NULL) == 0);
  CHECK(pthread_join(b, NULL) == 0);
  CHECK(c.wait(0) == nbt::app::Completion::kCompleted);
  g_tests_run++;
}

int main() {
  test_completion();
  g_tests_run += video_tests();
  g_tests_run += accessory_tests();
  g_tests_run += car_link_tests();
  test_audio_mix();
  test_audio_mix_hold();
  test_resampler();
  test_audio_mix_prompts();
  test_audio_mix_prompts_in_the_mix();
  test_audio_mix_prompt_dropped();
  test_audio_mix_mic();
  test_audio_mix_steady();
  test_audio_mix_delay();
  test_audio_pace();
  test_audio_mix_levels();
  test_audio_mix_steps();
  test_audio_mix_fast_fail_and_nonblocking_close();
  test_gles2_matrix_and_batch();
  test_readers();
  test_input_mixer();
  test_back_gesture();
  test_parse_and_bridge();
  test_settings();
  test_lifecycle();
  test_bridge_16();
  test_diag();
  test_someip();
  test_dsi();
  test_companion();
  test_audio_mixer();
  test_audio_a2i();
  test_log();
  test_audio_route();
  test_audio_route_builds_again();
  test_child();
  test_host_keys();
  printf("ALL %d SDK UNIT TEST SUITES PASSED\n", g_tests_run);
  return 0;
}

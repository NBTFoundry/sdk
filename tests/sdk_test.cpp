// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/hud.hpp"
#include "nbt/app/clock.hpp"
#include <sys/socket.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sdk_test.hpp"

namespace {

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

/* Sends pad `pad`'s state on `fd` (bridge 1.23: byte 1 numbers the pad). */
void send_pad(int fd, unsigned pad, uint32_t sequence, uint32_t buttons, int16_t lx,
              uint8_t connected = 1) {
  nbt_gamepad_wire_state s;
  memset(&s, 0, sizeof(s));
  s.pad = static_cast<uint8_t>(pad);
  s.sequence = sequence;
  s.connected = connected;
  s.family = connected ? (pad ? NBT_GAMEPAD_FAMILY_DUALSHOCK4 : NBT_GAMEPAD_FAMILY_XBOX) : 0;
  s.buttons = buttons;
  s.lx = lx;
  uint8_t bytes[NBT_GAMEPAD_WIRE_SIZE];
  CHECK(nbt_gamepad_wire_encode(&s, bytes, sizeof(bytes)) == NBT_GAMEPAD_WIRE_SIZE);
  CHECK(bytes[1] == 1 + pad);
  CHECK(send(fd, bytes, sizeof(bytes), 0) == static_cast<ssize_t>(sizeof(bytes)));
}

struct PadDeliveries {
  unsigned count[NBT_GAMEPAD_PADS];
  uint32_t buttons[NBT_GAMEPAD_PADS];
};

void count_pad(void* context, const nbt_gamepad_wire_state& state) {
  PadDeliveries* d = static_cast<PadDeliveries*>(context);
  CHECK(state.pad < NBT_GAMEPAD_PADS);
  ++d->count[state.pad];
  d->buttons[state.pad] = state.buttons;
}

void test_two_pads() {
  /* Byte 1 numbers the pad: 1 or 2; 0 and 3 are refused. */
  uint8_t bytes[NBT_GAMEPAD_WIRE_SIZE];
  nbt_gamepad_wire_state st, back;
  memset(&st, 0, sizeof(st));
  st.connected = 1;
  st.pad = 1;
  CHECK(nbt_gamepad_wire_encode(&st, bytes, sizeof(bytes)) == 24 && bytes[1] == 2);
  CHECK(!nbt_gamepad_wire_decode(bytes, 24, &back) && back.pad == 1);
  bytes[1] = 0;
  CHECK(nbt_gamepad_wire_decode(bytes, 24, &back) < 0);
  bytes[1] = NBT_GAMEPAD_PADS + 1;
  CHECK(nbt_gamepad_wire_decode(bytes, 24, &back) < 0);
  st.pad = NBT_GAMEPAD_PADS;
  CHECK(nbt_gamepad_wire_encode(&st, bytes, sizeof(bytes)) < 0);

  /* The first pad's reader passes the second pad's states over, without
   * losing its own. */
  int fds[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
  nbt::gamepad::Input first;
  send_pad(fds[0], 0, 1, 0, 0);
  send_pad(fds[0], 1, 1, 0, 0);
  send_pad(fds[0], 0, 2, NBT_GAMEPAD_SOUTH, 0);
  send_pad(fds[0], 1, 2, NBT_GAMEPAD_EAST, 0);
  first.poll(fds[1], 10);
  CHECK(first.state().connected && first.state().pad == 0 &&
        first.state().buttons == NBT_GAMEPAD_SOUTH &&
        first.state().family == NBT_GAMEPAD_FAMILY_XBOX);

  /* Pads: each state to its pad, interleaved; a mixed pair keeps each family. */
  nbt::gamepad::Pads pads;
  PadDeliveries d;
  memset(&d, 0, sizeof(d));
  send_pad(fds[0], 0, 1, 0, 0);
  send_pad(fds[0], 1, 1, 0, 0);
  send_pad(fds[0], 1, 2, NBT_GAMEPAD_EAST, -20000);
  send_pad(fds[0], 0, 2, NBT_GAMEPAD_SOUTH, 9000);
  pads.poll(fds[1], 20, &count_pad, &d);
  CHECK(d.count[0] == 2 && d.count[1] == 2);
  CHECK(d.buttons[0] == NBT_GAMEPAD_SOUTH && d.buttons[1] == NBT_GAMEPAD_EAST);
  CHECK(pads.state(0).family == NBT_GAMEPAD_FAMILY_XBOX &&
        pads.state(1).family == NBT_GAMEPAD_FAMILY_DUALSHOCK4);
  CHECK(pads.state(1).pad == 1 && !pads.state(NBT_GAMEPAD_PADS).connected);

  /* merged(), for the menus: any pad's buttons, the stick pushed furthest. */
  nbt_gamepad_wire_state m = pads.merged();
  CHECK(m.connected && m.buttons == (NBT_GAMEPAD_SOUTH | NBT_GAMEPAD_EAST) && m.lx == -20000);
  CHECK(m.family == NBT_GAMEPAD_FAMILY_XBOX && m.pad == 0);

  /* The second pad unplugged: the first plays on, merged() is the first's. */
  send_pad(fds[0], 1, 3, 0, 0, 0);
  pads.poll(fds[1], 30, &count_pad, &d);
  CHECK(!pads.state(1).connected && pads.state(0).connected && d.count[1] == 3);
  m = pads.merged();
  CHECK(m.buttons == NBT_GAMEPAD_SOUTH && m.lx == 9000);

  /* A malformed datagram resets both pads. */
  send_pad(fds[0], 1, 4, 0, 0);
  pads.poll(fds[1], 40);
  CHECK(pads.state(1).connected);
  uint8_t junk[NBT_GAMEPAD_WIRE_SIZE];
  memset(junk, 0, sizeof(junk));
  CHECK(send(fds[0], junk, sizeof(junk), 0) == static_cast<ssize_t>(sizeof(junk)));
  pads.poll(fds[1], 50);
  CHECK(!pads.state(0).connected && !pads.state(1).connected && !pads.merged().connected);

  /* Each pad goes silent on its own: 500 ms without a state disconnects it. */
  send_pad(fds[0], 0, 10, 0, 0);
  send_pad(fds[0], 1, 10, 0, 0);
  pads.poll(fds[1], 100);
  send_pad(fds[0], 0, 11, 0, 0);
  pads.poll(fds[1], 550);
  memset(&d, 0, sizeof(d));
  pads.poll(fds[1], 601, &count_pad, &d);
  CHECK(pads.state(0).connected && !pads.state(1).connected && d.count[1] == 1 && !d.count[0]);
  close(fds[0]);
  close(fds[1]);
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
    const char* languages[] = {"en", "fr", "de", "it", "es", "zh", "ja",
                               "cs", "pl", "pt", "ru", "ko", "zh-TW"};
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
    /* Beat: heartbeats from a thread while the main loop is blocked, only
     * once ready was sent, and it stops with its scope. */
    {
      int p3[2], p4[2];
      CHECK(pipe(p3) == 0 && pipe(p4) == 0);
      CHECK(fcntl(p3[0], F_SETFL, O_NONBLOCK) == 0 && fcntl(p4[0], F_SETFL, O_NONBLOCK) == 0);
      const int l3 = open(lease_path, O_RDWR);
      const int l4 = open(lease_path, O_RDWR);
      CHECK(l3 >= 0 && l4 >= 0);
      char r3[16], l3s[16], r4[16], l4s[16];
      snprintf(r3, sizeof(r3), "%d", p3[1]);
      snprintf(l3s, sizeof(l3s), "%d", l3);
      snprintf(r4, sizeof(r4), "%d", p4[1]);
      snprintf(l4s, sizeof(l4s), "%d", l4);
      char* a3[] = {name, ready_flag, r3, lease_flag, l3s, NULL};
      char* a4[] = {name, ready_flag, r4, lease_flag, l4s, NULL};
      char buf[64];
      Lifecycle not_ready;
      CHECK(not_ready.init(5, a3) == 0);
      {
        const Lifecycle::Beat beat(not_ready);
        usleep(700000);
      }
      CHECK(read(p3[0], buf, sizeof(buf)) < 0 && errno == EAGAIN); /* no R before ready */
      Lifecycle ready_lc;
      CHECK(ready_lc.init(5, a4) == 0 && ready_lc.send_ready());
      CHECK(read(p4[0], buf, sizeof(buf)) == 1);
      {
        const Lifecycle::Beat beat(ready_lc);
        usleep(1300000); /* a load longer than the manager's 3 s deadline would starve it */
      }
      const ssize_t beats = read(p4[0], buf, sizeof(buf));
      CHECK(beats >= 3 && beats <= 7 && buf[0] == 'R'); /* every 250 ms */
      usleep(400000);
      CHECK(read(p4[0], buf, sizeof(buf)) < 0 && errno == EAGAIN); /* stopped with its scope */
      not_ready.close_fds();
      ready_lc.close_fds();
      close(p3[0]);
      close(p4[0]);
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
  /* Unchanged: the copy is kept as it is. Changed: replaced, by a whole one only. */
  const ino_t kept = st.st_ino;
  const struct timespec old_times[2] = {{1000, 0}, {1000, 0}};
  CHECK(utimensat(AT_FDCWD, copy, old_times, 0) == 0);
  CHECK(nbt_payload_extract(carrier, copy, &why) == 1);
  CHECK(stat(copy, &st) == 0 && st.st_ino == kept && st.st_mtime == 1000);
  f = fopen(copy, "r+b");
  CHECK(f != NULL && fputc('X', f) == 'X' && fclose(f) == 0);
  char beside[176];
  snprintf(beside, sizeof(beside), "%s.new", copy);
  struct rlimit room, none;
  CHECK(getrlimit(RLIMIT_FSIZE, &room) == 0);
  none = room;
  none.rlim_cur = 4; /* a disk that fills up while the new copy is written */
  void (*const was)(int) = signal(SIGXFSZ, SIG_IGN);
  CHECK(setrlimit(RLIMIT_FSIZE, &none) == 0);
  CHECK(nbt_payload_extract(carrier, copy, &why) == -1);
  CHECK(setrlimit(RLIMIT_FSIZE, &room) == 0);
  signal(SIGXFSZ, was);
  CHECK(stat(copy, &st) == 0 && st.st_size == static_cast<off_t>(size) && access(beside, F_OK));
  CHECK(nbt_payload_extract(carrier, copy, &why) == 1);
  f = fopen(copy, "rb");
  CHECK(f != NULL && fgetc(f) == body[0] && fclose(f) == 0 && access(beside, F_OK));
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

static void test_hud() {
  using nbt::app::Hud;
  Hud hud;
  CHECK(!hud.clear());
  int fd[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, fd) == 0);
  CHECK(fcntl(fd[0], F_SETFL, O_NONBLOCK) == 0 && hud.init(fd[0]));
  CHECK(!hud.features());
  nbt_hud_frame f = nbt_hud_make(NBT_HUD_FEATURES, nbt::app::monotonic_ms(), 0, 7);
  CHECK(send(fd[1], &f, sizeof(f), 0) == sizeof(f));
  CHECK(hud.features() == 7 && !(hud.features() & Hud::Map));
  CHECK(!hud.text("") && !hud.text("bad\nline") && !hud.text("\xc0\x80"));
  CHECK(!hud.instruments(-1, Hud::Unknown) && !hud.instruments(20001, Hud::First));
  CHECK(hud.instruments(3500, Hud::Third));
  CHECK(recv(fd[1], &f, sizeof(f), 0) == sizeof(f) && f.kind == NBT_HUD_DRIVE &&
        nbt_hud_number(f) == 3500 && f.detail == 6);
  CHECK(hud.guidance(Hud::Left, 250, "Rue René"));
  CHECK(recv(fd[1], &f, sizeof(f), 0) == sizeof(f) && f.kind == NBT_HUD_TURN &&
        !strcmp(f.label, "Rue René"));
  CHECK(hud.clear() && recv(fd[1], &f, sizeof(f), 0) == sizeof(f) && f.kind == NBT_HUD_CLEAR);
  uint8_t raster[NBT_HUD_BYTES] = {};
  Hud::Canvas canvas;
  CHECK(!canvas.box(160, 0, 1, 1, Hud::White));
  CHECK(canvas.line(159, 95, 0, 0, Hud::Cyan));
  CHECK(!hud.draw(canvas));
  f = nbt_hud_make(NBT_HUD_FEATURES, nbt::app::monotonic_ms(), 0, Hud::Graphics);
  CHECK(send(fd[1], &f, sizeof(f), 0) == sizeof(f));
  for (unsigned i = 1; i < 16; ++i) CHECK(canvas.box(i, i, 50, 45, Hud::Amber));
  CHECK(!canvas.line(1, 1, 2, 2, Hud::White));
  CHECK(hud.draw(canvas));
  CHECK(recv(fd[1], &f, sizeof(f), 0) == sizeof(f) && f.kind == NBT_HUD_DRAW &&
        nbt_hud_valid(f, nbt::app::monotonic_ms()));
  CHECK(!hud.map(raster, sizeof(raster)));
  f = nbt_hud_make(NBT_HUD_FEATURES, nbt::app::monotonic_ms(), 0, Hud::Map);
  CHECK(send(fd[1], &f, sizeof(f), 0) == sizeof(f));
  CHECK(!hud.map(raster, sizeof(raster) - 1));
  CHECK(hud.map(raster, sizeof(raster)));
  nbt_hud_packet packet;
  CHECK(recv(fd[1], &packet, sizeof(packet), 0) == sizeof(packet) &&
        packet.frame.kind == NBT_HUD_IMAGE);
  close(fd[0]);
  close(fd[1]);
}

int main() {
  test_hud();
  test_completion();
  g_tests_run += video_tests();
  g_tests_run += accessory_tests();
  g_tests_run += car_link_tests();
  g_tests_run += mix_tests();
  test_gles2_matrix_and_batch();
  test_readers();
  test_two_pads();
  test_input_mixer();
  test_back_gesture();
  test_parse_and_bridge();
  test_settings();
  test_lifecycle();
  g_tests_run += bridge_tests();
  test_log();
  g_tests_run += audio_tests();
  test_child();
  test_host_keys();
  printf("ALL %d SDK UNIT TEST SUITES PASSED\n", g_tests_run);
  return 0;
}

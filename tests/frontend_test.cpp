// SPDX-License-Identifier: MPL-2.0
/* Unit tests of the front end (libnbt-frontend), the files list and the
 * libretro host's core options. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "libretro.h"
#include "nbt/app/files.hpp"
#include "nbt/app/video.hpp"
#include "nbt/frontend/audio_queue.hpp"
#include "nbt/frontend/frame_video.hpp"
#include "nbt/frontend/hints.hpp"
#include "nbt/frontend/overlay.hpp"
#include "nbt/frontend/pixel_convert.hpp"
#include "nbt/frontend/pad_profiles.hpp"
#include "nbt/frontend/save_file.hpp"
#include "nbt/retro/core_options.hpp"

using namespace nbt;
using namespace nbt::frontend;

namespace {

int g_suites = 0;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

void temp_dir(char* path, size_t size) {
  snprintf(path, size, "/tmp/nbt-frontend-XXXXXX");
  CHECK(mkdtemp(path) != NULL);
}

void write_file(const char* dir, const char* name, const char* text) {
  char path[512];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  FILE* f = fopen(path, "wb");
  CHECK(f != NULL);
  fputs(text, f);
  fclose(f);
}

void test_audio_queue() {
  AudioQueue* q = new AudioQueue;
  q->configure(32000.0, 48000, 64);
  CHECK(q->target() == 2048);
  int16_t in[2 * 1000], out[2 * 600];
  for (int i = 0; i < 1000; ++i) in[2 * i] = in[2 * i + 1] = static_cast<int16_t>(i * 10);
  CHECK(q->push(in, 1000) == 1000 && q->fill() == 1000);
  q->render(out, 600); /* 600 device frames at 2/3 of a source frame each */
  CHECK(q->fill() >= 595 && q->fill() <= 605);
  /* A ramp stays a ramp after resampling. */
  for (int i = 1; i < 600; ++i) CHECK(out[2 * i] >= out[2 * (i - 1)]);
  CHECK(out[2 * 3] > out[0]);
  /* Empty: silence, counted. */
  q->clear();
  q->render(out, 10);
  CHECK(out[0] == 0 && out[19] == 0 && q->starved() == 10);
  /* Full: the rest is dropped and counted. */
  int16_t* big = new int16_t[2 * AudioQueue::kCapacity];
  memset(big, 0, sizeof(int16_t) * 2 * AudioQueue::kCapacity);
  CHECK(q->push(big, AudioQueue::kCapacity) == AudioQueue::kCapacity);
  CHECK(q->push(in, 10) == 0 && q->dropped() == 10);
  delete[] big;
  /* The default: 32 ms. Frames that come late three times: a quarter more,
   * up to 64 ms; a pause (100 ms empty, or clear) does not count. */
  q->configure(32000.0, 32000);
  CHECK(q->target() == 1024);
  for (int round = 0; round < 3; ++round) {
    CHECK(q->target() == 1024);
    CHECK(q->push(in, 300) == 300);
    q->render(out, 600); /* what is queued, then empty */
    CHECK(q->push(in, 300) == 300);
    q->render(out, 100); /* frames again: it was late */
  }
  CHECK(q->target() == 1280);
  q->clear();
  for (int round = 0; round < 4; ++round) { /* pauses */
    CHECK(q->push(in, 300) == 300);
    q->render(out, 400);
    for (int i = 0; i < 6; ++i) q->render(out, 600); /* 112 ms empty */
    CHECK(q->push(in, 300) == 300);
    q->render(out, 100);
    q->clear();
    q->render(out, 100);
  }
  CHECK(q->target() == 1280);
  for (int round = 0; round < 40; ++round) { /* never beyond 64 ms */
    CHECK(q->push(in, 300) == 300);
    q->render(out, 400);
  }
  CHECK(q->target() == 2048);
  delete q;
  ++g_suites;
}

/* A SNES-like layout, the actions RETRO_DEVICE_ID_JOYPAD_*. */
const Binding kXboxButtons[] = {{NBT_GAMEPAD_SOUTH, RETRO_DEVICE_ID_JOYPAD_B},
                                {NBT_GAMEPAD_EAST, RETRO_DEVICE_ID_JOYPAD_A},
                                {NBT_GAMEPAD_UP, RETRO_DEVICE_ID_JOYPAD_UP},
                                {NBT_GAMEPAD_VIEW, RETRO_DEVICE_ID_JOYPAD_SELECT},
                                {NBT_GAMEPAD_MENU, RETRO_DEVICE_ID_JOYPAD_START}};
const PadProfile kXbox = {kXboxButtons,
                          sizeof(kXboxButtons) / sizeof(kXboxButtons[0]),
                          RETRO_DEVICE_ID_JOYPAD_UP,
                          RETRO_DEVICE_ID_JOYPAD_DOWN,
                          RETRO_DEVICE_ID_JOYPAD_LEFT,
                          RETRO_DEVICE_ID_JOYPAD_RIGHT,
                          RETRO_DEVICE_ID_JOYPAD_L,
                          RETRO_DEVICE_ID_JOYPAD_R,
                          NBT_GAMEPAD_VIEW | NBT_GAMEPAD_MENU,
                          NBT_GAMEPAD_GUIDE};
const Binding kSonyButtons[] = {{NBT_GAMEPAD_SOUTH, RETRO_DEVICE_ID_JOYPAD_Y}};
const PadProfile kSony = {kSonyButtons, 1,         kNoAction, kNoAction, kNoAction,
                          kNoAction,    kNoAction, kNoAction, 0,         NBT_GAMEPAD_GUIDE};
const Binding kKeys[] = {{NBT_CONTROLLER_PUSH, RETRO_DEVICE_ID_JOYPAD_A},
                         {NBT_CONTROLLER_TILT_UP, RETRO_DEVICE_ID_JOYPAD_UP}};
const ControllerProfile kController = {kKeys,
                                       2,
                                       RETRO_DEVICE_ID_JOYPAD_L,
                                       RETRO_DEVICE_ID_JOYPAD_R,
                                       150,
                                       RETRO_DEVICE_ID_JOYPAD_B,
                                       NBT_CONTROLLER_MENU};
const Binding kHostKeys[] = {{'x', RETRO_DEVICE_ID_JOYPAD_A}};
const KeyboardProfile kKeyboard = {kHostKeys, 1, app::kHostKeyEscape};

struct Edges : public app::InputSink {
  int downs, ups;
  Edges() : downs(0), ups(0) {}
  void on_action(const app::InputAction& a) {
    if (a.type == app::InputAction::kKeyDown) ++downs;
    if (a.type == app::InputAction::kKeyUp) ++ups;
  }
};

nbt_gamepad_wire_state pad(uint32_t buttons, uint8_t family) {
  nbt_gamepad_wire_state s;
  memset(&s, 0, sizeof(s));
  s.connected = 1;
  s.family = family;
  s.buttons = buttons;
  return s;
}

void test_pad_mapper() {
  Profiles profiles;
  memset(&profiles, 0, sizeof(profiles));
  profiles.pad[0] = &kXbox;
  profiles.pad[NBT_GAMEPAD_FAMILY_DUALSHOCK4] = &kSony;
  profiles.controller = &kController;
  profiles.keyboard = &kKeyboard;
  PadMapper* m = new PadMapper(profiles);
  Edges edges;
  m->set_sink(&edges);
  CHECK(m->pad_family() == -1);
  /* An Xbox pad: by position, south is B, east is A. */
  m->gamepad(pad(NBT_GAMEPAD_SOUTH, NBT_GAMEPAD_FAMILY_XBOX), 0);
  CHECK(m->take_pad_change() && !m->take_pad_change());
  CHECK(m->pad_family() == NBT_GAMEPAD_FAMILY_XBOX);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_B) && !m->held(RETRO_DEVICE_ID_JOYPAD_A));
  /* The stick and the triggers, with hysteresis. */
  nbt_gamepad_wire_state s = pad(0, NBT_GAMEPAD_FAMILY_XBOX);
  s.ly = 20000;
  s.rt = 40000;
  m->gamepad(s, 1);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_UP) && m->held(RETRO_DEVICE_ID_JOYPAD_R));
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_B));
  s.ly = 14000;
  s.rt = 15000;
  m->gamepad(s, 2);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_UP) && m->held(RETRO_DEVICE_ID_JOYPAD_R));
  s.ly = 0;
  s.rt = 0;
  m->gamepad(s, 3);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_UP) && !m->held(RETRO_DEVICE_ID_JOYPAD_R));
  /* Two sources hold one action: it stays held until both let go. */
  m->gamepad(pad(NBT_GAMEPAD_UP, NBT_GAMEPAD_FAMILY_XBOX), 4);
  nbt_controller_wire_state c;
  memset(&c, 0, sizeof(c));
  c.connected = 1;
  c.keys = NBT_CONTROLLER_TILT_UP;
  controller::Event e = {NBT_CONTROLLER_TILT_UP, 0, 0};
  m->controller(c, e, 5);
  const int downs = edges.downs;
  m->gamepad(pad(0, NBT_GAMEPAD_FAMILY_XBOX), 6);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_UP) && edges.downs == downs);
  c.keys = 0;
  e.pressed = 0;
  e.released = NBT_CONTROLLER_TILT_UP;
  m->controller(c, e, 7);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_UP));
  /* The menu chord, once; Guide alone too. */
  m->gamepad(pad(NBT_GAMEPAD_VIEW, NBT_GAMEPAD_FAMILY_XBOX), 8);
  CHECK(m->poll(8) == kCommandNone);
  m->gamepad(pad(NBT_GAMEPAD_VIEW | NBT_GAMEPAD_MENU, NBT_GAMEPAD_FAMILY_XBOX), 9);
  CHECK(m->poll(9) == kCommandMenu && m->poll(10) == kCommandNone);
  m->gamepad(pad(NBT_GAMEPAD_GUIDE, NBT_GAMEPAD_FAMILY_XBOX), 11);
  CHECK(m->poll(11) == kCommandMenu);
  /* A DualShock 4: its own profile at once; nothing of the Xbox one held. */
  m->gamepad(pad(NBT_GAMEPAD_SOUTH, NBT_GAMEPAD_FAMILY_DUALSHOCK4), 12);
  CHECK(m->take_pad_change() && m->pad_family() == NBT_GAMEPAD_FAMILY_DUALSHOCK4);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_Y) && !m->held(RETRO_DEVICE_ID_JOYPAD_B));
  /* Unplugged: everything released. */
  nbt_gamepad_wire_state gone;
  memset(&gone, 0, sizeof(gone));
  m->gamepad(gone, 13);
  CHECK(m->take_pad_change() && m->pad_family() == -1 && !m->held(RETRO_DEVICE_ID_JOYPAD_Y));
  /* The knob pulses its action per detent. */
  c.keys = 0;
  controller::Event turn = {0, 0, 2};
  m->controller(c, turn, 100);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_R));
  m->poll(399);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_R));
  m->poll(400);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_R));
  /* BACK: a tap holds B briefly; a hold is the menu, a long hold quits. */
  controller::Event none = {0, 0, 0};
  c.keys = NBT_CONTROLLER_BACK;
  m->controller(c, none, 1000);
  c.keys = 0;
  m->controller(c, none, 1100);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_B));
  m->poll(1300);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_B));
  c.keys = NBT_CONTROLLER_BACK;
  m->controller(c, none, 2000);
  CHECK(m->poll(2700) == kCommandMenu);
  CHECK(m->poll(3500) == kCommandQuit);
  c.keys = 0;
  m->controller(c, none, 3600);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_B)); /* a hold is no tap */
  /* MENU opens the menu; the keyboard plays and opens it too. */
  controller::Event menu = {NBT_CONTROLLER_MENU, 0, 0};
  c.keys = NBT_CONTROLLER_MENU;
  m->controller(c, menu, 4000);
  CHECK(m->poll(4000) == kCommandMenu);
  m->host_key('x', true);
  CHECK(m->held(RETRO_DEVICE_ID_JOYPAD_A));
  m->host_key('x', false);
  m->host_key(app::kHostKeyEscape, true);
  CHECK(!m->held(RETRO_DEVICE_ID_JOYPAD_A) && m->poll(4001) == kCommandMenu);
  m->release_all();
  CHECK(edges.downs == edges.ups);
  /* BACK held for the menu, released in the menu (unseen here): no quit later. */
  c.keys = NBT_CONTROLLER_BACK;
  m->controller(c, none, 5000);
  CHECK(m->poll(5700) == kCommandMenu);
  m->release_all();
  CHECK(m->poll(6500) == kCommandNone);
  delete m;
  ++g_suites;
}

void test_hints() {
  CHECK(!strcmp(pad_button_name(NBT_GAMEPAD_FAMILY_XBOX, NBT_GAMEPAD_SOUTH), "A"));
  CHECK(!strcmp(pad_button_name(NBT_GAMEPAD_FAMILY_DUALSHOCK4, NBT_GAMEPAD_EAST), "Circle"));
  CHECK(!strcmp(pad_button_name(NBT_GAMEPAD_FAMILY_DUALSENSE, NBT_GAMEPAD_VIEW), "Create"));
  CHECK(!strcmp(pad_button_name(NBT_GAMEPAD_FAMILY_DUALSHOCK4, NBT_GAMEPAD_VIEW), "Share"));
  CHECK(!strcmp(pad_button_name(0, 3u), "?")); /* not one button */
  CHECK(!strcmp(controller_key_name(NBT_CONTROLLER_FAVOURITE(2)), "Favourite 3"));
  CHECK(!strcmp(confirm_name(-1), "Push") && !strcmp(cancel_name(NBT_GAMEPAD_FAMILY_XBOX), "B"));
  CHECK(!strcmp(input_name(NBT_GAMEPAD_FAMILY_DUALSENSE), "DualSense"));
  ++g_suites;
}

void test_save_file() {
  char dir[64], path[128];
  temp_dir(dir, sizeof(dir));
  snprintf(path, sizeof(path), "%s/save", dir);
  CHECK(save_file_write(path, "hello", 5));
  size_t size = 0;
  char* data = static_cast<char*>(save_file_read(path, 16, &size));
  CHECK(data && size == 5 && !memcmp(data, "hello", 5));
  free(data);
  CHECK(!save_file_read(path, 4, &size)); /* larger than allowed */
  char exact[5];
  CHECK(save_file_read_into(path, exact, 5) && !memcmp(exact, "hello", 5));
  char wrong[6] = "xxxxx";
  CHECK(!save_file_read_into(path, wrong, 6) && wrong[0] == 'x');
  char link[128];
  snprintf(link, sizeof(link), "%s/link", dir);
  CHECK(!symlink(path, link) && !save_file_read(link, 16, &size)); /* not followed */
  struct stat st;
  CHECK(!stat(path, &st) && (st.st_mode & 0777) == 0600);
  char next[160];
  snprintf(next, sizeof(next), "%s.next", path);
  CHECK(access(next, F_OK) != 0);
  unlink(link);
  unlink(path);
  rmdir(dir);
  ++g_suites;
}

static void count_idle(void* context) {
  ++*static_cast<int*>(context);
}

/* Saves written off the caller's thread: the last one submitted for a file
 * is what the file holds, finish() waits and tells of a failure. */
void test_save_writer() {
  char dir[] = "/tmp/nbt-frontend-writer-XXXXXX";
  CHECK(mkdtemp(dir) != NULL);
  char card[96], state[96], nowhere[128];
  snprintf(card, sizeof(card), "%s/game.srm", dir);
  snprintf(state, sizeof(state), "%s/game.state1", dir);
  snprintf(nowhere, sizeof(nowhere), "%s/missing/game.srm", dir);
  {
    nbt::frontend::SaveWriter writer;
    CHECK(!writer.busy() && writer.finish(NULL, NULL));
    CHECK(!writer.submit(card, NULL, 4) && !writer.submit(NULL, "x", 1) &&
          !writer.submit(card, "x", 0));
    static char big[1 << 20];
    for (int round = 0; round < 20; ++round) {
      memset(big, 'a' + round, sizeof(big));
      CHECK(writer.submit(card, big, sizeof(big))); /* the caller's bytes are free again */
      memset(big, '!', sizeof(big));
    }
    CHECK(writer.submit(state, "state", 5)); /* another file: after the card */
    int idles = 0;
    CHECK(writer.finish(&count_idle, &idles) && !writer.busy());
    size_t size = 0;
    char* data = static_cast<char*>(save_file_read(card, sizeof(big), &size));
    CHECK(data && size == sizeof(big) && data[0] == 'a' + 19 && data[size - 1] == 'a' + 19);
    free(data);
    char five[5];
    CHECK(save_file_read_into(state, five, 5) && !memcmp(five, "state", 5));
    /* A folder that is not there: told by finish(), once. */
    CHECK(writer.submit(nowhere, "x", 1));
    CHECK(!writer.finish(NULL, NULL) && writer.finish(NULL, NULL));
    /* Left to the destructor: written before it returns. */
    CHECK(writer.submit(state, "later", 5));
  }
  char five[5];
  CHECK(save_file_read_into(state, five, 5) && !memcmp(five, "later", 5));
  unlink(card);
  unlink(state);
  rmdir(dir);
}

void test_file_list() {
  char dir[64], sub[128], link[128];
  temp_dir(dir, sizeof(dir));
  write_file(dir, "b game.sfc", "b");
  write_file(dir, "A game.SFC", "aa");
  write_file(dir, "c.smc", "ccc");
  write_file(dir, "notes.txt", "x");
  write_file(dir, ".hidden.sfc", "x");
  snprintf(sub, sizeof(sub), "%s/folder.sfc", dir);
  CHECK(!mkdir(sub, 0700));
  snprintf(link, sizeof(link), "%s/link.sfc", dir);
  CHECK(!symlink("c.smc", link));
  static const char* const kExtensions[] = {"sfc", "smc", NULL};
  app::FileList* list = new app::FileList;
  CHECK(list->load(dir, kExtensions) && list->count() == 3);
  CHECK(!strcmp(list->at(0).name, "A game.SFC") && !strcmp(list->at(1).name, "b game.sfc") &&
        !strcmp(list->at(2).name, "c.smc") && list->at(2).size == 3);
  CHECK(list->find("c.smc") == 2 && list->find("notes.txt") == -1);
  size_t size = 0;
  char* data = static_cast<char*>(list->read(0, 16, &size));
  CHECK(data && size == 2 && data[0] == 'a');
  free(data);
  CHECK(!list->read(2, 2, &size)); /* too large */
  CHECK(list->load(dir, NULL) && list->count() == 4);
  CHECK(!list->load("/nonexistent/folder", kExtensions) && list->count() == 0);
  CHECK(app::file_name_valid("x.sfc") && !app::file_name_valid("x") &&
        !app::file_name_valid("a/b.c"));
  /* UTF-8 characters, as NBT Manager stores them; not Latin-1 or broken UTF-8. */
  CHECK(app::file_name_valid("Pok\xc3\xa9mon.sfc") &&
        app::file_name_valid("\xe3\x83\x9d\xe3\x82\xb1.sfc") &&
        !app::file_name_valid("Pok\xe9mon.sfc") && !app::file_name_valid("a\xc3.sfc") &&
        !app::file_name_valid("a\xc0\xaf.sfc") && !app::file_name_valid("a\xc2\x85.sfc"));
  /* Game folders (`|folders`): one entry each, opened at their main file. */
  char game[160], other[160], loose[160];
  snprintf(game, sizeof(game), "%s/Tekken 3", dir);
  snprintf(other, sizeof(other), "%s/No main", dir);
  CHECK(!mkdir(game, 0700) && !mkdir(other, 0700));
  write_file(game, "Tekken 3 (Track 2).bin", "22");
  write_file(game, "Tekken 3 (Track 1).bin", "1");
  write_file(game, "Tekken 3.cue", "cue");
  write_file(other, "readme.txt", "x");
  snprintf(loose, sizeof(loose), "%s/Loose.bin", dir);
  write_file(dir, "Loose.bin", "4444");
  static const char* const kDiscs[] = {"cue", "bin", NULL};
  static const char* const kMains[] = {"m3u", "cue", "bin", NULL};
  CHECK(list->load(dir, kDiscs) && list->count() == 1); /* no folders without mains */
  CHECK(list->load(dir, kDiscs, kMains) && list->count() == 2);
  CHECK(!strcmp(list->at(0).name, "Loose.bin") && !list->at(0).file[0]);
  CHECK(!strcmp(list->at(1).name, "Tekken 3") && !strcmp(list->at(1).file, "Tekken 3.cue") &&
        list->at(1).size == 6);
  char opened[256];
  CHECK(list->path(1, opened, sizeof(opened)) && strstr(opened, "/Tekken 3/Tekken 3.cue"));
  data = static_cast<char*>(list->read(1, 16, &size));
  CHECK(data && size == 3 && !memcmp(data, "cue", 3));
  free(data);
  static const char* const kBinsOnly[] = {"m3u", "bin", NULL};
  CHECK(list->load(dir, kDiscs, kBinsOnly) && !strcmp(list->at(1).file, "Tekken 3 (Track 1).bin"));
  const char* inner[] = {"Tekken 3/Tekken 3 (Track 2).bin", "Tekken 3/Tekken 3 (Track 1).bin",
                         "Tekken 3/Tekken 3.cue", "No main/readme.txt", "Loose.bin"};
  for (size_t i = 0; i < 5; ++i) {
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", dir, inner[i]);
    unlink(path);
  }
  rmdir(game);
  rmdir(other);
  unlink(link);
  rmdir(sub);
  const char* names[] = {"b game.sfc", "A game.SFC", "c.smc", "notes.txt", ".hidden.sfc"};
  for (size_t i = 0; i < 5; ++i) {
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
    unlink(path);
  }
  rmdir(dir);
  delete list;
  ++g_suites;
}

void test_core_options() {
  static const char* const kRegion[] = {"auto", "auto", "ntsc", "NTSC", "pal", "PAL", NULL};
  static const char* const kBogus[] = {"on", "not-listed", NULL};
  const retro::VariableMap maps[] = {{"region", "core_region", kRegion},
                                     {"turbo", "core_turbo", kBogus}};
  const struct retro_variable declared[] = {{"core_region", "Region; auto|NTSC|PAL"},
                                            {"core_turbo", "Turbo; disabled|enabled"},
                                            {"core_bad", "no semicolon"},
                                            {NULL, NULL}};
  retro::CoreOptions* o = new retro::CoreOptions;
  o->set_maps(maps, 2);
  o->declare(declared);
  CHECK(o->count() == 2 && o->take_update() && !o->take_update());
  CHECK(!strcmp(o->get("core_region"), "auto") && !o->get("core_bad") && !o->get("missing"));
  app::Settings s;
  CHECK(s.set("region", "pal") && s.set("turbo", "on"));
  o->apply(s);
  CHECK(!strcmp(o->get("core_region"), "PAL") && o->take_update());
  CHECK(!strcmp(o->get("core_turbo"), "disabled")); /* a value the core does not list: never */
  o->apply(s);
  CHECK(!o->take_update());
  delete o;
  ++g_suites;
}

void test_placement() {
  /* The panel's 1440x540 and a SNES frame of 256x224. */
  FrameOptions o = {kAspectDisplay, kFilterSharp, 4.0f / 3.0f};
  int x, y, w, h;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 720 && h == 540 && x == 360 && y == 0);
  o.aspect = kAspectInteger;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 512 && h == 448 && y == 46);
  o.aspect = kAspectStretch;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 1440 && h == 540);
  /* A vertical arcade game: the frame turned a quarter, shown at 3:4; at an
   * integer scale its height runs across. */
  o.aspect = kAspectDisplay;
  o.display_aspect = 3.0f / 4.0f;
  o.rotation = 1;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 405 && h == 540 && x == 517 && y == 0);
  o.aspect = kAspectInteger;
  o.rotation = 3;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 448 && h == 512 && y == 14);
  /* Its own shape, unturned and turned. */
  o.aspect = kAspectDisplay;
  o.display_aspect = 0.0f;
  o.rotation = 2;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 617 && h == 540);
  o.rotation = 1;
  FrameVideo::place(1440, 540, 256, 224, o, &x, &y, &w, &h);
  CHECK(w == 473 && h == 540);
  ++g_suites;
}

}  // namespace

/* Every 15-bit colour, at each position of a NEON step and past its end. */
void test_pixel_convert() {
  static uint16_t in[65536 + 16], out[65536 + 16];
  for (unsigned i = 0; i < 65536 + 16; ++i) in[i] = static_cast<uint16_t>(i * 40503u >> 3);
  for (size_t start = 0; start < 9; ++start) {
    const size_t count = 65536 + 7 - start;
    memset(out, 0xa5, sizeof(out));
    nbt::frontend::rgb1555_to_565(in + start, out + start, count);
    bool same = out[start + count] == 0xa5a5; /* nothing past the end */
    for (size_t i = 0; i < count; ++i) {
      const unsigned v = in[start + i], g = (v >> 5) & 31u;
      const unsigned want = ((v >> 10) & 31u) << 11 | (g << 1 | g >> 4) << 5 | (v & 31u);
      same = same && out[start + i] == want;
    }
    CHECK(same);
  }
}

namespace {
/* Without GL (the original NBT): the overlay blends into the application's
 * pixels, clipped; FrameVideo keeps each frame packed, 1555 as 565. */
void test_cpu_drawing() {
#if NBT_VIDEO_CPU_FRAMES
  uint32_t px[6 * 10];
  for (int i = 0; i < 6 * 10; ++i) px[i] = 0xff0000ffu;  // blue
  Overlay overlay;
  overlay.begin_pixels(px, 4, 10, 6 * 4);  // 4 wide, rows 6 apart
  overlay.box(-2, -2, 4, 4, 0xff000080u);  // red at half: the top left 2x2
  overlay.box(3, 0, 10, 1, 0x00ff00ffu);   // green, clipped to column 3
  overlay.box(0, 5, 4, 1, 0xffffff00u);    // alpha 0: nothing
  overlay.text(0, 2, 1, "!", 0xffffffffu); // '!': lit at column 3 of its rows
  overlay.end();
  CHECK(px[0] == 0xff80007fu && px[6 + 1] == 0xff80007fu);
  CHECK(px[2] == 0xff0000ffu && px[6 * 2] == 0xff0000ffu);
  CHECK(px[3] == 0xff00ff00u && px[4] == 0xff0000ffu);  // past the width: untouched
  CHECK(px[6 * 5] == 0xff0000ffu);
  CHECK(px[6 * 2 + 3] == 0xffffffffu && px[6 * 2 + 2] == 0xff0000ffu);
  overlay.box(0, 0, 1, 1, 0xffffffffu);  // after end(): nothing
  CHECK(px[0] == 0xff80007fu);

  FrameVideo video;
  const void* pixels = NULL;
  int w = 0, h = 0;
  size_t pitch = 0;
  app::PixelLayout layout = app::kPixelsXrgb8888;
  CHECK(!video.cpu_frame(&pixels, &w, &h, &pitch, &layout));
  CHECK(video.init_cpu() && video.ready());
  CHECK(!video.cpu_frame(&pixels, &w, &h, &pitch, &layout));  // no frame yet
  const uint16_t in[2 * 4] = {0x7c00, 0x03e0, 0xdead, 0xdead, 0x001f, 0x7fff, 0xdead, 0xdead};
  CHECK(video.upload(in, 2, 2, 8, k0rgb1555));
  CHECK(video.cpu_frame(&pixels, &w, &h, &pitch, &layout));
  CHECK(w == 2 && h == 2 && pitch == 4 && layout == app::kPixelsRgb565);
  const uint16_t* out = static_cast<const uint16_t*>(pixels);
  CHECK(out[0] == 0xf800 && out[1] == 0x07e0 && out[2] == 0x001f && out[3] == 0xffff);
  const uint32_t wide[3] = {1, 2, 3};
  CHECK(video.upload(wide, 1, 3, 4, kXrgb8888));
  CHECK(video.cpu_frame(&pixels, &w, &h, &pitch, &layout));
  CHECK(w == 1 && h == 3 && pitch == 4 && layout == app::kPixelsXrgb8888);
  CHECK(static_cast<const uint32_t*>(pixels)[2] == 3);
  CHECK(!video.upload(wide, 2, 1, 4, kXrgb8888));  // pitch shorter than a row
  CHECK(!video.upload(wide, FrameVideo::kMaxWidth + 1, 1, 8192, kXrgb8888));
  video.shutdown();
  CHECK(!video.ready() && !video.cpu_frame(&pixels, &w, &h, &pitch, &layout));
  ++g_suites;
#endif
}


}  // namespace

int main() {
  test_pixel_convert();
  test_audio_queue();
  test_pad_mapper();
  test_hints();
  test_save_file();
  test_save_writer();
  test_file_list();
  test_core_options();
  test_placement();
  test_cpu_drawing();
  printf("ALL %d FRONT END TEST SUITES PASSED\n", g_suites);
  return 0;
}

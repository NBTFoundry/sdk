// SPDX-License-Identifier: MPL-2.0
// The SDK's audio unit tests: the mixer library, A2I and the audio route.
#include "sdk_test.hpp"

namespace {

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
  /* A guidance prompt that ended while the route was built is not built again:
   * it would keep the car's volume control on the navigation volume. */
  const uint16_t speaking[] = {0x1c1, 0xc7, 0x58}, over[] = {0x1c1, 0x1d0};
  CHECK(AudioRoute::displaced(speaking, 3, over, 2, 0x1d0, out, 4) == 1 && out[0] == 0xc7);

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

}  // namespace

int audio_tests() {
  test_audio_mixer();
  test_audio_a2i();
  test_audio_route();
  test_audio_route_builds_again();
  return g_tests_run;
}

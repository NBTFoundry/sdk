// SPDX-License-Identifier: MPL-2.0
// The unit tests of NBT Manager's mixer and its clients.
#include "sdk_test.hpp"

namespace {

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

}  // namespace

int mix_tests() {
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
  return g_tests_run;
}

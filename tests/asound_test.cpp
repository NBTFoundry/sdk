// SPDX-License-Identifier: MPL-2.0
/* nbt-asound.so's code on a host: its queue, rate conversion and audio
 * connection wish, then libasound's playback API played into NBT Manager's
 * mixer, which writes what it plays to a file (NBT_MIX_CAPTURE).
 * make test-asound: needs the toolchain's QNX <sys/asoundlib.h>. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/asoundlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include "../asound/asound_queue.hpp"
#include "nbt/app/audio_mix.hpp"
#include "nbt/app/clock.hpp"
#include "test_port.hpp"

using nbt::asound::FrameQueue;
using nbt::asound::QuietRoute;

namespace {

int g_tests_run = 0;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

void put_s16(uint8_t* p, int16_t v) {
  p[0] = static_cast<uint8_t>(static_cast<uint16_t>(v));
  p[1] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
}

void test_quiet_route() {
  QuietRoute r;
  CHECK(!r.update(false, 1000) && !r.wanted());
  CHECK(r.update(true, 1000) && r.wanted());
  CHECK(!r.update(true, 2000));
  CHECK(!r.update(false, 2000 + nbt::asound::kQuietMs - 1) && r.wanted());
  CHECK(r.update(false, 2000 + nbt::asound::kQuietMs) && !r.wanted());
  CHECK(r.update(true, 50000) && r.wanted());
  uint8_t s[6];
  put_s16(s, 64);
  put_s16(s + 2, -64);
  put_s16(s + 4, 0);
  CHECK(!nbt::asound::audible(s, sizeof(s)));
  put_s16(s + 4, -65);
  CHECK(nbt::asound::audible(s, sizeof(s)));
  CHECK(nbt::asound::audible(s + 4, 2));
  CHECK(!nbt::asound::audible(s + 4, 1)); /* half a sample is none */
  g_tests_run++;
}

void test_queue() {
  FrameQueue q;
  CHECK(!q.reset(16, 3, 44100, 44100));
  CHECK(q.reset(18, 2, 44100, 44100) && q.capacity() == 16); /* whole frames */
  uint8_t in[24];
  for (int k = 0; k < 6; ++k) {
    put_s16(in + 4 * k, static_cast<int16_t>(k + 1));
    put_s16(in + 4 * k + 2, static_cast<int16_t>(-(k + 1)));
  }
  CHECK(q.put(in, 3) == 0);
  CHECK(q.put(in, sizeof(in)) == 16 && q.room() == 0);
  int16_t out[12];
  CHECK(q.take(out, 6) == 4);
  for (int k = 0; k < 4; ++k) CHECK(out[2 * k] == k + 1 && out[2 * k + 1] == -(k + 1));
  CHECK(out[8] == 0 && out[11] == 0);
  /* Around the end of the ring. */
  CHECK(q.put(in, 12) == 12);
  CHECK(q.take(out, 2) == 2 && out[0] == 1 && out[2] == 2);
  CHECK(q.put(in + 12, 8) == 8 && q.used() == 12);
  CHECK(q.take(out, 3) == 3 && out[0] == 3 && out[2] == 4 && out[4] == 5);
  /* Mono plays on both sides. */
  CHECK(q.reset(8, 1, 44100, 44100));
  put_s16(in, 5);
  put_s16(in + 2, 7);
  CHECK(q.put(in, 4) == 4 && q.take(out, 2) == 2);
  CHECK(out[0] == 5 && out[1] == 5 && out[2] == 7 && out[3] == 7);
  /* Converted: twice the frames at twice the rate, levels between. */
  std::vector<uint8_t> ramp(4 * 100);
  for (int k = 0; k < 100; ++k) {
    put_s16(&ramp[4 * k], static_cast<int16_t>(100 * k));
    put_s16(&ramp[4 * k + 2], 1000);
  }
  CHECK(q.reset(ramp.size(), 2, 22050, 44100) && q.put(&ramp[0], ramp.size()) == ramp.size());
  std::vector<int16_t> up(2 * 220);
  const int got = q.take(&up[0], 220);
  CHECK(got >= 196 && got <= 200);
  for (int i = 0; i < got; ++i) {
    CHECK(up[2 * i] == 50 * i && up[2 * i + 1] == 1000);
  }
  CHECK(up[2 * 219] == 0); /* then silence */
  /* Down: 48000 to 44100 takes 441 of every 480. */
  std::vector<uint8_t> flat(4 * 480);
  for (int k = 0; k < 480; ++k) {
    put_s16(&flat[4 * k], 700);
    put_s16(&flat[4 * k + 2], -700);
  }
  CHECK(q.reset(flat.size(), 2, 48000, 44100) && q.put(&flat[0], flat.size()) == flat.size());
  std::vector<int16_t> down(2 * 450);
  const int fewer = q.take(&down[0], 450);
  CHECK(fewer >= 438 && fewer <= 441);
  for (int i = 0; i < fewer; ++i) CHECK(down[2 * i] == 700 && down[2 * i + 1] == -700);
  g_tests_run++;
}

struct Mixer {
  char capture[32];
  char address[32];
  pid_t pid;
};

void start_mixer(Mixer* m, int port) {
  strcpy(m->capture, "/tmp/nbt-asound-XXXXXX");
  const int fd = mkstemp(m->capture);
  CHECK(fd >= 0);
  close(fd);
  snprintf(m->address, sizeof(m->address), "127.0.0.1:%d", port);
  m->pid = fork();
  CHECK(m->pid >= 0);
  if (m->pid == 0) {
    setenv("NBT_MIX_CAPTURE", m->capture, 1);
    _exit(nbt::app::mix_serve(m->address, 300));
  }
  int rate = 0, probe = -1;
  for (int i = 0; i < 100 && probe < 0; ++i) { /* until it listens */
    bool pull = true;
    probe = nbt::app::mix_connect(m->address, &rate, &pull);
    if (probe < 0) usleep(20000);
  }
  CHECK(probe >= 0 && rate == nbt::app::kMixRate);
  close(probe);
  setenv("NBT_AUDIO_MIXER", m->address, 1);
}

/* The frames the mixer played, once it ended. */
std::vector<int16_t> end_mixer(Mixer* m) {
  unsetenv("NBT_AUDIO_MIXER");
  int status = -1;
  CHECK(waitpid(m->pid, &status, 0) == m->pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
  std::vector<int16_t> frames;
  FILE* in = fopen(m->capture, "rb");
  CHECK(in != NULL);
  int16_t lr[2];
  while (fread(lr, 4, 1, in) == 1) {
    frames.push_back(lr[0]);
    frames.push_back(lr[1]);
  }
  fclose(in);
  unlink(m->capture);
  char t0[48];
  snprintf(t0, sizeof(t0), "%s.t0", m->capture);
  unlink(t0);
  return frames;
}

/* Frames at `level` on both sides, and whether they came without a gap. */
size_t count_level(const std::vector<int16_t>& mix, int16_t level, bool* steady) {
  size_t count = 0, first = mix.size(), last = 0;
  for (size_t i = 0; i + 1 < mix.size(); i += 2) {
    if (mix[i] != level || mix[i + 1] != level) continue;
    if (first == mix.size()) first = i;
    last = i;
    ++count;
  }
  *steady = count && (last - first) / 2 + 1 == count;
  return count;
}

void params_for(snd_pcm_channel_params_t* p, int rate, int voices, int frag, int frags) {
  memset(p, 0, sizeof(*p));
  p->channel = SND_PCM_CHANNEL_PLAYBACK;
  p->mode = SND_PCM_MODE_BLOCK;
  p->start_mode = SND_PCM_START_FULL;
  p->stop_mode = SND_PCM_STOP_STOP;
  p->buf.block.frag_size = frag;
  p->buf.block.frags_min = 1;
  p->buf.block.frags_max = frags;
  p->format.interleave = 1;
  p->format.format = SND_PCM_SFMT_S16_LE;
  p->format.rate = rate;
  p->format.voices = voices;
}

/* As NBT-AAD-like programs use it: info, params, setup, prepare, blocking
 * writes of a fragment, flush and close. Every frame plays, in order, paced
 * by the output. */
void test_mixer_playback(int port) {
  Mixer m;
  start_mixer(&m, port);
  snd_pcm_t* pcm = NULL;
  snd_pcm_t* other = NULL;
  int card = -1, device = -1;
  CHECK(snd_pcm_open_preferred(&pcm, &card, &device, SND_PCM_OPEN_PLAYBACK) == 0);
  CHECK(pcm && card == 0 && device == 0);
  CHECK(snd_pcm_open(&other, 0, 0, SND_PCM_OPEN_PLAYBACK) == -EBUSY && !other);
  snd_pcm_channel_info_t info;
  memset(&info, 0, sizeof(info));
  info.channel = SND_PCM_CHANNEL_CAPTURE;
  CHECK(snd_pcm_plugin_info(pcm, &info) == -EINVAL);
  info.channel = SND_PCM_CHANNEL_PLAYBACK;
  CHECK(snd_pcm_plugin_info(pcm, &info) == 0);
  CHECK(info.min_rate == nbt::app::kMixRate && info.max_rate == nbt::app::kMixRate);
  CHECK(info.rates == SND_PCM_RATE_44100 && (info.formats & (1u << SND_PCM_SFMT_S16_LE)));
  CHECK(info.min_fragment_size <= 4096 && info.max_fragment_size >= 4096);
  snd_pcm_channel_status_t st;
  memset(&st, 0, sizeof(st));
  CHECK(snd_pcm_plugin_status(pcm, &st) == 0 && st.status == SND_PCM_STATUS_NOTREADY);
  CHECK(snd_pcm_plugin_write(pcm, "\0\0\0\0", 4) == -EINVAL); /* before params */
  snd_pcm_channel_params_t p;
  params_for(&p, 44100, 2, 4096, 5);
  p.format.format = SND_PCM_SFMT_S32_LE;
  CHECK(snd_pcm_plugin_params(pcm, &p) == -EINVAL);
  params_for(&p, 44100, 2, 4096, 5);
  CHECK(snd_pcm_plugin_params(pcm, &p) == 0);
  snd_pcm_channel_setup_t su;
  memset(&su, 0, sizeof(su));
  CHECK(snd_pcm_plugin_setup(pcm, &su) == 0);
  CHECK(su.format.rate == 44100 && su.format.voices == 2 &&
        su.format.format == SND_PCM_SFMT_S16_LE);
  CHECK(su.buf.block.frag_size == 4096 && su.buf.block.frags == 5);
  CHECK(snd_pcm_plugin_prepare(pcm, SND_PCM_CHANNEL_PLAYBACK) == 0);
  memset(&st, 0, sizeof(st));
  CHECK(snd_pcm_plugin_status(pcm, &st) == 0 && st.status == SND_PCM_STATUS_PREPARED);
  CHECK(st.free == 5 * 4096 && st.count == 0);
  CHECK(snd_pcm_plugin_write(pcm, "\0\0\0", 3) == -EINVAL); /* not whole frames */
  /* One second of a level, a fragment per write. */
  std::vector<uint8_t> block(4096);
  for (size_t i = 0; i < block.size(); i += 2) put_s16(&block[i], 1200);
  const size_t frames = 44100;
  const uint64_t t0 = nbt::app::monotonic_ms();
  for (size_t sent = 0; sent < frames * 4;) {
    const size_t n = frames * 4 - sent < block.size() ? frames * 4 - sent : block.size();
    CHECK(snd_pcm_plugin_write(pcm, &block[0], n) == static_cast<ssize_t>(n));
    sent += n;
  }
  const uint64_t took = nbt::app::monotonic_ms() - t0;
  CHECK(took >= 750); /* paced by the output: only the queue (116 ms) is ahead */
  memset(&st, 0, sizeof(st));
  CHECK(snd_pcm_plugin_status(pcm, &st) == 0 && st.status == SND_PCM_STATUS_RUNNING);
  CHECK(snd_pcm_plugin_flush(pcm, SND_PCM_CHANNEL_PLAYBACK) == 0); /* plays out the queue */
  CHECK(snd_pcm_close(pcm) == 0);
  CHECK(snd_pcm_open_preferred(&other, NULL, NULL, SND_PCM_OPEN_CAPTURE) == -EINVAL);
  bool steady = false;
  const size_t played = count_level(end_mixer(&m), 1200, &steady);
  if (played != frames || !steady)
    printf("asound: %zu of %zu frames, steady %d\n", played, frames, steady);
  CHECK(played == frames && steady);
  g_tests_run++;
}

/* Another rate and one voice: converted to the mixer's, on both sides. */
void test_mixer_converted(int port) {
  Mixer m;
  start_mixer(&m, port);
  snd_pcm_t* pcm = NULL;
  CHECK(snd_pcm_open(&pcm, 0, 0, SND_PCM_OPEN_PLAYBACK) == 0);
  snd_pcm_channel_params_t p;
  params_for(&p, 22050, 1, 1024, 4);
  p.start_mode = SND_PCM_START_DATA;
  CHECK(snd_pcm_channel_params(pcm, &p) == 0);
  std::vector<uint8_t> half(22050 / 2 * 2);
  for (size_t i = 0; i < half.size(); i += 2) put_s16(&half[i], -900);
  CHECK(snd_pcm_write(pcm, &half[0], half.size()) == static_cast<ssize_t>(half.size()));
  CHECK(snd_pcm_channel_flush(pcm, SND_PCM_CHANNEL_PLAYBACK) == 0);
  /* Non-blocking: a write takes what fits. */
  CHECK(snd_pcm_nonblock_mode(pcm, 1) == 0);
  CHECK(snd_pcm_plugin_playback_drain(pcm) == 0);
  std::vector<uint8_t> big(4 * 4096);
  const ssize_t taken = snd_pcm_write(pcm, &big[0], big.size());
  CHECK(taken > 0 && taken < static_cast<ssize_t>(big.size()));
  CHECK(snd_pcm_close(pcm) == 0);
  bool steady = false;
  const size_t played = count_level(end_mixer(&m), -900, &steady);
  if (played < 22000 || played > 22100 || !steady)
    printf("asound: %zu frames, steady %d\n", played, steady);
  CHECK(played >= 22000 && played <= 22100 && steady);
  g_tests_run++;
}

/* No mixer and no device: no channel. */
void test_no_output() {
  setenv("NBT_NO_AUDIO", "1", 1);
  snd_pcm_t* pcm = NULL;
  CHECK(snd_pcm_open_preferred(&pcm, NULL, NULL, SND_PCM_OPEN_PLAYBACK) == -ENODEV && !pcm);
  unsetenv("NBT_NO_AUDIO");
  CHECK(snd_strerror(-ENODEV) != NULL);
  g_tests_run++;
}

}  // namespace

int main() {
  signal(SIGPIPE, SIG_IGN);
  int port = 0, converted = 0;
  const int reserved = reserve_port(&port), reserved_converted = reserve_port(&converted);
  CHECK(reserved >= 0 && reserved_converted >= 0);
  test_quiet_route();
  test_queue();
  test_no_output();
  test_mixer_playback(port);
  test_mixer_converted(converted);
  close(reserved);
  close(reserved_converted);
  printf("asound: %d tests passed\n", g_tests_run);
  return 0;
}

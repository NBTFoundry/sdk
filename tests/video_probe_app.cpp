// SPDX-License-Identifier: MPL-2.0
// video-probe: the SDK's video decoder in the car, with sound (make
// video-probe-qnx). It plays ffmpeg's A/V sync test (tests/video_clip.c: a
// flash and a beep together each second, 800x480 at 30 pictures a second, an
// IDR picture each second, 48 kHz mono) in a loop: the pictures through the
// head unit's decoder on the application's surface, the sound through
// AudioPcm (NBT Manager's mixer), both from one start time, so that the gap
// between flash and beep is the two outputs' difference in delay. The first
// loop starts mid-stream, so the wait for an IDR picture shows too. Its status
// line and log give what the decoder took, skipped and could not take in time.
// Pressing the iDrive controller cycles the picture's fit (stretched,
// fitted with black bars, covering with the bottom cut); BACK ends it.
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/video_decoder.hpp"
#include "nbt/controller/input.hpp"

extern "C" const unsigned char nbt_video_clip[], nbt_video_clip_end[]; /* tests/video_clip.c */
extern "C" const unsigned char nbt_audio_clip[], nbt_audio_clip_end[];

using nbt::app::log_info;
using nbt::app::monotonic_ms;
using nbt::app::VideoDecoder;

namespace {

const unsigned kFps = 30;
const unsigned kClipRate = 48000;
const unsigned kMaxUnits = 64;
const unsigned kFirstUnit = 5; /* the first loop joins mid-stream */

/* The clip's access units, each from its delimiter (00 00 00 01 09). */
unsigned split(unsigned starts[kMaxUnits + 1]) {
  const unsigned size = static_cast<unsigned>(nbt_video_clip_end - nbt_video_clip);
  unsigned count = 0;
  for (unsigned i = 0; i + 4 < size && count < kMaxUnits; ++i) {
    const unsigned char* p = nbt_video_clip + i;
    if (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1 && (p[4] & 0x1F) == 9) starts[count++] = i;
  }
  starts[count] = size;
  return count;
}

/* The clip's sound from the same point as the pictures, at the output's rate
 * (linear interpolation), both channels; looped as the pictures are. */
struct Sound {
  uint64_t pos;  /* in clip samples, 16.16 */
  volatile uint32_t step; /* clip samples per output frame, 16.16; 0: still */
};

int16_t sample(uint64_t index) {
  const unsigned count = static_cast<unsigned>(nbt_audio_clip_end - nbt_audio_clip) / 2u;
  const unsigned char* p = nbt_audio_clip + 2u * static_cast<unsigned>(index % count);
  return static_cast<int16_t>(static_cast<uint16_t>(p[0] | (p[1] << 8)));
}

void render(void* context, int16_t* out_lr, int frames) {
  Sound* s = static_cast<Sound*>(context);
  for (int i = 0; i < frames; ++i) {
    const uint64_t at = s->pos >> 16;
    const int32_t frac = static_cast<int32_t>(s->pos & 0xFFFF);
    const int32_t a = sample(at), b = sample(at + 1);
    const int16_t v = static_cast<int16_t>(a + (((b - a) * frac) >> 16));
    out_lr[2 * i] = out_lr[2 * i + 1] = v;
    s->pos += s->step;
  }
}

struct Controls {
  nbt::app::Lifecycle* lc;
  bool next_fit;
};

/* BACK pressed: the probe ends, and the manager gives the panel back. A
 * press of the controller: the next fit. */
void on_controller(void* context, const nbt_controller_wire_state& state,
                   const nbt::controller::Event& event) {
  (void)state;
  Controls* c = static_cast<Controls*>(context);
  if (event.pressed & NBT_CONTROLLER_BACK) c->lc->request_stop();
  if (event.pressed & NBT_CONTROLLER_PUSH) c->next_fit = true;
}

}  // namespace

int main(int argc, char** argv) {
  nbt::app::log_init("video-probe");
  nbt::app::Lifecycle lc;
  if (const int rc = lc.init(argc, argv)) return rc;
  if (lc.is_check_mode()) {
    if (!lc.send_ready()) return 1;
    while (!lc.stopping()) {
      lc.tick(monotonic_ms(), "Checked", NULL);
      usleep(100000);
    }
    return 0;
  }
  unsigned starts[kMaxUnits + 1];
  const unsigned units = split(starts);
  log_info("clip: %u access units", units);
  const nbt::app::VideoStream stream = {800, 480, static_cast<int>(kFps)};
  nbt::app::VideoPlacement where = {lc.surface_id(), 0, 0, nbt::app::kVideoFit, NULL};
  Controls controls = {&lc, false};
  VideoDecoder decoder;
  bool open = decoder.open(stream, where);
  if (!lc.send_ready()) return 1;

  /* Both start now: picture kFirstUnit and the sound under it. The step is
   * set before the output pulls (it renders silence until then). */
  Sound sound = {static_cast<uint64_t>(kFirstUnit * kClipRate / kFps) << 16, 0};
  nbt::app::AudioPcm audio;
  if (audio.open(static_cast<int>(kClipRate), &render, &sound, true)) {
    sound.step = static_cast<uint32_t>((static_cast<uint64_t>(kClipRate) << 16) /
                                       static_cast<uint64_t>(audio.sample_rate()));
    log_info("sound: at %d Hz", audio.sample_rate());
  } else {
    log_info("sound: no output");
  }
  const uint64_t start = monotonic_ms();
  uint64_t report = start + 2000, retry = 0;
  unsigned shown = 0; /* pictures due since `start` */
  char status[64];
  nbt::controller::Input controller;
  while (!lc.stopping()) {
    const uint64_t now = monotonic_ms();
    if (lc.controller_fd() >= 0) controller.poll(lc.controller_fd(), &on_controller, &controls);
    if (controls.next_fit) { /* a new pipeline: it waits for the next IDR picture */
      controls.next_fit = false;
      where.fit = (where.fit + 1) % (nbt::app::kVideoCover + 1);
      decoder.close();
      open = decoder.open(stream, where);
      retry = now + 2000;
    }
    if (!open && now >= retry) {
      open = decoder.open(stream, where);
      retry = now + 2000;
    }
    /* Picture n at start + n/30 s exactly, the sound's timeline too; a few
     * at most per turn, so the heartbeat goes on whatever happens. */
    for (int turn = 0; turn < 4 && now >= start + static_cast<uint64_t>(shown) * 1000u / kFps;
         ++turn) {
      const unsigned i = (kFirstUnit + shown) % units;
      if (open && decoder.decode(nbt_video_clip + starts[i], starts[i + 1] - starts[i]) ==
                      VideoDecoder::kFailed) {
        open = false;
      }
      ++shown;
    }
    if (now >= report) {
      const nbt::app::VideoStats s = decoder.stats();
      log_info("decoder: %u taken, %u skipped, %u not in time, %u queued, send %u us (longest %u, "
               "waiting %u ms), %u s",
               s.decoded, s.skipped, s.busy, s.queued, s.last_send_us, s.max_send_us,
               s.stalled_ms, static_cast<unsigned>((now - start) / 1000u));
      report = now + 2000;
    }
    snprintf(status, sizeof(status), open ? "%u pictures" : "No decoder", decoder.stats().decoded);
    lc.tick(now, status, NULL);
    const uint64_t next = start + static_cast<uint64_t>(shown) * 1000u / kFps;
    const uint64_t after = monotonic_ms();
    const uint64_t wait = next > after ? next - after : 0;
    usleep(static_cast<useconds_t>((wait < 100 ? wait : 100) * 1000));
  }
  audio.close();
  decoder.close();
  return 0;
}

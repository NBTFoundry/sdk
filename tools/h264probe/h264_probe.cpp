// SPDX-License-Identifier: MPL-2.0
// h264-probe: how fast this CPU decodes H.264 in software (openh264), for
// Android Auto on the original NBT, which has no decoder the SDK can reach
// (docs/video.md). It decodes a stream (a file, or the SDK's test clip) as
// a phone would send it, access unit by access unit, and prints the time
// each took; with --rgb it also converts each picture to XRGB8888 as a CPU
// presentation would; with --pace N it plays at N pictures a second and
// reports the CPU it took, as Android Auto would load the head unit.
//
//   h264-probe [--file PATH] [--loops N] [--threads N] [--rgb] [--pace FPS]
//
// Output, one line each:
//   H264_PROBE 1 stream=<name> bytes=N units=N loops=N threads=N rgb=0|1 pace=N
//   SIZE WxH
//   DECODE pictures=N wall=MS cpu=MS avg=MS p50=MS p95=MS max=MS fps=N
//   RGB avg=MS max=MS                              (with --rgb)
//   PACE fps=N late=N busy=PCT% cpu=PCT%            (with --pace)
//
// Times come from the CPU's time-stamp counter, calibrated against the
// monotonic clock over the run (QNX 6.5's clock ticks each millisecond).
// busy: decoding and converting time over the run's; cpu: the process's
// CPU time over the run's, which QNX 6.5 counts by sampling at its tick
// (short bursts can be missed).
//   RESULT OK | FAILED <why> | USAGE <why>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

#include "codec_api.h"

extern "C" const unsigned char nbt_video_clip[], nbt_video_clip_end[]; /* tests/video_clip.c */

namespace {

double now_ms(clockid_t clock) {
  struct timespec ts;
  clock_gettime(clock, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* The time-stamp counter on x86, else the monotonic clock in microseconds. */
uint64_t ticks() {
#if defined(__i386__) || defined(__x86_64__)
  return __builtin_ia32_rdtsc();
#else
  return static_cast<uint64_t>(now_ms(CLOCK_MONOTONIC) * 1000.0);
#endif
}

double cpu_ms() {
#if defined(CLOCK_PROCESS_CPUTIME_ID)
  return now_ms(CLOCK_PROCESS_CPUTIME_ID);
#else
  return clock() * 1000.0 / CLOCKS_PER_SEC;
#endif
}

/* Start codes: the NAL units' offsets (after 00 00 01) and type. */
struct Nal {
  size_t start, end; /* payload, header byte included */
  int type;
};

std::vector<Nal> nal_units(const uint8_t* p, size_t size) {
  std::vector<Nal> out;
  size_t i = 0;
  while (i + 3 <= size) {
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
      if (!out.empty()) {
        size_t end = i;
        while (end > out.back().start && p[end - 1] == 0) --end; /* the next start code's zeros */
        out.back().end = end;
      }
      Nal n = {i + 3, size, i + 3 < size ? (p[i + 3] & 0x1F) : 0};
      out.push_back(n);
      i += 3;
    } else {
      ++i;
    }
  }
  return out;
}

/* Access units: a new one at a delimiter, or at a parameter set or SEI after
 * a picture's slices, or at a slice whose first macroblock is 0 (its first
 * exp-Golomb code is the single bit 1) after a slice. Each unit keeps its
 * start codes, as a phone's stream does. */
struct Unit {
  size_t start, end;
};

std::vector<Unit> access_units(const uint8_t* p, size_t size) {
  const std::vector<Nal> nals = nal_units(p, size);
  std::vector<Unit> out;
  bool slices = false;
  for (size_t k = 0; k < nals.size(); ++k) {
    const Nal& n = nals[k];
    const bool vcl = n.type >= 1 && n.type <= 5;
    const bool first_mb0 = vcl && n.start + 1 < n.end && (p[n.start + 1] & 0x80);
    const bool begins = out.empty() || n.type == 9 ||
                        (slices && (n.type == 6 || n.type == 7 || n.type == 8)) || (slices && first_mb0);
    size_t code = n.start - 3;
    if (code > 0 && p[code - 1] == 0) --code; /* four-byte start code */
    if (begins) {
      if (!out.empty()) out.back().end = code;
      Unit u = {code, n.end};
      out.push_back(u);
      slices = false;
    } else {
      out.back().end = n.end;
    }
    if (vcl) slices = true;
  }
  return out;
}

/* I420 to XRGB8888, BT.601 limited range, as a CPU presentation converts. */
void to_xrgb(const SBufferInfo& info, uint8_t* const planes[3], uint32_t* out) {
  const int w = info.UsrData.sSystemBuffer.iWidth, h = info.UsrData.sSystemBuffer.iHeight;
  const int ys = info.UsrData.sSystemBuffer.iStride[0], cs = info.UsrData.sSystemBuffer.iStride[1];
  for (int y = 0; y < h; ++y) {
    const uint8_t* yr = planes[0] + y * ys;
    const uint8_t* ur = planes[1] + (y / 2) * cs;
    const uint8_t* vr = planes[2] + (y / 2) * cs;
    uint32_t* o = out + y * w;
    for (int x = 0; x < w; ++x) {
      const int c = 298 * (yr[x] - 16), d = ur[x / 2] - 128, e = vr[x / 2] - 128;
      int r = (c + 409 * e + 128) >> 8, g = (c - 100 * d - 208 * e + 128) >> 8, b = (c + 516 * d + 128) >> 8;
      r = r < 0 ? 0 : r > 255 ? 255 : r;
      g = g < 0 ? 0 : g > 255 ? 255 : g;
      b = b < 0 ? 0 : b > 255 ? 255 : b;
      o[x] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) |
             static_cast<uint32_t>(b);
    }
  }
}

double percentile(std::vector<double> v, double q) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  size_t i = static_cast<size_t>(q * (v.size() - 1) + 0.5);
  return v[i];
}

int usage(const char* why) {
  printf("RESULT USAGE %s\n", why);
  fprintf(stderr, "usage: h264-probe [--file PATH] [--loops N] [--threads N] [--rgb] [--pace FPS]\n");
  return 64;
}

}  // namespace

int main(int argc, char** argv) {
  const char* file = NULL;
  int loops = 10, threads = 0, pace = 0;
  bool rgb = false;
  for (int i = 1; i < argc; ++i) {
    const bool more = i + 1 < argc;
    if (!strcmp(argv[i], "--file") && more) {
      file = argv[++i];
    } else if (!strcmp(argv[i], "--loops") && more) {
      loops = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--threads") && more) {
      threads = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--pace") && more) {
      pace = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--rgb")) {
      rgb = true;
    } else {
      return usage(argv[i]);
    }
  }
  if (loops < 1 || loops > 10000 || threads < 0 || threads > 4 || pace < 0 || pace > 60)
    return usage("out of range");

  std::vector<uint8_t> data;
  if (file) {
    FILE* f = fopen(file, "rb");
    if (!f) {
      printf("RESULT FAILED cannot open %s\n", file);
      return 1;
    }
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
    fclose(f);
  } else {
    data.assign(nbt_video_clip, nbt_video_clip_end);
  }
  const std::vector<Unit> units = access_units(data.empty() ? NULL : &data[0], data.size());
  printf("H264_PROBE 1 stream=%s bytes=%zu units=%zu loops=%d threads=%d rgb=%d pace=%d\n",
         file ? file : "clip", data.size(), units.size(), loops, threads, rgb ? 1 : 0, pace);
  if (units.empty()) {
    printf("RESULT FAILED no access units\n");
    return 1;
  }

  ISVCDecoder* dec = NULL;
  if (WelsCreateDecoder(&dec) != 0 || !dec) {
    printf("RESULT FAILED decoder\n");
    return 1;
  }
  SDecodingParam param;
  memset(&param, 0, sizeof(param));
  param.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
  param.eEcActiveIdc = ERROR_CON_DISABLE;
  if (threads > 0) dec->SetOption(DECODER_OPTION_NUM_OF_THREADS, &threads);
  if (dec->Initialize(&param) != 0) {
    printf("RESULT FAILED initialize\n");
    WelsDestroyDecoder(dec);
    return 1;
  }

  std::vector<uint64_t> tick_times, rgb_ticks;
  std::vector<uint32_t> xrgb;
  int width = 0, height = 0, late = 0, errors = 0;
  const double wall0 = now_ms(CLOCK_MONOTONIC), cpu0 = cpu_ms();
  const uint64_t tick0 = ticks();
  double next = wall0;
  for (int loop = 0; loop < loops; ++loop) {
    for (size_t k = 0; k < units.size(); ++k) {
      uint8_t* planes[3] = {NULL, NULL, NULL};
      SBufferInfo info;
      memset(&info, 0, sizeof(info));
      const uint64_t t0 = ticks();
      const DECODING_STATE st = dec->DecodeFrameNoDelay(&data[units[k].start],
                                                        static_cast<int>(units[k].end - units[k].start), planes, &info);
      const uint64_t t1 = ticks();
      if (st != dsErrorFree) ++errors;
      if (info.iBufferStatus != 1) continue;
      tick_times.push_back(t1 - t0);
      width = info.UsrData.sSystemBuffer.iWidth;
      height = info.UsrData.sSystemBuffer.iHeight;
      if (rgb && width > 0 && height > 0) {
        xrgb.resize(static_cast<size_t>(width) * height);
        to_xrgb(info, planes, &xrgb[0]);
        rgb_ticks.push_back(ticks() - t1);
      }
      if (pace > 0) {
        next += 1000.0 / pace;
        const double wait = next - now_ms(CLOCK_MONOTONIC);
        if (wait > 0) {
          usleep(static_cast<useconds_t>(wait * 1000));
        } else {
          ++late;
          next = now_ms(CLOCK_MONOTONIC); /* behind: start the cadence again */
        }
      }
    }
  }
  const double wall = now_ms(CLOCK_MONOTONIC) - wall0, cpu = cpu_ms() - cpu0;
  const uint64_t run_ticks = ticks() - tick0;
  WelsDestroyDecoder(dec);
  /* Ticks per millisecond, from the run's length on both clocks. */
  const double per_ms = wall > 0 && run_ticks > 0 ? run_ticks / wall : 1.0;
  std::vector<double> times, rgb_times;
  for (size_t i = 0; i < tick_times.size(); ++i) times.push_back(tick_times[i] / per_ms);
  for (size_t i = 0; i < rgb_ticks.size(); ++i) rgb_times.push_back(rgb_ticks[i] / per_ms);

  if (times.empty()) {
    printf("RESULT FAILED no pictures (%d errors)\n", errors);
    return 1;
  }
  double sum = 0, max = 0;
  for (size_t i = 0; i < times.size(); ++i) {
    sum += times[i];
    max = std::max(max, times[i]);
  }
  printf("SIZE %dx%d\n", width, height);
  printf("DECODE pictures=%zu wall=%.0f cpu=%.0f avg=%.2f p50=%.2f p95=%.2f max=%.2f fps=%.0f errors=%d\n",
         times.size(), wall, cpu, sum / times.size(), percentile(times, 0.5), percentile(times, 0.95), max,
         times.size() * 1000.0 / sum, errors);
  double rs = 0;
  if (rgb) {
    double rm = 0;
    for (size_t i = 0; i < rgb_times.size(); ++i) {
      rs += rgb_times[i];
      rm = std::max(rm, rgb_times[i]);
    }
    printf("RGB avg=%.2f max=%.2f\n", rgb_times.empty() ? 0 : rs / rgb_times.size(), rm);
  }
  if (pace > 0)
    printf("PACE fps=%d late=%d busy=%.0f%% cpu=%.0f%%\n", pace, late, wall > 0 ? 100.0 * (sum + rs) / wall : 0,
           wall > 0 ? 100.0 * cpu / wall : 0);
  printf("RESULT OK\n");
  return 0;
}

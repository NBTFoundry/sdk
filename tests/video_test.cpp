// SPDX-License-Identifier: MPL-2.0
// The video decoder's stream handling (src/video_h264.cpp, src/video_decoder.cpp)
// on the desktop: what it sends, recorded as the head unit's records
// (NBT_VIDEO_CAPTURE). Run from sdk_test's main.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "../src/video_h264.hpp"
#include "../src/video_mdev.hpp"
#include "../src/video_renderer.hpp"
#include "nbt/app/video_decoder.hpp"

using nbt::app::H264Nal;
using nbt::app::H264Unit;
using nbt::app::MdevHeader;
using nbt::app::VideoDecoder;

namespace {

int g_run = 0;

#define VCHECK(cond)                                                    \
  do {                                                                  \
    if (!(cond)) {                                                      \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
      abort();                                                          \
    }                                                                   \
  } while (0)

typedef std::vector<uint8_t> Bytes;

Bytes nal(int type, size_t payload, bool long_start = true) {
  Bytes b;
  if (long_start) b.push_back(0);
  b.push_back(0);
  b.push_back(0);
  b.push_back(1);
  b.push_back(static_cast<uint8_t>(0x60 | type));
  for (size_t i = 0; i < payload; ++i) b.push_back(static_cast<uint8_t>(0x10 + i % 0x70));
  return b;
}

Bytes cat(const Bytes& a, const Bytes& b) {
  Bytes c(a);
  c.insert(c.end(), b.begin(), b.end());
  return c;
}

void test_nal_units() {
  /* AUD, SPS (short start code), PPS, IDR; trailing zero before a start code. */
  Bytes au = cat(cat(nal(9, 1), nal(7, 9, false)), nal(8, 3));
  au.push_back(0); /* trailing_zero_8bits */
  au = cat(au, nal(5, 40));
  size_t at = 0;
  H264Nal n;
  int types[8], sizes[8], count = 0;
  while (count < 8 && nbt::app::h264_next_nal(au.data(), au.size(), &at, &n)) {
    types[count] = n.type;
    sizes[count++] = static_cast<int>(n.size);
  }
  VCHECK(count == 4);
  VCHECK(types[0] == 9 && types[1] == 7 && types[2] == 8 && types[3] == 5);
  VCHECK(sizes[0] == 2 && sizes[1] == 10 && sizes[2] == 4 && sizes[3] == 41);
  const H264Unit u = nbt::app::h264_classify(au.data(), au.size());
  VCHECK(u.slice && u.idr && u.sets);
  const H264Unit p = nbt::app::h264_classify(nal(1, 100).data(), nal(1, 100).size());
  VCHECK(p.slice && !p.idr && !p.sets);
  const H264Unit none = nbt::app::h264_classify(NULL, 0);
  VCHECK(!none.slice && !none.idr && !none.sets);
  uint8_t sets[64];
  const size_t n_sets = nbt::app::h264_parameter_sets(au.data(), au.size(), sets, sizeof(sets));
  VCHECK(n_sets == 4 + 10 + 4 + 4);
  VCHECK(!memcmp(sets, "\0\0\0\1", 4) && (sets[4] & 0x1F) == 7 && (sets[18] & 0x1F) == 8);
  VCHECK(nbt::app::h264_parameter_sets(au.data(), au.size(), sets, 10) == 0); /* no room */
  const Bytes sps_only = nal(7, 9);
  VCHECK(nbt::app::h264_parameter_sets(sps_only.data(), sps_only.size(), sets, 64) == 0);
  ++g_run;
}

/* The records a capture holds: code, payload. */
struct Record {
  uint32_t code;
  Bytes payload;
};

std::vector<Record> records(const char* path) {
  std::vector<Record> out;
  FILE* in = fopen(path, "rb");
  VCHECK(in != NULL);
  MdevHeader h;
  while (fread(&h, sizeof(h), 1, in) == 1) {
    VCHECK(!h.reserved[0] && !h.reserved[1] && !h.reserved[2] && !h.reserved[3]);
    Record r;
    r.code = h.code;
    r.payload.resize(h.length);
    VCHECK(!h.length || fread(r.payload.data(), h.length, 1, in) == 1);
    out.push_back(r);
  }
  fclose(in);
  return out;
}

void test_decoder_gating() {
  char path[] = "/tmp/nbt-video-XXXXXX";
  const int fd = mkstemp(path);
  VCHECK(fd >= 0);
  close(fd);
  setenv("NBT_VIDEO_CAPTURE", path, 1);
  VideoDecoder d;
  const nbt::app::VideoStream bad = {0, 480, 30};
  const nbt::app::VideoPlacement where = {1291, 1440, 540, nbt::app::kVideoStretch, NULL};
  VCHECK(!d.open(bad, where));
  /* Too large, or too little memory: refused before any record. */
  const nbt::app::VideoStream big = {3840, 2160, 30}, hd = {1920, 1080, 30};
  VCHECK(!nbt::app::video_fits(big) && !d.open(big, where));
  VCHECK(nbt::app::video_memory_needed(hd) == 1920ull * 1080 * 3 / 2 * 8 + (16ull << 20));
  setenv("NBT_VIDEO_FREE_MB", "39", 1);
  VCHECK(!nbt::app::video_fits(hd) && !d.open(hd, where));
  setenv("NBT_VIDEO_FREE_MB", "40", 1);
  VCHECK(nbt::app::video_fits(hd) && nbt::app::video_free_memory() == (40ll << 20));
  unsetenv("NBT_VIDEO_FREE_MB");
  VCHECK(nbt::app::video_fits(hd)); /* unknown on the desktop */
  const nbt::app::VideoStream stream = {800, 480, 30};
  VCHECK(d.open(stream, where) && d.wants_keyframe());
  const Bytes p = nal(1, 50);
  VCHECK(d.decode(p.data(), p.size()) == VideoDecoder::kSkipped); /* no IDR yet */
  const Bytes sets = cat(nal(7, 9), nal(8, 3));
  VCHECK(d.decode(sets.data(), sets.size()) == VideoDecoder::kDecoded); /* kept, sent */
  const Bytes idr = nal(5, 60);
  VCHECK(d.decode(idr.data(), idr.size(), 1234) == VideoDecoder::kDecoded);
  VCHECK(!d.wants_keyframe());
  VCHECK(d.decode(p.data(), p.size(), 1250) == VideoDecoder::kDecoded);
  /* The source starts again: nothing before its next IDR picture. */
  d.resync();
  VCHECK(d.wants_keyframe() && d.decode(p.data(), p.size()) == VideoDecoder::kSkipped);
  d.close(); /* its sending thread done */
  VCHECK(d.stats().decoded == 2 && d.stats().skipped == 2 && d.stats().busy == 0);
  VCHECK(d.decode(p.data(), p.size()) == VideoDecoder::kFailed);
  d.resync(); /* closed: stays closed */
  VCHECK(!d.is_open() && !d.wants_keyframe());
  unsetenv("NBT_VIDEO_CAPTURE");

  const std::vector<Record> r = records(path);
  unlink(path);
  VCHECK(r.size() == 5);
  VCHECK(r[0].code == nbt::app::kMdevReset && r[0].payload.size() == 4 && r[0].payload[0] == 1);
  VCHECK(r[1].code == nbt::app::kMdevFormat && r[1].payload.size() == 32);
  nbt::app::MdevFormat f;
  memcpy(&f, r[1].payload.data(), sizeof(f));
  VCHECK(f.magic == 2 && f.fourcc == 0x48323634 && f.width == 800 && f.height == 480 &&
         f.depth == 16 && f.fps == 30);
  VCHECK(r[2].code == nbt::app::kMdevConfig && r[2].payload.size() == 4 + 10 + 4 + 4);
  /* The IDR picture: its time, then the parameter sets it lacked, then itself. */
  VCHECK(r[3].code == nbt::app::kMdevPacket && r[3].payload.size() == 8 + 22 + idr.size());
  uint64_t pts = 0;
  memcpy(&pts, r[3].payload.data(), 8);
  VCHECK(pts == 1234);
  VCHECK(!memcmp(r[3].payload.data() + 8, r[2].payload.data(), 22));
  VCHECK(!memcmp(r[3].payload.data() + 30, idr.data(), idr.size()));
  VCHECK(r[4].code == nbt::app::kMdevPacket && r[4].payload.size() == 8 + p.size());
  ++g_run;
}

/* A real stream (tests/data/avsync-800x480.h264, x264 Constrained Baseline, access unit
 * delimiters, an IDR every 30 pictures): joined mid-stream, the decoder
 * starts at the next IDR picture and sends every picture after it whole. */
/* Where the picture goes in its window, for each fit. */
void test_destination() {
  using nbt::app::video_destination;
  int r[4];
  video_destination(1440, 540, 800, 480, nbt::app::kVideoStretch, r);
  VCHECK(r[0] == 0 && r[1] == 0 && r[2] == 1440 && r[3] == 540);
  /* Android Auto's 800x480 on the 1440x540 panel: 900x540, centred. */
  video_destination(1440, 540, 800, 480, nbt::app::kVideoFit, r);
  VCHECK(r[0] == 270 && r[1] == 0 && r[2] == 900 && r[3] == 540);
  /* Wider than the window: bars above and below. */
  video_destination(800, 480, 1440, 540, nbt::app::kVideoFit, r);
  VCHECK(r[0] == 0 && r[1] == 90 && r[2] == 800 && r[3] == 300);
  /* Its 1280x720 canvas covering 1440x540: 1440x810, the bottom cut. */
  video_destination(1440, 540, 1280, 720, nbt::app::kVideoCover, r);
  VCHECK(r[0] == 0 && r[1] == 0 && r[2] == 1440 && r[3] == 810);
  video_destination(800, 480, 1440, 540, nbt::app::kVideoCover, r);
  VCHECK(r[0] == 0 && r[1] == 0 && r[2] == 1280 && r[3] == 480);
  /* Even sizes and offsets; the same shape fills exactly. */
  video_destination(1441, 541, 853, 480, nbt::app::kVideoFit, r);
  VCHECK(!(r[0] & 1) && !(r[1] & 1) && !(r[2] & 1) && !(r[3] & 1) && r[2] <= 1441 && r[3] <= 541);
  video_destination(1440, 540, 960, 360, nbt::app::kVideoFit, r);
  VCHECK(r[0] == 0 && r[1] == 0 && r[2] == 1440 && r[3] == 540);
  /* Nothing to go by: the whole window. */
  video_destination(1440, 540, 0, 480, nbt::app::kVideoFit, r);
  VCHECK(r[2] == 1440 && r[3] == 540);
  video_destination(1440, 540, 800, 480, 7, r);
  VCHECK(r[2] == 1440 && r[3] == 540);
  /* A fit open() does not know is refused. */
  VideoDecoder d;
  const nbt::app::VideoStream stream = {800, 480, 30};
  const nbt::app::VideoPlacement odd = {1291, 1440, 540, 3, NULL};
  VCHECK(!d.open(stream, odd));
  /* An application's window group: a size given, a name the URL carries. */
  const nbt::app::VideoPlacement no_size = {1291, 0, 0, nbt::app::kVideoCover, "grp"};
  VCHECK(!d.open(stream, no_size));
  const nbt::app::VideoPlacement url = {1291, 1440, 540, nbt::app::kVideoCover, "grp&dstx=9"};
  VCHECK(!d.open(stream, url));
  const nbt::app::VideoPlacement empty = {1291, 1440, 540, nbt::app::kVideoCover, ""};
  VCHECK(!d.open(stream, empty));
  const std::string longest(nbt::app::kVideoGroupMax, 'g');
  nbt::app::VideoPlacement named = {1291, 1440, 540, nbt::app::kVideoCover, longest.c_str()};
  char path[] = "/tmp/nbt-video-XXXXXX";
  const int fd = mkstemp(path);
  VCHECK(fd >= 0);
  close(fd);
  setenv("NBT_VIDEO_CAPTURE", path, 1);
  VCHECK(d.open(stream, named));
  d.close();
  const std::string too_long(nbt::app::kVideoGroupMax + 1, 'g');
  named.group = too_long.c_str();
  VCHECK(!d.open(stream, named));
  unsetenv("NBT_VIDEO_CAPTURE");
  unlink(path);
}

/* When the SDK starts the car's mm-renderer (src/video_renderer.hpp). */
void test_renderer() {
  using nbt::app::renderer_path_is;
  using nbt::app::renderer_should_start;
  VCHECK(renderer_should_start(false, false, false, 5, 60));   /* no CarPlay: at once */
  VCHECK(!renderer_should_start(true, false, false, 59, 60));  /* CarPlay: iDrive's first */
  VCHECK(renderer_should_start(true, false, false, 60, 60));
  VCHECK(!renderer_should_start(false, true, false, 500, 60)); /* one runs */
  VCHECK(!renderer_should_start(false, false, true, 500, 60)); /* tried once */
  const char a[] = "/opt/conn/bin/carplay/mm-renderer\n";
  const char b[] = "/fs/sda0/repository/istep/opt/conn/bin/carplay/mm-renderer";
  const char c[] = "/opt/conn/bin/carplay/mm-renderer-helper";
  VCHECK(renderer_path_is(a, sizeof(a) - 1) && renderer_path_is(b, sizeof(b)));
  VCHECK(!renderer_path_is(c, sizeof(c) - 1) && !renderer_path_is("mm-renderer", 11));
  ++g_run;
}

void test_clip() {
  FILE* in = fopen("tests/data/avsync-800x480.h264", "rb");
  VCHECK(in != NULL);
  Bytes clip;
  uint8_t chunk[4096];
  size_t n;
  while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0) clip.insert(clip.end(), chunk, chunk + n);
  fclose(in);
  /* Access units: from one delimiter (type 9) to the next. */
  std::vector<size_t> starts;
  size_t at = 0;
  H264Nal unit;
  while (nbt::app::h264_next_nal(clip.data(), clip.size(), &at, &unit)) {
    if (unit.type == 9) {
      size_t begin = static_cast<size_t>(unit.data - clip.data()) - 3;
      if (begin && clip[begin - 1] == 0) --begin;
      starts.push_back(begin);
    }
  }
  VCHECK(starts.size() == 60);
  starts.push_back(clip.size());
  char path[] = "/tmp/nbt-video-XXXXXX";
  const int fd = mkstemp(path);
  VCHECK(fd >= 0);
  close(fd);
  setenv("NBT_VIDEO_CAPTURE", path, 1);
  VideoDecoder d;
  const nbt::app::VideoStream stream = {800, 480, 30};
  const nbt::app::VideoPlacement where = {1282, 1440, 540, nbt::app::kVideoCover, "aad-grp_1.0"};
  VCHECK(d.open(stream, where));
  for (size_t i = 5; i + 1 < starts.size(); ++i) { /* joined at the 6th picture */
    const VideoDecoder::Result r = d.decode(&clip[starts[i]], starts[i + 1] - starts[i]);
    VCHECK(r == (i < 30 ? VideoDecoder::kSkipped : VideoDecoder::kDecoded));
    /* A live source: the next picture once this one is sent. */
    for (int wait = 0; wait < 1000 && d.stats().queued; ++wait) usleep(1000);
  }
  /* Faster than the sending thread: the ring fills, and what it cannot take
   * is dropped until the next IDR picture. */
  unsigned busy = 0;
  for (int k = 0; k < 2; ++k) {
    for (size_t i = 0; i + 1 < starts.size(); ++i) {
      busy += d.decode(&clip[starts[i]], starts[i + 1] - starts[i]) == VideoDecoder::kBusy;
    }
  }
  VCHECK(d.stats().busy == busy);
  d.close();
  const nbt::app::VideoStats st = d.stats();
  VCHECK(st.skipped >= 25 && st.decoded >= 30 && st.decoded + st.skipped + st.busy == 55 + 120);
  unsetenv("NBT_VIDEO_CAPTURE");
  const std::vector<Record> r = records(path);
  unlink(path);
  /* reset, format, the IDR's parameter sets (config), the pictures taken */
  VCHECK(r.size() == 3 + st.decoded && r[2].code == nbt::app::kMdevConfig);
  VCHECK(r[3].payload.size() == 8 + (starts[31] - starts[30]));
  ++g_run;
}

}  // namespace

int video_tests() {
  test_nal_units();
  test_decoder_gating();
  test_destination();
  test_renderer();
  test_clip();
  return g_run;
}

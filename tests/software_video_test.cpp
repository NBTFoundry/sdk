// SPDX-License-Identifier: MPL-2.0
// Real access units, worker and OpenH264. Replace only the physical display.
#include "nbt/app/video.hpp"
#include "nbt/app/video_decoder.hpp"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <vector>
#ifdef NBT_TEST_SOFTWARE_VIDEO
#include "../src/video_nvva_h264.hpp"
#include "../src/video_i420.hpp"
#include <stdlib.h>
using namespace nbt::app::nvva;
static unsigned draws, objects, devices, fail_at;
static int handles[7];
extern "C" {
void* NVVADeviceCreateDefault(unsigned id) {
  assert(!id && !devices);
  ++devices;
  return handles;
}
void* NVVADecoderCreate(void* d, unsigned codec, unsigned w, unsigned h, unsigned refs) {
  assert(d == handles && codec == 1 && w == 800 && h == 480 && refs == 4);
  return handles + (++objects);
}
void* NVVAVideoSurfaceCreate(void* d, unsigned format, unsigned w, unsigned h) {
  assert(d == handles && !format && w == 800 && h == 480 && objects < 6);
  if (fail_at == 99 && objects == 3) return nullptr;
  return handles + (++objects);
}
int NVVADecoderRender(void* d, void* target, const Picture* p, unsigned count, const Buffer* b) {
  assert(d == handles + 1 && objects == 6 && count == 1 && b->size > 4);
  assert(!memcmp(b->data, "\0\0\1", 3) && p->slices && p->refs == 3 && p->chroma == -2);
  if ((b->data[3] & 31) == 5)
    assert(!p->dpb[0].surface);
  else
    assert(p->dpb[0].surface && p->dpb[0].order[0] + 2 == p->order[0]);
  for (auto& ref : p->dpb) assert(ref.surface != target);
  ++draws;
  return draws != fail_at;
}
int NVVAVideoSurfaceGetBits(void*, unsigned format, uint8_t** planes, unsigned* pitches) {
  assert(!format && pitches[0] == 800 && pitches[1] == 800);
  memset(planes[0], 235, 800 * 480);
  memset(planes[1], 128, 800 * 240);
  return fail_at != 100;
}
void NVVADeviceObjectDestroy(void*) {
  assert(objects);
  --objects;
}
void NVVADeviceDestroy(void*) {
  assert(!objects && devices);
  --devices;
}
}
#endif

extern "C" const unsigned char nbt_video_clip[], nbt_video_clip_end[];
namespace nbt {
namespace app {
static unsigned frames;
static bool opened, reject;
static pthread_t owner;
VideoEgl::VideoEgl() {}
VideoEgl::~VideoEgl() {
  assert(!opened);
}
bool VideoEgl::init(int surface, const VideoConfig*) {
  assert(surface == 1282 && !opened);
  if (reject) return false;
  opened = true;
  owner = pthread_self();
  return true;
}
bool VideoEgl::present_pixels(const void* image, int w, int h, size_t pitch, PixelLayout layout) {
  assert(opened && pthread_equal(pthread_self(), owner));
  assert(w == 800 && h == 480 && pitch == 3200 && layout == kPixelsXrgb8888);
  assert((static_cast<const uint32_t*>(image)[0] >> 24) == 255);
  ++frames;
  return true;
}
void VideoEgl::shutdown() {
  if (opened) assert(pthread_equal(pthread_self(), owner));
  opened = false;
}
}  // namespace app
}  // namespace nbt

int main() {
  using namespace nbt::app;
  std::vector<size_t> starts;
  const size_t n = nbt_video_clip_end - nbt_video_clip;
  for (size_t i = 0; i + 4 < n; ++i) {
    const unsigned char* p = nbt_video_clip + i;
    if (!p[0] && !p[1] && !p[2] && p[3] == 1 && (p[4] & 31) == 9) starts.push_back(i);
  }
  assert(starts.size() == 60);
  starts.push_back(n);
#ifdef NBT_TEST_SOFTWARE_VIDEO
  nvva::Headers headers;
  nvva::Buffer buffer = {};
  // x264 800x480 solid red, bframes=0:weightp=0:ref=2.
  // Just the headers are consumed here. No synthetic slices reach a driver.
  {
    const uint8_t idr[] = {0x0,  0x0,  0x1,  0x67, 0x4d, 0x40, 0x1f, 0xdb, 0x3,  0x20, 0xf6, 0xc0,
                           0x44, 0x0,  0x0,  0x3,  0x0,  0x4,  0x0,  0x0,  0x3,  0x0,  0xf0, 0x3c,
                           0x60, 0xcb, 0x80, 0x0,  0x0,  0x1,  0x68, 0xea, 0x83, 0xcb, 0x20, 0x0,
                           0x0,  0x1,  0x65, 0x88, 0x84, 0xa,  0xff, 0xfe, 0xd8, 0xe7, 0xf3, 0x2c,
                           0x93, 0x97, 0x7a, 0xb7, 0xe8, 0x34, 0xda, 0x44, 0xb6, 0xa9, 0x70, 0xea,
                           0xcb, 0xdd, 0xc2, 0xa5, 0x3,  0x46, 0x50, 0xce, 0xd3, 0xc9};
    const uint8_t pred[] = {0x0, 0x0, 0x1, 0x41, 0x9a, 0x39, 0x9, 0xff, 0xfd, 0xf1, 0x0,
                            0x0, 0x3, 0x0, 0x0,  0x3,  0x0,  0x0, 0x3,  0x0,  0x1,  0x81};
    nvva::Headers h;
    assert(h.parse(idr, sizeof(idr), 800, 480, buffer));
    assert(h.pic.entropy && h.pic.refs == 2 && h.pic.transform == 0);
    h.remember(handles);
    assert(h.parse(pred, sizeof(pred), 800, 480, buffer) && h.pic.frame == 1);
  }
  {
    const uint8_t idr[] = {0x0,  0x0,  0x1,  0x67, 0x64, 0x0,  0x1f, 0xac, 0xb6, 0x6,  0x41, 0xed,
                           0x80, 0x88, 0x0,  0x0,  0x3,  0x0,  0x8,  0x0,  0x0,  0x3,  0x1,  0xe0,
                           0x78, 0xc1, 0x97, 0x0,  0x0,  0x1,  0x68, 0xea, 0x83, 0xcb, 0x22, 0xc0,
                           0x0,  0x0,  0x1,  0x65, 0x88, 0x84, 0xa,  0xff, 0xfe, 0xd8, 0xe7, 0xf3,
                           0x2c, 0x93, 0x97, 0x7a, 0xb7, 0xe8, 0x34, 0xda, 0x44, 0xb6, 0xa9, 0x70,
                           0xea, 0xcb, 0xdd, 0xc2, 0xa5, 0x3,  0x46, 0x50, 0xce, 0xd3, 0xc9};
    const uint8_t pred[] = {0x0, 0x0, 0x1, 0x41, 0x9a, 0x39, 0x9, 0xff, 0xfd, 0xf1, 0x0,
                            0x0, 0x3, 0x0, 0x0,  0x3,  0x0,  0x0, 0x3,  0x0,  0x1,  0x81};
    nvva::Headers h;
    assert(h.parse(idr, sizeof(idr), 800, 480, buffer));
    assert(h.pic.entropy && h.pic.refs == 2 && h.pic.transform == 1);
    h.remember(handles);
    assert(h.parse(pred, sizeof(pred), 800, 480, buffer) && h.pic.frame == 1);
  }

  // Baseline, 4-bit type-0 POC wraps from 14 to 0.
  {
    const uint8_t key[] = {0x0,  0x0,  0x1,  0x67, 0x42, 0x0,  0x1f, 0xf4, 0x6,
                           0x41, 0xec, 0x80, 0x0,  0x0,  0x1,  0x68, 0xce, 0x38,
                           0x80, 0x0,  0x0,  0x1,  0x65, 0xb8, 0x78, 0xc0};
    const uint8_t next[] = {0x0, 0x0, 0x1, 0x41, 0xe2, 0x3};
    nvva::Headers h;
    assert(h.parse(key, sizeof(key), 800, 480, buffer) && h.pic.order[0] == 14);
    h.remember(handles);
    assert(h.parse(next, sizeof(next), 800, 480, buffer) && h.pic.order[0] == 16);
  }
  uint8_t y[] = {16, 235, 81, 95, 32, 211, 42, 128}, u[] = {128, 90}, v[] = {128, 240},
          uv[] = {128, 128, 90, 240};
  uint8_t* planes[] = {y, u, v};
  SBufferInfo info = {};
  auto& shape = info.UsrData.sSystemBuffer;
  shape.iWidth = shape.iStride[0] = 4;
  shape.iHeight = shape.iStride[1] = 2;
  uint32_t expected[8], actual[8];
  to_xrgb(info, planes, expected);
  nv12_to_xrgb(y, uv, actual, 4, 2);
  assert(!memcmp(expected, actual, sizeof(actual)) && actual[0] == 0xff000000 &&
         actual[1] == 0xffffffff);

  assert(!headers.parse(nbt_video_clip, starts[1], 640, 480, buffer));
  const uint8_t truncated[] = {0, 0, 1, 0x67, 66};
  assert(!headers.parse(truncated, sizeof(truncated), 800, 480, buffer));
  assert(headers.parse(nbt_video_clip, starts[1], 800, 480, buffer));
  assert(!headers.parse(nbt_video_clip + starts[1], starts[2] - starts[1], 800, 480, buffer));
#endif
  VideoDecoder decoder;
  VideoPlacement where = {1282, 800, 480, kVideoCover, "test"};
  assert(!decoder.open({1280, 720, 30}, where));
  reject = true;
  assert(!decoder.open({800, 480, 30}, where) && !decoder.is_open());
  reject = false;
  int passes = 2;
#ifdef NBT_TEST_SOFTWARE_VIDEO
  passes = 7;
  setenv("NBT_VIDEO_NVVA", "0", 1);
#endif
  for (int pass = 0; pass < passes; ++pass) {
#ifdef NBT_TEST_SOFTWARE_VIDEO
    if (pass == 2) unsetenv("NBT_VIDEO_NVVA");  // Exercise default selection and fallback.
    draws = 0;
    fail_at = pass == 3 ? 1 : pass == 4 ? 99 : pass == 5 ? 100 : pass == 6 ? 2 : 0;
#endif
    assert(decoder.open({800, 480, 30}, where));
    assert(decoder.decode(nbt_video_clip + starts[1], starts[2] - starts[1]) ==
           VideoDecoder::kSkipped);
#ifdef NBT_TEST_SOFTWARE_VIDEO
    if (pass == 6) {
      for (size_t i = 0; i < 2; ++i) {
        assert(decoder.decode(nbt_video_clip + starts[i], starts[i + 1] - starts[i]) ==
               VideoDecoder::kDecoded);
        for (int wait = 0; wait < 2000 && decoder.stats().queued; ++wait) usleep(1000);
      }
      assert(decoder.stats().busy == 1);
      assert(decoder.decode(nbt_video_clip + starts[2], starts[3] - starts[2]) ==
             VideoDecoder::kSkipped);
    }
#endif
    for (size_t i = 0; i < 60; ++i) {
      assert(decoder.decode(nbt_video_clip + starts[i], starts[i + 1] - starts[i]) ==
             VideoDecoder::kDecoded);
      for (int wait = 0; wait < 2000 && decoder.stats().queued; ++wait) usleep(1000);
      assert(!decoder.stats().queued && decoder.stats().busy == (pass == 6 ? 1u : 0u));
    }
    decoder.close();
#ifdef NBT_TEST_SOFTWARE_VIDEO
    assert(!devices && !objects);
    assert(draws == (pass == 2 ? 60u : (pass == 3 || pass == 5) ? 1u : pass == 6 ? 2u : 0u));
#endif
    assert(!opened && frames == 60u * (pass + 1) + (pass == 6 ? 1u : 0u));
  }
#ifdef NBT_TEST_SOFTWARE_VIDEO
  puts("NVVA mock: 60 pictures by default, render, readback and allocation fallback OK");
#endif
  puts("software video: 120 frames, two sessions, private display lifetime OK");
}

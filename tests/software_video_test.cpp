// SPDX-License-Identifier: MPL-2.0
// Real access units, worker and OpenH264. Replace only the physical display.
#include "nbt/app/video.hpp"
#include "nbt/app/video_decoder.hpp"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <vector>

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
  VideoDecoder decoder;
  VideoPlacement where = {1282, 800, 480, kVideoCover, "test"};
  assert(!decoder.open({1280, 720, 30}, where));
  reject = true;
  assert(!decoder.open({800, 480, 30}, where) && !decoder.is_open());
  reject = false;
  for (int pass = 0; pass < 2; ++pass) {
    assert(decoder.open({800, 480, 30}, where));
    assert(decoder.decode(nbt_video_clip + starts[1], starts[2] - starts[1]) ==
           VideoDecoder::kSkipped);
    for (size_t i = 0; i < 60; ++i) {
      assert(decoder.decode(nbt_video_clip + starts[i], starts[i + 1] - starts[i]) ==
             VideoDecoder::kDecoded);
      for (int wait = 0; wait < 2000 && decoder.stats().queued; ++wait) usleep(1000);
      assert(!decoder.stats().queued && !decoder.stats().busy);
    }
    decoder.close();
    assert(!opened && frames == 60u * (pass + 1));
  }
  puts("software video: 120 frames, two sessions, private display lifetime OK");
}

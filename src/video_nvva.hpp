// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <dlfcn.h>
#include <stdlib.h>
#include <new>
#include "video_nvva_h264.hpp"
#include "video_i420.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace app {
namespace nvva {
// No NVVA output, mixer, stream or camera window. All calls on the KD worker.
class Decoder {
  void *lib = nullptr, *device = nullptr, *decoder = nullptr, *surfaces[5] = {};
  unsigned index = 0, w = 0, h = 0;
  uint8_t* yuv = nullptr;
  Headers headers;
  bool decoded = false;
  void* (*create)(unsigned) = nullptr;
  void* (*make_decoder)(void*, unsigned, unsigned, unsigned, unsigned) = nullptr;
  void* (*make_surface)(void*, unsigned, unsigned, unsigned) = nullptr;
  int (*render)(void*, void*, const Picture*, unsigned, const Buffer*) = nullptr;
  int (*readback)(void*, unsigned, uint8_t**, unsigned*) = nullptr;
  void (*destroy)(void*) = nullptr;
  void (*release)(void*) = nullptr;

  template <typename T>
  bool bind(T& fn, const char* name) {
    fn = reinterpret_cast<T>(dlsym(lib, name));
    return fn != nullptr;
  }
  bool init() {
#ifdef NBT_TEST_SOFTWARE_VIDEO
    lib = dlopen(nullptr, RTLD_NOW);
#else
    lib = dlopen("libnmsdk.so", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!lib || !bind(create, "NVVADeviceCreateDefault") ||
        !bind(make_decoder, "NVVADecoderCreate") || !bind(make_surface, "NVVAVideoSurfaceCreate") ||
        !bind(render, "NVVADecoderRender") || !bind(readback, "NVVAVideoSurfaceGetBits") ||
        !bind(destroy, "NVVADeviceObjectDestroy") || !bind(release, "NVVADeviceDestroy"))
      return false;
    yuv = new (std::nothrow) uint8_t[w * h * 3 / 2];
    if (!yuv || !(device = create(0)) || !(decoder = make_decoder(device, 1, w, h, 4)))
      return false;
    for (auto& surface : surfaces)
      if (!(surface = make_surface(device, 0, w, h))) return false;
    return true;
  }

 public:
  void start(unsigned width, unsigned height) {
    const char* mode = getenv("NBT_VIDEO_NVVA");
    if ((mode && strcmp(mode, "0") == 0) || width != 800 || height != 480) return;
    w = width;
    h = height;
    if (!init()) {
      log_info("video: NVVA unavailable, using OpenH264");
      close();
    } else
      log_info("video: NVVA offscreen decoder ready");
  }
  void close() {
    if (decoder) destroy(decoder);
    decoder = nullptr;
    for (auto& surface : surfaces) {
      if (surface) destroy(surface);
      surface = nullptr;
    }
    if (device) release(device);
    device = nullptr;
    delete[] yuv;
    yuv = nullptr;
    if (lib) dlclose(lib);
    lib = nullptr;
  }
  enum Result { Software, Config, Frame, AwaitIdr };
  Result decode(const uint8_t* data, size_t size, uint32_t* pixels) {
    if (!decoder) return Software;
    Buffer buffer = {};
    const char* reason = size > 256 * 1024 ? "access unit too large" : "unsupported H.264 headers";
    if (size <= 256 * 1024 && headers.parse(data, size, w, h, buffer)) {
      if (!headers.pic.slices) return Config;
      void* target = surfaces[index];
      // Format zero reads NV12. Convert directly without a planar copy.
      uint8_t* dst[] = {yuv, yuv + w * h};
      unsigned pitch[] = {w, w};
      if (!render(decoder, target, &headers.pic, 1, &buffer))
        reason = "render failed";
      else if (!readback(target, 0, dst, pitch))
        reason = "readback failed";
      else {
        if (!decoded) log_info("video: NVVA first frame read back");
        decoded = true;
        headers.remember(target);
        index = (index + 1) % 5;
        nv12_to_xrgb(dst[0], dst[1], pixels, w, h);
        return Frame;
      }
    }
    log_info("video: NVVA %s, switching to OpenH264", reason);
    close();
    return decoded && !h264_classify(data, size).idr ? AwaitIdr : Software;
  }
};
}  // namespace nvva
}  // namespace app
}  // namespace nbt

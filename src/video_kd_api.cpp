// SPDX-License-Identifier: MPL-2.0
// The original NBT's NVIDIA libraries (nbt/app/video_kd.hpp): opened and
// resolved, configs read and chosen, a surface locked and written by the CPU.
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include "nbt/app/video_kd.hpp"

namespace nbt {
namespace app {
namespace kd {
namespace {

const unsigned kConfigsMax = 64;
bool initialized = false;
KDint initResult = 0;

/* `name` from `library` into `slot`; false, naming it in `why`, when missing. */
template <typename Function>
bool resolve(void* library, const char* name, Function& slot, char* why, size_t size) {
  void* symbol = library ? dlsym(library, name) : NULL;
  if (!symbol) {
    snprintf(why, size, "%s missing", name);
    return false;
  }
  memcpy(&slot, &symbol, sizeof(slot));
  return true;
}

void* open_library(const char* dir, const char* name, char* why, size_t size) {
  char path[256];
  if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= static_cast<int>(sizeof(path))) {
    snprintf(why, size, "%s: path too long", name);
    return NULL;
  }
  void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    const char* error = dlerror();
    snprintf(why, size, "%s absent (%s)", path, error ? error : "no reason given");
  }
  return library;
}

/* 8-bit components of one source pixel. */
inline void components(const unsigned char* p, Source source, unsigned* r, unsigned* g,
                       unsigned* b) {
  if (source == kXrgb8888) {
    *b = p[0];
    *g = p[1];
    *r = p[2];
    return;
  }
  uint16_t v;
  memcpy(&v, p, 2);
  *r = (v >> 11 & 31u) * 255u / 31u;
  *g = (v >> 5 & 63u) * 255u / 63u;
  *b = (v & 31u) * 255u / 31u;
}

uint32_t alpha_mask(const Bitmap& b) {
  return b.bits[3] > 0 && b.bits[3] < 32 ? ((1u << b.bits[3]) - 1u) << b.offset[3] : 0;
}

bool is_xrgb(const Bitmap& b) {
  return b.bytes == 4 && b.offset[0] == 16 && b.offset[1] == 8 && b.offset[2] == 0 &&
         b.bits[0] == 8 && b.bits[1] == 8 && b.bits[2] == 8;
}

bool is_565(const Bitmap& b) {
  return b.bytes == 2 && b.offset[0] == 11 && b.offset[1] == 5 && b.offset[2] == 0 &&
         b.bits[0] == 5 && b.bits[1] == 6 && b.bits[2] == 5;
}

/* One source row into `out`, each pixel `scale` times. */
void convert_row(const Bitmap& bitmap, const unsigned char* in, Source source, int count, int scale,
                 unsigned char* out) {
  const uint32_t alpha = alpha_mask(bitmap);
  if (source == kXrgb8888 && is_xrgb(bitmap)) {
    for (int x = 0; x < count; ++x) {
      uint32_t v;
      memcpy(&v, in + x * 4, 4);
      v = (v & 0xffffffu) | alpha;
      for (int k = 0; k < scale; ++k) memcpy(out + (x * scale + k) * 4, &v, 4);
    }
    return;
  }
  if (source == kXrgb8888 && is_565(bitmap)) {
    for (int x = 0; x < count; ++x) {
      uint32_t v;
      memcpy(&v, in + x * 4, 4);
      const uint16_t p =
          static_cast<uint16_t>((v >> 8 & 0xf800u) | (v >> 5 & 0x07e0u) | (v >> 3 & 0x001fu));
      for (int k = 0; k < scale; ++k) memcpy(out + (x * scale + k) * 2, &p, 2);
    }
    return;
  }
  if (source == kRgb565 && is_xrgb(bitmap)) {  // components() inline
    for (int x = 0; x < count; ++x) {
      uint16_t p;
      memcpy(&p, in + x * 2, 2);
      const uint32_t v = alpha | ((p >> 11 & 31u) * 255u / 31u) << 16 |
                         ((p >> 5 & 63u) * 255u / 63u) << 8 | (p & 31u) * 255u / 31u;
      for (int k = 0; k < scale; ++k) memcpy(out + (x * scale + k) * 4, &v, 4);
    }
    return;
  }
  if (source == kRgb565 && is_565(bitmap)) {
    if (scale == 1) {
      memcpy(out, in, static_cast<size_t>(count) * 2);
      return;
    }
    for (int x = 0; x < count; ++x) {
      for (int k = 0; k < scale; ++k) memcpy(out + (x * scale + k) * 2, in + x * 2, 2);
    }
    return;
  }
  const int in_bytes = source == kXrgb8888 ? 4 : 2;
  for (int x = 0; x < count; ++x) {
    unsigned r, g, b;
    components(in + x * in_bytes, source, &r, &g, &b);
    const uint32_t v = pack(bitmap, r, g, b);
    const uint16_t half = static_cast<uint16_t>(v);
    for (int k = 0; k < scale; ++k) {
      memcpy(out + (x * scale + k) * bitmap.bytes,
             bitmap.bytes == 4 ? static_cast<const void*>(&v) : &half,
             static_cast<size_t>(bitmap.bytes));
    }
  }
}

/* `count` black (opaque) pixels at `out`. */
void black(const Bitmap& bitmap, unsigned char* out, int count) {
  const uint32_t alpha = alpha_mask(bitmap);
  if (!alpha) {
    memset(out, 0, static_cast<size_t>(count) * static_cast<size_t>(bitmap.bytes));
    return;
  }
  const uint16_t half = static_cast<uint16_t>(alpha);
  for (int x = 0; x < count; ++x) {
    memcpy(out + x * bitmap.bytes, bitmap.bytes == 4 ? static_cast<const void*>(&alpha) : &half,
           static_cast<size_t>(bitmap.bytes));
  }
}

}  // namespace

unsigned wal_id(int surface) {
  if (surface <= 0) return 0;
  unsigned id = 0;
  for (int rest = surface, shift = 0; rest; rest /= 10, shift += 4) {
    if (shift >= 28) return 0;
    id |= static_cast<unsigned>(rest % 10) << shift;
  }
  return id >= 0x1000 && id <= 0x7ffffff ? id : 0;
}

bool load(Api& api, const char* dir, char* why, size_t size) {
  memset(&api, 0, sizeof(api));
  api.kd = open_library(dir, "libKD.so", why, size);
  api.egl = api.kd ? open_library(dir, "libEGL.so", why, size) : NULL;
  api.gles = api.egl ? open_library(dir, "libGLESv2_CM.so", why, size) : NULL;
  if (!api.gles) {
    unload(api);
    return false;
  }
  void *k = api.kd, *e = api.egl, *g = api.gles;
  const bool ok = resolve(k, "kdInitializeNV", api.kdInitializeNV, why, size) &&
                  resolve(k, "kdGetDesktopNV", api.kdGetDesktopNV, why, size) &&
                  resolve(k, "kdGetDesktopPropertyivNV", api.kdGetDesktopPropertyivNV, why, size) &&
                  resolve(k, "kdReleaseDesktopNV", api.kdReleaseDesktopNV, why, size) &&
                  resolve(k, "kdCreateWindow", api.kdCreateWindow, why, size) &&
                  resolve(k, "kdSetWindowPropertyiv", api.kdSetWindowPropertyiv, why, size) &&
                  resolve(k, "kdSetWindowPropertycv", api.kdSetWindowPropertycv, why, size) &&
                  resolve(k, "kdRealizeWindow", api.kdRealizeWindow, why, size) &&
                  resolve(k, "kdDestroyWindow", api.kdDestroyWindow, why, size) &&
                  resolve(e, "eglGetDisplay", api.eglGetDisplay, why, size) &&
                  resolve(e, "eglInitialize", api.eglInitialize, why, size) &&
                  resolve(e, "eglTerminate", api.eglTerminate, why, size) &&
                  resolve(e, "eglQueryString", api.eglQueryString, why, size) &&
                  resolve(e, "eglGetConfigs", api.eglGetConfigs, why, size) &&
                  resolve(e, "eglGetConfigAttrib", api.eglGetConfigAttrib, why, size) &&
                  resolve(e, "eglBindAPI", api.eglBindAPI, why, size) &&
                  resolve(e, "eglCreateContext", api.eglCreateContext, why, size) &&
                  resolve(e, "eglDestroyContext", api.eglDestroyContext, why, size) &&
                  resolve(e, "eglCreateWindowSurface", api.eglCreateWindowSurface, why, size) &&
                  resolve(e, "eglDestroySurface", api.eglDestroySurface, why, size) &&
                  resolve(e, "eglMakeCurrent", api.eglMakeCurrent, why, size) &&
                  resolve(e, "eglSwapBuffers", api.eglSwapBuffers, why, size) &&
                  resolve(e, "eglQuerySurface", api.eglQuerySurface, why, size) &&
                  resolve(e, "eglGetError", api.eglGetError, why, size) &&
                  resolve(e, "eglGetProcAddress", api.eglGetProcAddress, why, size) &&
                  resolve(g, "glClearColor", api.glClearColor, why, size) &&
                  resolve(g, "glClear", api.glClear, why, size) &&
                  resolve(g, "glFinish", api.glFinish, why, size);
  if (!ok) {
    unload(api);
    return false;
  }
  // Original NBT can fault even on the first extension lookup (Manager #21).
  (void)initialize(api);
  // The lock-surface calls only through eglGetProcAddress (EGL 1.4 extensions).
  void* lock_call = api.eglGetProcAddress("eglLockSurfaceKHR");
  void* unlock_call = api.eglGetProcAddress("eglUnlockSurfaceKHR");
  if (lock_call && unlock_call) {
    memcpy(&api.eglLockSurfaceKHR, &lock_call, sizeof(lock_call));
    memcpy(&api.eglUnlockSurfaceKHR, &unlock_call, sizeof(unlock_call));
  }
  return true;
}

void unload(Api& api) {
  memset(&api, 0, sizeof(api));
}

KDint initialize(const Api& api) {
  if (!initialized) {
    initResult = api.kdInitializeNV();
    initialized = true;
  }
  return initResult;
}

bool desktop_size(const Api& api, int* width, int* height) {
  void* desktop = api.kdGetDesktopNV("kddefaultdesktopnv", NULL);
  KDint size[2] = {0, 0};
  const bool ok = desktop && !api.kdGetDesktopPropertyivNV(desktop, kKdDesktopSize, size) &&
                  size[0] > 0 && size[1] > 0 && size[0] <= 4096 && size[1] <= 4096;
  if (desktop) (void)api.kdReleaseDesktopNV(desktop);
  if (ok) {
    *width = size[0];
    *height = size[1];
  }
  return ok;
}

bool config_info(const Api& api, EGLDisplay display, EGLConfig config, ConfigInfo& info) {
  const EGLint names[] = {kEglConfigId,      kEglRedSize,     kEglGreenSize,      kEglBlueSize,
                          kEglAlphaSize,     kEglBufferSize,  kEglDepthSize,      kEglStencilSize,
                          kEglSamples,       kEglSurfaceType, kEglRenderableType, kEglConfigCaveat,
                          kEglNativeVisualId};
  EGLint* const values[] = {&info.id,      &info.red,     &info.green,      &info.blue,
                            &info.alpha,   &info.buffer,  &info.depth,      &info.stencil,
                            &info.samples, &info.surface, &info.renderable, &info.caveat,
                            &info.visual};
  memset(&info, 0, sizeof(info));
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    if (!api.eglGetConfigAttrib(display, config, names[i], values[i])) return false;
  }
  return true;
}

EGLConfig choose_config(const Api& api, EGLDisplay display, EGLint wanted, bool lock, bool es2,
                        ConfigInfo& info, bool require_client_api) {
  EGLConfig configs[kConfigsMax];
  EGLint count = 0;
  if (!api.eglGetConfigs(display, configs, kConfigsMax, &count)) return NULL;
  EGLConfig chosen = NULL;
  int best = -1;
  for (EGLint i = 0; i < count && i < static_cast<EGLint>(kConfigsMax); ++i) {
    ConfigInfo c;
    if (!config_info(api, display, configs[i], c) || !c.window()) continue;
    const bool fits = (!wanted || c.id == wanted) && (!lock || c.lockable()) &&
                      (c.es2() || c.lockable()) && (!require_client_api || c.renderable != 0);
    const int score = (es2 && c.es2() ? 4 : 0) + (c.alpha == 0 ? 2 : 0) + (c.buffer == 16 ? 1 : 0);
    if (fits && score > best) {
      chosen = configs[i];
      info = c;
      best = score;
    }
  }
  return chosen;
}

EGLConfig choose_gles_config(const Api& api, EGLDisplay display, ConfigInfo& info) {
  EGLConfig configs[kConfigsMax];
  EGLint count = 0;
  if (!api.eglGetConfigs(display, configs, kConfigsMax, &count)) return NULL;
  EGLConfig chosen = NULL;
  for (EGLint i = 0; i < count && i < static_cast<EGLint>(kConfigsMax); ++i) {
    ConfigInfo c;
    if (config_info(api, display, configs[i], c) && c.window() && c.es2() &&
        (!chosen || c.depth + c.alpha < info.depth + info.alpha)) {
      chosen = configs[i];
      info = c;
    }
  }
  return chosen;
}

bool lock(const Api& api, EGLDisplay display, EGLSurface surface, const ConfigInfo& config,
          int width, int height, Bitmap* out, char* why, size_t size) {
  const EGLint hint[] = {kEglLockUsageHint, kEglWriteSurfaceBit, kEglNone};
  if (!api.eglLockSurfaceKHR || !api.eglLockSurfaceKHR(display, surface, hint)) {
    snprintf(why, size, "lock (EGL error 0x%x)", static_cast<unsigned>(api.eglGetError()));
    return false;
  }
  EGLint pointer = 0, pitch = 0, offset[4] = {-1, -1, -1, 0};
  const bool queried = api.eglQuerySurface(display, surface, kEglBitmapPointer, &pointer) &&
                       api.eglQuerySurface(display, surface, kEglBitmapPitch, &pitch) &&
                       api.eglQuerySurface(display, surface, kEglBitmapRedOffset, &offset[0]) &&
                       api.eglQuerySurface(display, surface, kEglBitmapGreenOffset, &offset[1]) &&
                       api.eglQuerySurface(display, surface, kEglBitmapBlueOffset, &offset[2]);
  if (queried && config.alpha > 0 &&
      !api.eglQuerySurface(display, surface, kEglBitmapAlphaOffset, &offset[3])) {
    offset[3] = -1;
  }
  // A 32-bit unit: the bitmap's address fits the EGLint the extension returns it in.
  out->pixels =
      reinterpret_cast<unsigned char*>(static_cast<uintptr_t>(static_cast<uint32_t>(pointer)));
  out->pitch = pitch;
  out->bytes = config.buffer == 16 ? 2 : config.buffer == 32 ? 4 : 0;
  const EGLint bits[4] = {config.red, config.green, config.blue, config.alpha};
  bool fits = true;
  for (int i = 0; i < 4; ++i) {
    out->offset[i] = offset[i];
    out->bits[i] = bits[i];
    fits = fits && (bits[i] == 0 || (bits[i] > 0 && bits[i] <= 8 && offset[i] >= 0 &&
                                     offset[i] + bits[i] <= out->bytes * 8));
  }
  if (!queried || !out->pixels || !out->bytes || !fits || width <= 0 || height <= 0 ||
      width > 4096 || height > 4096 || pitch < width * out->bytes) {
    snprintf(why, size, "bitmap (pointer %s, pitch %d, %d-bit pixels)",
             out->pixels ? "set" : "none", static_cast<int>(pitch),
             static_cast<int>(config.buffer));
    (void)api.eglUnlockSurfaceKHR(display, surface);
    return false;
  }
  return true;
}

bool unlock(const Api& api, EGLDisplay display, EGLSurface surface, char* why, size_t size) {
  if (api.eglUnlockSurfaceKHR(display, surface)) return true;
  snprintf(why, size, "unlock (EGL error 0x%x)", static_cast<unsigned>(api.eglGetError()));
  return false;
}

uint32_t pack(const Bitmap& bitmap, unsigned red, unsigned green, unsigned blue) {
  const unsigned value[3] = {red, green, blue};
  uint32_t pixel = alpha_mask(bitmap);
  for (int i = 0; i < 3; ++i) {
    if (bitmap.bits[i] > 0) pixel |= (value[i] >> (8 - bitmap.bits[i])) << bitmap.offset[i];
  }
  return pixel;
}

void blit(const Bitmap& bitmap, int target_w, int target_h, const void* pixels, Source source,
          int width, int height, size_t pitch, int scale, int x, int y) {
  const unsigned char* in = static_cast<const unsigned char*>(pixels);
  const size_t row_bytes = static_cast<size_t>(target_w) * static_cast<size_t>(bitmap.bytes);
  for (int row = 0; row < target_h; ++row) {
    unsigned char* out =
        bitmap.pixels + static_cast<size_t>(row) * static_cast<size_t>(bitmap.pitch);
    const int line = row - y;
    if (line < 0 || line >= height * scale) {
      black(bitmap, out, target_w);
      continue;
    }
    if (line % scale) {  // the row above, already this source row
      memcpy(out, out - bitmap.pitch, row_bytes);
      continue;
    }
    black(bitmap, out, x);
    convert_row(bitmap, in + static_cast<size_t>(line / scale) * pitch, source, width, scale,
                out + x * bitmap.bytes);
    black(bitmap, out + (x + width * scale) * bitmap.bytes, target_w - x - width * scale);
  }
}

}  // namespace kd
}  // namespace app
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
/* The original NBT's screen (HU_NBT, x86): NVIDIA OpenKODE and EGL, a window
 * that the compositor (WalServer) shows under a WAL id, drawn by the CPU
 * through EGL_KHR_lock_surface, since its GLES 2 compiles no shader
 * (docs/api.md, "Video"). The second implementation behind the
 * window seam: VideoEgl presents through it on x86 head unit builds
 * (present_pixels), NBT Manager's screen and its display probe use it
 * directly. A caller may also ask for a GLES 2 window and draw into it.
 * The unit's libraries are opened at run time, never linked;
 * kdInitializeNV comes first; every call that can hang runs under a
 * KdDeadline; everything made is destroyed on close(). */
#ifndef NBT_APP_VIDEO_KD_HPP
#define NBT_APP_VIDEO_KD_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace nbt {
namespace app {
namespace kd {

typedef int32_t EGLint;
typedef unsigned EGLBoolean;
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef void* EGLSurface;
typedef void* NativeWindow;
typedef int32_t KDint;

enum {
  kEglSuccess = 0x3000,
  kEglBufferSize = 0x3020,
  kEglAlphaSize = 0x3021,
  kEglBlueSize = 0x3022,
  kEglGreenSize = 0x3023,
  kEglRedSize = 0x3024,
  kEglDepthSize = 0x3025,
  kEglStencilSize = 0x3026,
  kEglConfigCaveat = 0x3027,
  kEglConfigId = 0x3028,
  kEglNativeVisualId = 0x302E,
  kEglSamples = 0x3031,
  kEglSurfaceType = 0x3033,
  kEglNone = 0x3038,
  kEglRenderableType = 0x3040,
  kEglVendor = 0x3053,
  kEglVersion = 0x3054,
  kEglExtensions = 0x3055,
  kEglHeight = 0x3056,
  kEglWidth = 0x3057,
  kEglClientApis = 0x308D,
  kEglContextClientVersion = 0x3098,
  kEglOpenGlEsApi = 0x30A0,
  kEglWindowBit = 0x0004,
  kEglOpenGlEs2Bit = 0x0004,
  // EGL_KHR_lock_surface
  kEglLockSurfaceBit = 0x0080,
  kEglWriteSurfaceBit = 0x0002,
  kEglLockUsageHint = 0x30C5,
  kEglBitmapPointer = 0x30C6,
  kEglBitmapPitch = 0x30C7,
  kEglBitmapRedOffset = 0x30C9,
  kEglBitmapGreenOffset = 0x30CA,
  kEglBitmapBlueOffset = 0x30CB,
  kEglBitmapAlphaOffset = 0x30CC,
  kGlColorBufferBit = 0x4000,
  // OpenKODE window properties; NVIDIA's desktop size
  kKdWindowSize = 0x42,
  kKdWindowCaption = 0x45,
  kKdDesktopSize = 0xFC
};

/* The unit's libKD, libEGL and libGLESv2_CM: Khronos signatures, and the
 * NVIDIA ones as the firmware's own clients call them. */
struct Api {
  void *kd, *egl, *gles;
  KDint (*kdInitializeNV)();
  void* (*kdGetDesktopNV)(const char* name, void* user);
  KDint (*kdGetDesktopPropertyivNV)(void* desktop, KDint name, KDint* value);
  KDint (*kdReleaseDesktopNV)(void* desktop);
  void* (*kdCreateWindow)(EGLDisplay display, EGLConfig config, void* user);
  KDint (*kdSetWindowPropertyiv)(void* window, KDint name, const KDint* value);
  KDint (*kdSetWindowPropertycv)(void* window, KDint name, const char* value);
  KDint (*kdRealizeWindow)(void* window, NativeWindow* native);
  KDint (*kdDestroyWindow)(void* window);
  EGLDisplay (*eglGetDisplay)(void* native);
  EGLBoolean (*eglInitialize)(EGLDisplay display, EGLint* major, EGLint* minor);
  EGLBoolean (*eglTerminate)(EGLDisplay display);
  const char* (*eglQueryString)(EGLDisplay display, EGLint name);
  EGLBoolean (*eglGetConfigs)(EGLDisplay display, EGLConfig* configs, EGLint size, EGLint* n);
  EGLBoolean (*eglGetConfigAttrib)(EGLDisplay display, EGLConfig config, EGLint name,
                                   EGLint* value);
  EGLBoolean (*eglBindAPI)(unsigned api);
  EGLContext (*eglCreateContext)(EGLDisplay display, EGLConfig config, EGLContext share,
                                 const EGLint* attributes);
  EGLBoolean (*eglDestroyContext)(EGLDisplay display, EGLContext context);
  EGLSurface (*eglCreateWindowSurface)(EGLDisplay display, EGLConfig config, NativeWindow native,
                                       const EGLint* attributes);
  EGLBoolean (*eglDestroySurface)(EGLDisplay display, EGLSurface surface);
  EGLBoolean (*eglMakeCurrent)(EGLDisplay display, EGLSurface draw, EGLSurface read,
                               EGLContext context);
  EGLBoolean (*eglSwapBuffers)(EGLDisplay display, EGLSurface surface);
  EGLBoolean (*eglQuerySurface)(EGLDisplay display, EGLSurface surface, EGLint name, EGLint* value);
  EGLint (*eglGetError)();
  void* (*eglGetProcAddress)(const char* name);
  // Through eglGetProcAddress: NULL without EGL_KHR_lock_surface.
  EGLBoolean (*eglLockSurfaceKHR)(EGLDisplay display, EGLSurface surface, const EGLint* attributes);
  EGLBoolean (*eglUnlockSurfaceKHR)(EGLDisplay display, EGLSurface surface);
  void (*glClearColor)(float red, float green, float blue, float alpha);
  void (*glClear)(unsigned mask);
  void (*glFinish)();
};

/* A config's attributes. */
struct ConfigInfo {
  EGLint id, red, green, blue, alpha, buffer, depth, stencil, samples, surface, renderable, caveat,
      visual;
  bool window() const { return (surface & kEglWindowBit) != 0; }
  bool lockable() const { return (surface & kEglLockSurfaceBit) != 0; }
  bool es2() const { return (renderable & kEglOpenGlEs2Bit) != 0; }
};

/* The WAL id of a manager surface number (nbt/app/lifecycle.hpp NBT_SURFACE,
 * the manager's display:: numbers): its decimal digits read as hex, 1290 ->
 * 0x1290, above the firmware's ids (0x50-0x41d), below WalServer's automatic
 * ones (0x8000000). 0 for a number that has no such id. */
unsigned wal_id(int surface);

/* Opens the three libraries in `dir` (the unit's /lib) and resolves every
 * call, initializing KD before EGL extension lookup. Missing symbols
 * return false with the reason in `why`. The libraries stay
 * mapped after unload(): a driver's threads may outlive the calls. */
bool load(Api& api, const char* dir, char* why, size_t size);
void unload(Api& api);
/* kdInitializeNV, once per process: EGL without it faulted in NVIDIA's
 * library. Its result the first time. */
KDint initialize(const Api& api);
/* The desktop's size (NVIDIA's property), false when it gives none. */
bool desktop_size(const Api& api, int* width, int* height);
bool config_info(const Api& api, EGLDisplay display, EGLConfig config, ConfigInfo& info);
/* A window config: `wanted` (an id) if given, lockable when `lock`, drawn to by
 * GLES 2 or the lock. Preferred: GLES 2 when `es2`, then no alpha, then 16-bit
 * pixels (the desktop's). With `require_client_api`, skip configurations with
 * no renderable client API. NULL when none fits. */
EGLConfig choose_config(const Api& api, EGLDisplay display, EGLint wanted, bool lock, bool es2,
                        ConfigInfo& info, bool require_client_api = false);
/* A GLES 2 window config with the least depth and alpha. */
EGLConfig choose_gles_config(const Api& api, EGLDisplay display, ConfigInfo& info);

/* A locked surface's pixels. */
struct Bitmap {
  unsigned char* pixels;
  int pitch;               // bytes per row
  int bytes;               // per pixel: 2 or 4
  int offset[4], bits[4];  // red, green, blue, alpha (bits 0: none)
};
/* Locks `surface` for writing and reads its bitmap; false, with the step in
 * `why`, when EGL refused or the bitmap is unusable (it is then unlocked). */
bool lock(const Api& api, EGLDisplay display, EGLSurface surface, const ConfigInfo& config,
          int width, int height, Bitmap* out, char* why, size_t size);
bool unlock(const Api& api, EGLDisplay display, EGLSurface surface, char* why, size_t size);
/* 8-bit red, green, blue as the bitmap's pixel, alpha opaque. */
uint32_t pack(const Bitmap& bitmap, unsigned red, unsigned green, unsigned blue);

/* The pixels present() takes. */
enum Source {
  kXrgb8888,  // 32-bit, B, G, R, X in memory (the UI kit's frames, LVGL's XRGB8888)
  kRgb565     // 16-bit, red in the top 5 bits
};
/* `width` x `height` pixels of `pixels` (rows `pitch` bytes apart) into the
 * bitmap, each `scale` x `scale`, at x, y; the rest of the bitmap (`target_w` x
 * `target_h`) black. Nothing outside it is written. */
void blit(const Bitmap& bitmap, int target_w, int target_h, const void* pixels, Source source,
          int width, int height, size_t pitch, int scale, int x, int y);

}  // namespace kd

/* A hard deadline for calls that may never return (a driver stuck in
 * WalServer): a thread of its own that, when an armed call is still running
 * after its time, calls `expired` (on that thread, so it can write a file or
 * a line; the stuck thread holds no lock of ours) and ends the process with
 * `status` (_exit): nothing else is safe then. The time the process itself is
 * stopped (paused by the manager in the middle of a call) does not count. */
class KdDeadline {
 public:
  typedef void (*Expired)(void* context, const char* call, unsigned ms);

  KdDeadline();
  ~KdDeadline();
  bool start(Expired expired, void* context, int status);
  void stop();
  /* Before a call that can hang; `call` names it (a literal). */
  void arm(const char* call, unsigned ms);
  void disarm();

 private:
  KdDeadline(const KdDeadline&);
  KdDeadline& operator=(const KdDeadline&);
  static void* run(void* self);
  void watch();

  pthread_mutex_t mutex_;
  pthread_cond_t wake_;
  pthread_t thread_;
  bool running_, quit_;
  const char* call_;  // armed, NULL when not
  unsigned ms_;
  uint64_t waited_ms_, seen_ms_;  // the call's time so far, and when last looked
  Expired expired_;
  void* context_;
  int status_;
};

struct KdWindowConfig {
  unsigned wal_id;         // its WAL id (the window's caption): 0x1000 to 0x7ffffff
  const char* lib_dir;     // the unit's libraries; NULL: /lib
  const char* wal_device;  // WalServer's; NULL: /dev/WAL
  KdDeadline* deadline;    // the calls that can hang run under it; NULL: none
  unsigned open_ms;        // all of open(); 0: 4000
  unsigned call_ms;        // each present() and close(); 0: 2000
  int config_id;           // an EGL config's id; 0: chosen
};

/* A window of the desktop's size on a WAL id, invisible until WalControl
 * shows it (WalServer's default), drawn by the CPU. */
class KdWindow {
 public:
  enum Mode { kLocked, kGles2 };
  KdWindow();
  ~KdWindow();

  /* False, with the step and its reason in `why`, when the unit has no such
   * stack or it refused; everything made so far is then destroyed. */
  bool open(const KdWindowConfig& config, char* why, size_t size, Mode mode = kLocked);
  /* The picture in the window, scaled by the largest whole factor that fits,
   * centred on black, then shown (eglSwapBuffers). The whole window is
   * written each time: a lock leaves its pixels undefined. False, with the
   * reason, when EGL refused or the picture is larger than the window. */
  bool present(const void* pixels, kd::Source source, int width, int height, size_t pitch,
               char* why, size_t size);
  void close();
  /* The selected GLES context stays current. Draw on the calling thread, then swap. */
  const kd::Api& api() const { return api_; }
  bool swap_gles(char* why, size_t size);
  /* Last open found no usable locked config and did not create a window. */
  bool lock_unavailable() const { return lock_unavailable_; }

  bool opened() const { return surface_ != NULL; }
  int width() const { return width_; }
  int height() const { return height_; }
  unsigned wal_id() const { return wal_id_; }
  /* "config <id>, <bits>-bit, <width>x<height>". */
  void describe(char* out, size_t size) const;

 private:
  KdWindow(const KdWindow&);
  KdWindow& operator=(const KdWindow&);
  bool create(const KdWindowConfig& config, char* why, size_t size);
  bool swap();
  void arm(const char* call, unsigned ms);
  void disarm();

  kd::Api api_;
  kd::ConfigInfo config_;
  KdDeadline* deadline_;
  unsigned call_ms_;
  kd::EGLDisplay display_;
  kd::EGLContext context_;
  void* window_;
  kd::EGLSurface surface_;
  int width_, height_;
  unsigned wal_id_;
  bool loaded_;
  Mode mode_;
  bool lock_unavailable_;
};

}  // namespace app
}  // namespace nbt

#endif  // NBT_APP_VIDEO_KD_HPP

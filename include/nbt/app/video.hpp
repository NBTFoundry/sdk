// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_VIDEO_HPP
#define NBT_APP_VIDEO_HPP

#include <EGL/egl.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* 1 where a window may be shown by VideoEgl::present_pixels() alone
 * (cpu_only()): the original NBT (x86) and the desktop, whose NBT_VIDEO_CPU
 * tests that path; 0 on NBT Evo (ARM), whose builds carry none of it. */
#if defined(__arm__)
#define NBT_VIDEO_CPU_FRAMES 0
#else
#define NBT_VIDEO_CPU_FRAMES 1
#endif
/* 0 where applications cannot use OpenGL ES: the original NBT's builds
 * (x86 head unit), whose GLES 2 compiles no shader. What draws with GL there
 * (frontend::FrameVideo, frontend::Overlay) takes its CPU path or declines
 * without a GL call: a module's GL calls would stop it. */
#if defined(__QNXNTO__) && defined(__X86__)
#define NBT_VIDEO_GL 0
#else
#define NBT_VIDEO_GL 1
#endif

/* Host (desktop) window options; ignored on the head unit, where the window
 * covers the panel. */
struct VideoConfig {
  const char* host_title; /* default "NBT App (Host GLES2)" */
  int host_width;         /* default 1280 */
  int host_height;        /* default 480 */
};

/* Keys of the host keyboard: printable ASCII (letters lower-case), or one of
 * the named keys below. */
enum HostKey {
  kHostKeyNone = 0,
  kHostKeyEscape = 0x100,
  kHostKeyReturn,
  kHostKeyBackspace,
  kHostKeyTab,
  kHostKeyUp,
  kHostKeyDown,
  kHostKeyLeft,
  kHostKeyRight,
  kHostKeyLeftCtrl,
  kHostKeyRightCtrl,
  kHostKeyLeftShift,
  kHostKeyRightShift
};

struct HostEvent {
  enum Type { kNone = 0, kKeyDown, kKeyUp, kResize, kClose };
  Type type;
  int key;    /* HostKey, for kKeyDown and kKeyUp */
  int width;  /* for kResize */
  int height; /* for kResize */
};

/* The HostKey for an X11 KeySym (kHostKeyNone when unmapped). */
int host_key_from_x11_keysym(unsigned long keysym);

class KdPixels;  // private x86 pixel presenter
class KdDeadline;

/* The pixels of a picture drawn by the CPU (VideoEgl::present_pixels). */
enum PixelLayout {
  kPixelsXrgb8888 = 0, /* 32-bit, B, G, R, X in memory (the UI kit's, LVGL's) */
  kPixelsRgb565 = 1    /* 16-bit, red in the top 5 bits */
};

/* Platform handles; internal. */
struct VideoNative {
  void* screen_ctx;
  void* screen_win;
  void* kd_lib;
  void* kd_win;
  void* x_display;
  uintptr_t x_window;
};

/* An OpenGL ES 2 window and context. On the head unit it opens a full-panel
 * window bound to the manager's surface (NBT_SURFACE): libKD first, QNX Screen
 * otherwise. On a Linux host it opens an X11 window. On the original NBT (x86
 * head unit builds) its GLES 2 compiles no shader: the window there is a KD
 * window on the surface's WAL id. Only present_pixels() is exposed. The
 * presenter can use a private GLES context to transfer CPU frames.
 *
 * On the desktop, NBT_VIDEO_CPU=1 (or =WxH, the window's size in pixels) gives
 * the original NBT's kind of window, for testing that path: no GL context,
 * shown only by present_pixels(); with NBT_VIDEO_CPU_LOG=1 each frame's size
 * and sum are logged ("video: cpu frame <n> <w>x<h> sum <hex>", the sum of
 * nbt-runner's fake video, NBT_RUNNER_FAKE_GL, over the same pixels). */
class VideoEgl {
 public:
  VideoEgl();
  ~VideoEgl();

  /* Opens the window, makes the context current and shows a black frame (so
   * the manager can bind the surface at once). */
  bool init(int surface_id, const VideoConfig* config = NULL);
  void swap();
  /* Whether swap() waits for the display: 1 (from the start) or 0, for a frame
   * that is already late (waiting would cost it a whole refresh more). Kept
   * until changed; nothing happens where the runner or driver has no such
   * choice. */
  void set_swap_interval(int interval);
  /* A picture drawn by the CPU, `width` x `height`, rows `pitch` bytes apart,
   * scaled into the window by the largest whole factor that fits, centred on
   * black, and shown: the only way to show anything on the original NBT
   * (cpu_only()). False where the window has a GL context instead (draw and
   * swap() there), or when the picture does not fit or the display refused.
   * From the thread that called init(). */
  bool present_pixels(const void* pixels, int width, int height, size_t pitch,
                      PixelLayout layout = kPixelsXrgb8888);
  /* The window is shown by present_pixels() alone: no caller GL context. */
  bool cpu_only() const;
  void shutdown();

  /* The next host event; false when there is none (always on the head unit). */
  bool poll_event(HostEvent* out);
  /* A descriptor that becomes readable when host events come (the desktop's
   * X11 connection), for poll(); -1 where there are none (the head unit). */
  int event_fd() const;

  bool ready() const { return ready_; }
  int window_width() const { return win_w_; }
  int window_height() const { return win_h_; }
  EGLDisplay display() const { return dpy_; }
  EGLSurface surface() const { return surf_; }
  EGLContext context() const { return ctx_; }

 private:
  VideoEgl(const VideoEgl&);
  VideoEgl& operator=(const VideoEgl&);

  bool open_host_window(const VideoConfig& config);
  bool init_host_egl();
  bool open_kd(int surface_id);
  bool open_host_cpu();
  void close_host_cpu();
  bool present_host_cpu(const void* pixels, int width, int height, size_t pitch,
                        PixelLayout layout);

  bool ready_;
  int win_w_;
  int win_h_;
  EGLDisplay dpy_;
  EGLSurface surf_;
  EGLContext ctx_;
  VideoNative native_;
  KdPixels* kd_;         /* the original NBT's window, else NULL */
  KdDeadline* deadline_; /* its calls' deadline */
#if NBT_VIDEO_CPU_FRAMES
  struct HostCpu;
  HostCpu* host_cpu_; /* the desktop's window shown by present_pixels() alone, else NULL */
#endif
};

}  // namespace app
}  // namespace nbt

#endif /* NBT_APP_VIDEO_HPP */

// SPDX-License-Identifier: MPL-2.0
#include <GLES2/gl2.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nbt/app/log.hpp"
#include "nbt/app/video.hpp"
#include "nbt/app/video_kd.hpp"
#if defined(__QNXNTO__) && defined(__X86__)
#include "video_kd_pixels.hpp"
#endif
#include "video_panel.hpp"

#if NBT_VIDEO_DESKTOP
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif

#if defined(__QNXNTO__) && defined(__X86__)
/* As on Evo (video_qnx.cpp): a libKD opened at run time may reference the
 * program's kdMain; exported by the program (qnx/exports.list). */
extern "C" int kdMain(int argc, const char* const* argv) {
  (void)argc;
  (void)argv;
  return 1;
}
#endif

namespace nbt {
namespace app {

namespace {

const char kDefaultTitle[] = "NBT App (Host GLES2)";
const int kDefaultHostWidth = 1280;
const int kDefaultHostHeight = 480;

}  // namespace

int host_key_from_x11_keysym(unsigned long keysym) {
#if NBT_VIDEO_DESKTOP
  switch (keysym) {
    case XK_Escape:
      return kHostKeyEscape;
    case XK_Return:
    case XK_KP_Enter:
      return kHostKeyReturn;
    case XK_BackSpace:
      return kHostKeyBackspace;
    case XK_Tab:
      return kHostKeyTab;
    case XK_Up:
      return kHostKeyUp;
    case XK_Down:
      return kHostKeyDown;
    case XK_Left:
      return kHostKeyLeft;
    case XK_Right:
      return kHostKeyRight;
    case XK_Control_L:
      return kHostKeyLeftCtrl;
    case XK_Control_R:
      return kHostKeyRightCtrl;
    case XK_Shift_L:
      return kHostKeyLeftShift;
    case XK_Shift_R:
      return kHostKeyRightShift;
    default:
      break;
  }
  if (keysym >= XK_A && keysym <= XK_Z) return static_cast<int>(keysym - XK_A + 'a');
#endif
  if (keysym >= 0x20 && keysym <= 0x7e) return static_cast<int>(keysym);
  return kHostKeyNone;
}

VideoEgl::VideoEgl()
    : ready_(false),
      win_w_(kDefaultHostWidth),
      win_h_(kDefaultHostHeight),
      dpy_(EGL_NO_DISPLAY),
      surf_(EGL_NO_SURFACE),
      ctx_(EGL_NO_CONTEXT),
      kd_(NULL),
      deadline_(NULL)
#if NBT_VIDEO_CPU_FRAMES
      ,
      host_cpu_(NULL)
#endif
{
  memset(&native_, 0, sizeof(native_));
}

VideoEgl::~VideoEgl() {
  shutdown();
}

#if NBT_VIDEO_DESKTOP
/* NBT_VIDEO_CPU: the desktop's window as the original NBT's, shown by
 * present_pixels() alone (its pixels scaled as the KD window scales them,
 * then put on the X11 window). */
struct VideoEgl::HostCpu {
  unsigned char* pixels; /* the window's, XRGB8888 */
  XImage* image;         /* over them */
  GC gc;
  unsigned frames;
  bool log;
};

namespace {

/* NBT_VIDEO_CPU: unset, empty or "0": off; "WxH": on, that window size; else on. */
bool host_cpu_wanted(int* width, int* height) {
  const char* e = getenv("NBT_VIDEO_CPU");
  if (!e || !e[0] || !strcmp(e, "0")) return false;
  int w = 0, h = 0;
  if (sscanf(e, "%dx%d", &w, &h) == 2 && w > 0 && h > 0 && w <= 4096 && h <= 4096) {
    *width = w;
    *height = h;
  }
  return true;
}

/* The sum of nbt-runner's fake video (runner/fake_gl.c): every byte of each
 * row's pixels. */
uint32_t pixel_sum(const void* pixels, int width, int height, size_t pitch, int bpp) {
  uint32_t sum = 0;
  for (int y = 0; y < height; ++y) {
    const unsigned char* row = static_cast<const unsigned char*>(pixels) + static_cast<size_t>(y) * pitch;
    for (int i = 0; i < width * bpp; ++i) sum = sum * 31 + row[i];
  }
  return sum;
}

}  // namespace

bool VideoEgl::open_host_cpu() {
  Display* xdpy = static_cast<Display*>(native_.x_display);
  HostCpu* c = new (std::nothrow) HostCpu();
  if (!c) return false;
  memset(c, 0, sizeof(*c));
  host_cpu_ = c;
  c->pixels = static_cast<unsigned char*>(
      calloc(static_cast<size_t>(win_w_) * 4, static_cast<size_t>(win_h_)));
  const int screen = DefaultScreen(xdpy);
  if (c->pixels) {
    c->image = XCreateImage(xdpy, DefaultVisual(xdpy, screen),
                            static_cast<unsigned>(DefaultDepth(xdpy, screen)), ZPixmap, 0,
                            reinterpret_cast<char*>(c->pixels), static_cast<unsigned>(win_w_),
                            static_cast<unsigned>(win_h_), 32, win_w_ * 4);
  }
  if (!c->image || c->image->bits_per_pixel != 32) {
    log_info("video: no 32-bit image for the CPU's frames");
    return false;
  }
  c->gc = XCreateGC(xdpy, static_cast<Window>(native_.x_window), 0, NULL);
  const char* log = getenv("NBT_VIDEO_CPU_LOG");
  c->log = log && !strcmp(log, "1");
  log_info("video: desktop window %dx%d shown by the CPU (NBT_VIDEO_CPU)", win_w_, win_h_);
  return true;
}

void VideoEgl::close_host_cpu() {
  HostCpu* c = host_cpu_;
  if (!c) return;
  Display* xdpy = static_cast<Display*>(native_.x_display);
  if (c->gc && xdpy) XFreeGC(xdpy, c->gc);
  if (c->image) {
    c->image->data = NULL; /* freed below, not by Xlib */
    XDestroyImage(c->image);
  }
  free(c->pixels);
  delete c;
  host_cpu_ = NULL;
}

bool VideoEgl::present_host_cpu(const void* pixels, int width, int height, size_t pitch,
                                PixelLayout layout) {
  HostCpu* c = host_cpu_;
  const int bpp = layout == kPixelsRgb565 ? 2 : 4;
  if (!ready_ || !c || !pixels || width <= 0 || height <= 0 || width > win_w_ || height > win_h_ ||
      pitch < static_cast<size_t>(width) * static_cast<size_t>(bpp)) {
    return false;
  }
  const int scale = win_w_ / width < win_h_ / height ? win_w_ / width : win_h_ / height;
  kd::Bitmap bitmap;
  memset(&bitmap, 0, sizeof(bitmap));
  bitmap.pixels = c->pixels;
  bitmap.pitch = win_w_ * 4;
  bitmap.bytes = 4;
  bitmap.offset[0] = 16, bitmap.offset[1] = 8, bitmap.offset[2] = 0;
  bitmap.bits[0] = bitmap.bits[1] = bitmap.bits[2] = 8;
  kd::blit(bitmap, win_w_, win_h_, pixels, layout == kPixelsRgb565 ? kd::kRgb565 : kd::kXrgb8888,
           width, height, pitch, scale, (win_w_ - width * scale) / 2, (win_h_ - height * scale) / 2);
  Display* xdpy = static_cast<Display*>(native_.x_display);
  XPutImage(xdpy, static_cast<Window>(native_.x_window), c->gc, c->image, 0, 0, 0, 0,
            static_cast<unsigned>(win_w_), static_cast<unsigned>(win_h_));
  XFlush(xdpy);
  ++c->frames;
  if (c->log) {
    log_info("video: cpu frame %u %dx%d sum %08x", c->frames, width, height,
             static_cast<unsigned>(pixel_sum(pixels, width, height, pitch, bpp)));
  }
  return true;
}

bool VideoEgl::open_host_window(const VideoConfig& config) {
  win_w_ = config.host_width > 0 ? config.host_width : kDefaultHostWidth;
  win_h_ = config.host_height > 0 ? config.host_height : kDefaultHostHeight;
  Display* xdpy = XOpenDisplay(NULL);
  if (!xdpy) {
    log_info("XOpenDisplay failed (set DISPLAY)");
    return false;
  }
  int screen = DefaultScreen(xdpy);
  Window root = RootWindow(xdpy, screen);
  Window xwin = XCreateSimpleWindow(xdpy, root, 0, 0, static_cast<unsigned>(win_w_),
                                    static_cast<unsigned>(win_h_), 0, 0, 0);
  XStoreName(xdpy, xwin, config.host_title ? config.host_title : kDefaultTitle);
  XSelectInput(xdpy, xwin, KeyPressMask | KeyReleaseMask | StructureNotifyMask | ExposureMask);
  Atom wm_del = XInternAtom(xdpy, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(xdpy, xwin, &wm_del, 1);
  XMapWindow(xdpy, xwin);
  XFlush(xdpy);
  native_.x_display = xdpy;
  native_.x_window = static_cast<uintptr_t>(xwin);
  return true;
}

bool VideoEgl::init_host_egl() {
  Display* xdpy = static_cast<Display*>(native_.x_display);
  typedef EGLDisplay(EGLAPIENTRY * FnGetPlatformDisplay)(EGLenum, void*, const EGLint*);
  FnGetPlatformDisplay get_plat =
      reinterpret_cast<FnGetPlatformDisplay>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
  static const EGLenum kEglPlatformX11 = 0x31D5;
  dpy_ = get_plat ? get_plat(kEglPlatformX11, xdpy, NULL)
                  : eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(xdpy));
  if (dpy_ == EGL_NO_DISPLAY) dpy_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (dpy_ == EGL_NO_DISPLAY) {
    log_info("eglGetDisplay failed err=0x%x", eglGetError());
    return false;
  }
  if (!eglInitialize(dpy_, NULL, NULL)) {
    log_info("eglInitialize failed err=0x%x", eglGetError());
    return false;
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API)) {
    log_info("eglBindAPI failed err=0x%x", eglGetError());
    return false;
  }

  static const EGLint kCfgAttrs[] = {EGL_SURFACE_TYPE,
                                     EGL_WINDOW_BIT,
                                     EGL_RENDERABLE_TYPE,
                                     EGL_OPENGL_ES2_BIT,
                                     EGL_RED_SIZE,
                                     8,
                                     EGL_GREEN_SIZE,
                                     8,
                                     EGL_BLUE_SIZE,
                                     8,
                                     EGL_DEPTH_SIZE,
                                     16,
                                     EGL_STENCIL_SIZE,
                                     8,
                                     EGL_NONE};
  EGLConfig cfg = NULL;
  EGLint num_cfg = 0;
  if (!eglChooseConfig(dpy_, kCfgAttrs, &cfg, 1, &num_cfg) || num_cfg < 1) {
    log_info("eglChooseConfig failed err=0x%x", eglGetError());
    return false;
  }

  surf_ =
      eglCreateWindowSurface(dpy_, cfg, static_cast<EGLNativeWindowType>(native_.x_window), NULL);
  if (surf_ == EGL_NO_SURFACE) {
    log_info("eglCreateWindowSurface failed err=0x%x", eglGetError());
    return false;
  }

  static const EGLint kCtxAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  ctx_ = eglCreateContext(dpy_, cfg, EGL_NO_CONTEXT, kCtxAttrs);
  if (ctx_ == EGL_NO_CONTEXT) {
    log_info("eglCreateContext failed err=0x%x", eglGetError());
    return false;
  }
  if (!eglMakeCurrent(dpy_, surf_, surf_, ctx_)) {
    log_info("eglMakeCurrent failed err=0x%x", eglGetError());
    return false;
  }
  eglSwapInterval(dpy_, 1);
  return true;
}
#endif

#if defined(__QNXNTO__) && defined(__X86__)
namespace {

void kd_expired(void*, const char* call, unsigned ms) {
  log_info("display: %s did not return within %u ms; ending", call, ms);
}

}  // namespace

bool VideoEgl::open_kd(int surface_id) {
  deadline_ = new (std::nothrow) KdDeadline();
  kd_ = new (std::nothrow) KdPixels();
  if (!deadline_ || !kd_ || !deadline_->start(kd_expired, NULL, 1)) {
    log_info("display: no memory or thread for the window");
    return false;
  }
  KdWindowConfig config = {kd::wal_id(surface_id), NULL, NULL, deadline_, 0, 0, 0};
  char why[160] = "";
  if (!kd_->open(config, why, sizeof(why))) {
    log_info("display: no window on WAL id %u: %s", config.wal_id, why);
    return false;
  }
  win_w_ = kd_->width();
  win_h_ = kd_->height();
  char what[64];
  kd_->describe(what, sizeof(what));
  log_info("display: window on WAL id %u (%s)", config.wal_id, what);
  return true;
}
#endif

bool VideoEgl::cpu_only() const {
#if NBT_VIDEO_DESKTOP
  if (host_cpu_) return true;
#endif
  return kd_ != NULL;
}

bool VideoEgl::present_pixels(const void* pixels, int width, int height, size_t pitch,
                              PixelLayout layout) {
#if defined(__QNXNTO__) && defined(__X86__)
  if (!ready_ || !kd_) return false;
  char why[160] = "";
  if (kd_->present(pixels, layout == kPixelsRgb565 ? kd::kRgb565 : kd::kXrgb8888, width, height,
                   pitch, why, sizeof(why))) {
    if (*kd_->late()) log_info("display: %s", kd_->late());
    return true;
  }
  log_info("display: frame not shown: %s", why);
#elif NBT_VIDEO_DESKTOP
  if (host_cpu_) return present_host_cpu(pixels, width, height, pitch, layout);
#else
  (void)pixels, (void)width, (void)height, (void)pitch, (void)layout;
#endif
  return false;
}

bool VideoEgl::init(int surface_id, const VideoConfig* config) {
  shutdown();
  VideoConfig defaults = {kDefaultTitle, kDefaultHostWidth, kDefaultHostHeight};
  const VideoConfig& cfg = config ? *config : defaults;
#if defined(__QNXNTO__) && defined(__X86__)
  (void)cfg;
  if (!open_kd(surface_id)) {
    shutdown();
    return false;
  }
  ready_ = true;
  /* A black frame at once, as below. */
  static const uint32_t kBlack = 0;
  // A GLES window is not usable unless its first frame actually posts.
  // Preserve the established initial-swap behavior for locked windows.
  if (!present_pixels(&kBlack, 1, 1, 4) && kd_->uses_gles()) {
    shutdown();
    return false;
  }
  return true;
#else
#if !NBT_VIDEO_DESKTOP
  (void)cfg;
  if (!panel_video_open(surface_id, &native_, &dpy_, &surf_, &ctx_, &win_w_, &win_h_)) {
    shutdown();
    return false;
  }
#else
  (void)surface_id;
  VideoConfig sized = cfg;
  if (host_cpu_wanted(&sized.host_width, &sized.host_height)) {
    if (!open_host_window(sized) || !open_host_cpu()) {
      shutdown();
      return false;
    }
    ready_ = true;
    static const uint32_t kBlack = 0; /* as on the original NBT */
    (void)present_pixels(&kBlack, 1, 1, 4);
    return true;
  }
  if (!open_host_window(cfg) || !init_host_egl()) {
    shutdown();
    return false;
  }
#endif
  {
    const char* egl_vendor = eglQueryString(dpy_, EGL_VENDOR);
    const char* egl_ver = eglQueryString(dpy_, EGL_VERSION);
    const char* gl_vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* gl_renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* gl_ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    log_debug("EGL vendor=%s version=%s", egl_vendor ? egl_vendor : "?", egl_ver ? egl_ver : "?");
    log_debug("GL vendor=%s renderer=%s version=%s", gl_vendor ? gl_vendor : "?",
              gl_renderer ? gl_renderer : "?", gl_ver ? gl_ver : "?");
  }

  /* An initial black frame at once, so the manager's layer manager binds the surface. */
  glViewport(0, 0, win_w_, win_h_);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  eglSwapBuffers(dpy_, surf_);

  ready_ = true;
  return true;
#endif
}

void VideoEgl::swap() {
#if !defined(__QNXNTO__) || !defined(__X86__)
  if (ready_ && dpy_ != EGL_NO_DISPLAY && surf_ != EGL_NO_SURFACE) {
    eglSwapBuffers(dpy_, surf_);
#ifdef NBT_ENTRYNAV2
    panel_video_swapped(&native_);
#endif
  }
#endif
}

void VideoEgl::set_swap_interval(int interval) {
#if !defined(__QNXNTO__) || !defined(__X86__)
  if (ready_ && dpy_ != EGL_NO_DISPLAY) eglSwapInterval(dpy_, interval ? 1 : 0);
#else
  (void)interval;
#endif
}

void VideoEgl::shutdown() {
  ready_ = false;
#if defined(__QNXNTO__) && defined(__X86__)
  if (kd_) kd_->close();
  delete kd_;
  kd_ = NULL;
  if (deadline_) deadline_->stop();
  delete deadline_;
  deadline_ = NULL;
  memset(&native_, 0, sizeof(native_));
#elif !NBT_VIDEO_DESKTOP
  if (dpy_ != EGL_NO_DISPLAY || native_.screen_ctx || native_.kd_lib) {
    panel_video_close(&native_, &dpy_, &surf_, &ctx_);
  }
#else
  if (dpy_ != EGL_NO_DISPLAY) {
    eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (ctx_ != EGL_NO_CONTEXT) eglDestroyContext(dpy_, ctx_);
    if (surf_ != EGL_NO_SURFACE) eglDestroySurface(dpy_, surf_);
    eglTerminate(dpy_);
  }
  close_host_cpu();
  Display* xdpy = static_cast<Display*>(native_.x_display);
  if (xdpy) {
    if (native_.x_window) XDestroyWindow(xdpy, static_cast<Window>(native_.x_window));
    XCloseDisplay(xdpy);
  }
  memset(&native_, 0, sizeof(native_));
#endif
  ctx_ = EGL_NO_CONTEXT;
  surf_ = EGL_NO_SURFACE;
  dpy_ = EGL_NO_DISPLAY;
}

int VideoEgl::event_fd() const {
#if NBT_VIDEO_DESKTOP
  if (native_.x_display) return ConnectionNumber(static_cast<Display*>(native_.x_display));
#endif
  return -1;
}

bool VideoEgl::poll_event(HostEvent* out) {
  if (!out) return false;
  memset(out, 0, sizeof(*out));
#if NBT_VIDEO_DESKTOP
  Display* xdpy = static_cast<Display*>(native_.x_display);
  if (!xdpy) return false;
  const Atom wm_del = XInternAtom(xdpy, "WM_DELETE_WINDOW", False);
  while (XPending(xdpy) > 0) {
    XEvent ev;
    XNextEvent(xdpy, &ev);
    if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_del) {
      out->type = HostEvent::kClose;
      return true;
    }
    if (ev.type == ConfigureNotify) {
      if (host_cpu_) continue; /* the CPU's window keeps its size */
      if (ev.xconfigure.width > 0 && ev.xconfigure.height > 0 &&
          (ev.xconfigure.width != win_w_ || ev.xconfigure.height != win_h_)) {
        win_w_ = ev.xconfigure.width;
        win_h_ = ev.xconfigure.height;
        out->type = HostEvent::kResize;
        out->width = win_w_;
        out->height = win_h_;
        return true;
      }
    } else if (ev.type == KeyPress || ev.type == KeyRelease) {
      const int key = host_key_from_x11_keysym(XLookupKeysym(&ev.xkey, 0));
      if (key == kHostKeyNone) continue;
      out->type = (ev.type == KeyPress) ? HostEvent::kKeyDown : HostEvent::kKeyUp;
      out->key = key;
      return true;
    }
  }
#endif
  return false;
}

}  // namespace app
}  // namespace nbt

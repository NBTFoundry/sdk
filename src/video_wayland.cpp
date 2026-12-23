// SPDX-License-Identifier: MPL-2.0
// The panel window of the EntryNav2: a Wayland surface with an OpenGL ES 2
// context, known to the unit's LayerManager by the manager's surface number.
// The manager places and shows it there, as on NBT Evo.
#include "video_panel.hpp"

#ifdef NBT_ENTRYNAV2

#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>

#include "nbt/app/log.hpp"

extern "C" {
// The unit's libwayland-client: its public interface, no header of it needed.
struct wl_proxy;
struct wl_interface;
extern const struct wl_interface wl_registry_interface, wl_compositor_interface,
    wl_surface_interface;
struct wl_proxy* wl_proxy_marshal_constructor(struct wl_proxy* proxy, uint32_t opcode,
                                              const struct wl_interface* interface, ...);
void wl_proxy_marshal(struct wl_proxy* proxy, uint32_t opcode, ...);
int wl_proxy_add_listener(struct wl_proxy* proxy, void (**listener)(void), void* data);
void wl_proxy_destroy(struct wl_proxy* proxy);
struct wl_proxy* wl_display_connect(const char* name);
void wl_display_disconnect(struct wl_proxy* display);
int wl_display_roundtrip(struct wl_proxy* display);
int wl_display_flush(struct wl_proxy* display);
int wl_display_get_fd(struct wl_proxy* display);
int wl_display_prepare_read(struct wl_proxy* display);
int wl_display_read_events(struct wl_proxy* display);
void wl_display_cancel_read(struct wl_proxy* display);
int wl_display_dispatch_pending(struct wl_proxy* display);
// GENIVI's LayerManager client.
int ilm_initWithNativedisplay(struct wl_proxy* display);
int ilm_destroy(void);
int ilm_getScreenIDs(unsigned* count, unsigned** ids);
int ilm_getScreenResolution(unsigned screen, unsigned* width, unsigned* height);
int ilm_surfaceCreate(struct wl_proxy* native, int width, int height, int format, unsigned* id);
int ilm_surfaceRemove(unsigned id);
int ilm_commitChanges(void);
}

namespace nbt {
namespace app {

namespace {

enum {  // requests, by their place in the protocol
  kDisplayGetRegistry = 1,
  kRegistryBind = 0,
  kCompositorCreateSurface = 0,
  kSurfaceDestroy = 0
};

/* VideoNative's fields on this unit. */
struct Window {
  struct wl_proxy* display; /* screen_ctx */
  struct wl_proxy* surface; /* screen_win */
  void* egl_lib;            /* kd_lib: the driver's wl_egl_window functions */
  void* egl_window;         /* kd_win */
  unsigned id;              /* x_window: LayerManager's number, 0 until it has it */
  bool ilm;                 /* LayerManager's client runs */
  EGLDisplay dpy;
  EGLSurface surf;
  EGLContext ctx;
};

void on_global(void* data, struct wl_proxy* registry, uint32_t name, const char* interface,
               uint32_t) {
  struct wl_proxy** compositor = static_cast<struct wl_proxy**>(data);
  if (!*compositor && !strcmp(interface, "wl_compositor")) {
    *compositor = wl_proxy_marshal_constructor(registry, kRegistryBind, &wl_compositor_interface,
                                               name, interface, 1u, NULL);
  }
}

void on_global_remove(void*, struct wl_proxy*, uint32_t) {}

struct RegistryEvents {
  void (*global)(void*, struct wl_proxy*, uint32_t, const char*, uint32_t);
  void (*removed)(void*, struct wl_proxy*, uint32_t);
};
RegistryEvents g_registry_events = {on_global, on_global_remove};

bool failed(const char* what, int code) {
  log_info("display: %s (%d)", what, code);
  return false;
}

bool open_surface(Window* w) {
  w->display = wl_display_connect(NULL);
  if (!w->display) return failed("no Wayland compositor, errno", errno);
  struct wl_proxy* compositor = NULL;
  struct wl_proxy* registry =
      wl_proxy_marshal_constructor(w->display, kDisplayGetRegistry, &wl_registry_interface, NULL);
  if (registry) {
    if (!wl_proxy_add_listener(registry, reinterpret_cast<void (**)(void)>(&g_registry_events),
                               &compositor)) {
      (void)wl_display_roundtrip(w->display);
    }
    wl_proxy_destroy(registry);
  }
  if (!compositor) return failed("the compositor gives no wl_compositor, errno", errno);
  w->surface = wl_proxy_marshal_constructor(compositor, kCompositorCreateSurface,
                                            &wl_surface_interface, NULL);
  wl_proxy_destroy(compositor);
  return w->surface ? true : failed("no Wayland surface, errno", errno);
}

/* LayerManager's screen 0's size, or the panel this unit is known to have. */
void panel_size(int* width, int* height) {
  *width = 1280;
  *height = 480;
  unsigned count = 0, *ids = NULL, w = 0, h = 0;
  if (!ilm_getScreenIDs(&count, &ids) && count && ids && !ilm_getScreenResolution(ids[0], &w, &h) &&
      w >= 320 && w <= 4096 && h >= 200 && h <= 4096) {
    *width = static_cast<int>(w);
    *height = static_cast<int>(h);
  }
  free(ids);
}

bool open_egl(Window* w, int width, int height) {
  w->egl_lib = dlopen("libpvr_wlegl.so", RTLD_NOW);
  if (!w->egl_lib) {
    log_info("display: %s", dlerror());
    return false;
  }
  typedef void* (*FnCreate)(struct wl_proxy*, int, int);
  FnCreate create = reinterpret_cast<FnCreate>(dlsym(w->egl_lib, "wl_egl_window_create"));
  w->egl_window = create ? create(w->surface, width, height) : NULL;
  if (!w->egl_window) return failed("no window for EGL, errno", errno);

  w->dpy = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(w->display));
  if (w->dpy == EGL_NO_DISPLAY || !eglInitialize(w->dpy, NULL, NULL) ||
      !eglBindAPI(EGL_OPENGL_ES_API)) {
    return failed("EGL does not start, error", eglGetError());
  }
  /* The best first: with depth and stencil, then without. */
  static const EGLint kDepth[][2] = {{16, 8}, {16, 0}, {0, 0}};
  EGLConfig config = NULL;
  EGLint found = 0;
  for (size_t i = 0; i < sizeof(kDepth) / sizeof(kDepth[0]) && !found; ++i) {
    const EGLint wanted[] = {EGL_SURFACE_TYPE,
                             EGL_WINDOW_BIT,
                             EGL_RENDERABLE_TYPE,
                             EGL_OPENGL_ES2_BIT,
                             EGL_RED_SIZE,
                             8,
                             EGL_GREEN_SIZE,
                             8,
                             EGL_BLUE_SIZE,
                             8,
                             EGL_ALPHA_SIZE,
                             8,
                             EGL_DEPTH_SIZE,
                             kDepth[i][0],
                             EGL_STENCIL_SIZE,
                             kDepth[i][1],
                             EGL_NONE};
    if (!eglChooseConfig(w->dpy, wanted, &config, 1, &found)) found = 0;
  }
  if (!found) return failed("no OpenGL ES 2 configuration, error", eglGetError());
  static const EGLint kEs2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  w->surf = eglCreateWindowSurface(w->dpy, config,
                                   reinterpret_cast<EGLNativeWindowType>(w->egl_window), NULL);
  if (w->surf == EGL_NO_SURFACE) return failed("EGL refuses the window, error", eglGetError());
  w->ctx = eglCreateContext(w->dpy, config, EGL_NO_CONTEXT, kEs2);
  if (w->ctx == EGL_NO_CONTEXT || !eglMakeCurrent(w->dpy, w->surf, w->surf, w->ctx)) {
    return failed("no OpenGL ES 2 context, error", eglGetError());
  }
  (void)eglSwapInterval(w->dpy, 1);
  return true;
}

bool register_surface(Window* w, int surface_id, int width, int height) {
  if (surface_id <= 0) return true;
  unsigned id = static_cast<unsigned>(surface_id);
  int refused = ilm_surfaceCreate(w->surface, width, height, 0, &id);
  if (refused) return failed("LayerManager refuses the surface, error", refused);
  w->id = id;
  refused = ilm_commitChanges();
  return refused ? failed("LayerManager does not take the surface, error", refused) : true;
}

void close_window(Window* w) {
  if (w->dpy != EGL_NO_DISPLAY) {
    eglMakeCurrent(w->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (w->ctx != EGL_NO_CONTEXT) eglDestroyContext(w->dpy, w->ctx);
    if (w->surf != EGL_NO_SURFACE) eglDestroySurface(w->dpy, w->surf);
  }
  if (w->egl_window) {
    typedef void (*FnDestroy)(void*);
    FnDestroy destroy = reinterpret_cast<FnDestroy>(dlsym(w->egl_lib, "wl_egl_window_destroy"));
    if (destroy) destroy(w->egl_window);
  }
  if (w->dpy != EGL_NO_DISPLAY) eglTerminate(w->dpy);
  if (w->id) {
    (void)ilm_surfaceRemove(w->id);
    (void)ilm_commitChanges();
  }
  if (w->ilm) (void)ilm_destroy();
  if (w->surface) {
    wl_proxy_marshal(w->surface, kSurfaceDestroy);
    wl_proxy_destroy(w->surface);
  }
  if (w->display) {
    (void)wl_display_flush(w->display);
    wl_display_disconnect(w->display);
  }
  if (w->egl_lib) dlclose(w->egl_lib);
}

}  // namespace

bool panel_video_open(int surface_id, VideoNative* native, EGLDisplay* dpy, EGLSurface* surf,
                      EGLContext* ctx, int* win_w, int* win_h) {
  Window w;
  memset(&w, 0, sizeof(w));
  w.dpy = EGL_NO_DISPLAY;
  w.surf = EGL_NO_SURFACE;
  w.ctx = EGL_NO_CONTEXT;
  int width = 0, height = 0;
  bool ok = open_surface(&w);
  if (ok) {
    const int refused = ilm_initWithNativedisplay(w.display);
    w.ilm = !refused;
    ok = w.ilm || failed("LayerManager's client does not start, error", refused);
  }
  if (ok) {
    panel_size(&width, &height);
    ok = open_egl(&w, width, height) && register_surface(&w, surface_id, width, height);
  }
  if (!ok) {
    close_window(&w);
    return false;
  }
  log_info("display: window %dx%d on surface %d", width, height, surface_id);
  native->screen_ctx = w.display;
  native->screen_win = w.surface;
  native->kd_lib = w.egl_lib;
  native->kd_win = w.egl_window;
  native->x_window = w.id;
  *dpy = w.dpy;
  *surf = w.surf;
  *ctx = w.ctx;
  *win_w = width;
  *win_h = height;
  return true;
}

void panel_video_close(VideoNative* native, EGLDisplay* dpy, EGLSurface* surf, EGLContext* ctx) {
  Window w;
  w.display = static_cast<struct wl_proxy*>(native->screen_ctx);
  w.surface = static_cast<struct wl_proxy*>(native->screen_win);
  w.egl_lib = native->kd_lib;
  w.egl_window = native->kd_win;
  w.id = static_cast<unsigned>(native->x_window);
  w.ilm = w.display != NULL; /* an open window always has it */
  w.dpy = *dpy;
  w.surf = *surf;
  w.ctx = *ctx;
  close_window(&w);
  memset(native, 0, sizeof(*native));
  *dpy = EGL_NO_DISPLAY;
  *surf = EGL_NO_SURFACE;
  *ctx = EGL_NO_CONTEXT;
}

/* LayerManager's client reads the same connection in a thread of its own: only
 * a prepared read may take from it. */
void panel_video_swapped(VideoNative* native) {
  struct wl_proxy* display = static_cast<struct wl_proxy*>(native->screen_ctx);
  if (!display) return;
  while (wl_display_prepare_read(display)) {
    if (wl_display_dispatch_pending(display) < 0) return;
  }
  struct pollfd ready = {wl_display_get_fd(display), POLLIN, 0};
  if (poll(&ready, 1, 0) > 0) {
    (void)wl_display_read_events(display);
  } else {
    wl_display_cancel_read(display);
  }
  (void)wl_display_dispatch_pending(display);
}

}  // namespace app
}  // namespace nbt

#endif /* NBT_ENTRYNAV2 */

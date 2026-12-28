// SPDX-License-Identifier: MPL-2.0
// The original NBT's window (nbt/app/video_kd.hpp): a KD window on a WAL id,
// its EGL window surface locked and written by the CPU, and the deadline its
// calls run under.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/video_kd.hpp"

namespace nbt {
namespace app {
namespace {

const unsigned kOpenMs = 4000, kCallMs = 2000, kSliceMs = 100;

uint64_t monotonic_ms() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u;
}

}  // namespace

// --- KdDeadline ---

KdDeadline::KdDeadline()
    : running_(false),
      quit_(false),
      call_(NULL),
      ms_(0),
      waited_ms_(0),
      seen_ms_(0),
      expired_(NULL),
      context_(NULL),
      status_(0) {
  pthread_mutex_init(&mutex_, NULL);
  pthread_cond_init(&wake_, NULL);
  memset(&thread_, 0, sizeof(thread_));
}

KdDeadline::~KdDeadline() {
  stop();
  pthread_cond_destroy(&wake_);
  pthread_mutex_destroy(&mutex_);
}

bool KdDeadline::start(Expired expired, void* context, int status) {
  stop();
  expired_ = expired;
  context_ = context;
  status_ = status;
  quit_ = false;
  call_ = NULL;
  running_ = pthread_create(&thread_, NULL, &KdDeadline::run, this) == 0;
  return running_;
}

void KdDeadline::stop() {
  if (!running_) return;
  pthread_mutex_lock(&mutex_);
  quit_ = true;
  pthread_cond_signal(&wake_);
  pthread_mutex_unlock(&mutex_);
  pthread_join(thread_, NULL);
  running_ = false;
}

void KdDeadline::arm(const char* call, unsigned ms) {
  if (!running_) return;
  pthread_mutex_lock(&mutex_);
  call_ = call ? call : "a display call";
  ms_ = ms;
  waited_ms_ = 0;
  seen_ms_ = monotonic_ms();
  pthread_cond_signal(&wake_);
  pthread_mutex_unlock(&mutex_);
}

void KdDeadline::disarm() {
  if (!running_) return;
  pthread_mutex_lock(&mutex_);
  call_ = NULL;
  pthread_mutex_unlock(&mutex_);
}

void* KdDeadline::run(void* self) {
  static_cast<KdDeadline*>(self)->watch();
  return NULL;
}

void KdDeadline::watch() {
  pthread_mutex_lock(&mutex_);
  while (!quit_) {
    if (!call_) {
      pthread_cond_wait(&wake_, &mutex_);
      continue;
    }
    // Between two looks lies one slice. Much more means that the process stood
    // still (iDrive took the screen in the middle of a frame and the manager
    // stopped it): that time is not the call's, one slice is counted for it.
    const uint64_t now_ms = monotonic_ms();
    const uint64_t step = now_ms - seen_ms_;
    seen_ms_ = now_ms;
    waited_ms_ += step > 2 * kSliceMs ? kSliceMs : step;
    if (waited_ms_ >= ms_) {
      const char* call = call_;
      const unsigned ms = ms_;
      pthread_mutex_unlock(&mutex_);
      if (expired_) expired_(context_, call, ms);
      _exit(status_);  // the call never came back: nothing else is safe
    }
    // In short slices on the realtime clock the condition waits on: the
    // monotonic one decides, so a clock set meanwhile changes nothing.
    timeval now;
    gettimeofday(&now, NULL);
    const uint64_t at_us = static_cast<uint64_t>(now.tv_sec) * 1000000u +
                           static_cast<uint64_t>(now.tv_usec) + kSliceMs * 1000u;
    timespec until;
    until.tv_sec = static_cast<time_t>(at_us / 1000000u);
    until.tv_nsec = static_cast<long>(at_us % 1000000u) * 1000L;
    (void)pthread_cond_timedwait(&wake_, &mutex_, &until);
  }
  pthread_mutex_unlock(&mutex_);
}

// --- KdWindow ---

KdWindow::KdWindow()
    : deadline_(NULL),
      call_ms_(kCallMs),
      display_(NULL),
      context_(NULL),
      window_(NULL),
      surface_(NULL),
      width_(0),
      height_(0),
      wal_id_(0),
      loaded_(false),
      mode_(kLocked),
      lock_unavailable_(false) {
  memset(&api_, 0, sizeof(api_));
  memset(&config_, 0, sizeof(config_));
}

KdWindow::~KdWindow() {
  close();
}

void KdWindow::arm(const char* call, unsigned ms) {
  if (deadline_) deadline_->arm(call, ms);
}

void KdWindow::disarm() {
  if (deadline_) deadline_->disarm();
}

bool KdWindow::open(const KdWindowConfig& config, char* why, size_t size, Mode mode) {
  close();
  mode_ = mode;
  lock_unavailable_ = false;
  if (config.wal_id < 0x1000 || config.wal_id > 0x7ffffff) {
    snprintf(why, size, "WAL id %u is not a private one", config.wal_id);
    return false;
  }
  const char* device = config.wal_device ? config.wal_device : "/dev/WAL";
  if (access(device, F_OK)) {
    snprintf(why, size, "no WAL server (%s)", device);
    return false;
  }
  deadline_ = config.deadline;
  call_ms_ = config.call_ms ? config.call_ms : kCallMs;
  // The libraries' own start-up too can hang: under the deadline from here.
  arm("opening the display", config.open_ms ? config.open_ms : kOpenMs);
  const bool ok = create(config, why, size);
  disarm();
  if (!ok) close();
  return ok;
}

bool KdWindow::create(const KdWindowConfig& config, char* why, size_t size) {
  if (!kd::load(api_, config.lib_dir ? config.lib_dir : "/lib", why, size)) return false;
  loaded_ = true;
  if (mode_ == kLocked && !api_.eglLockSurfaceKHR) {
    lock_unavailable_ = true;
    snprintf(why, size, "EGL has no lock surface");
    return false;
  }
  width_ = 1280;
  height_ = 480;
  (void)kd::desktop_size(api_, &width_, &height_);
  kd::EGLint major = 0, minor = 0;
  display_ = api_.eglGetDisplay(NULL);
  if (!display_ || !api_.eglInitialize(display_, &major, &minor)) {
    snprintf(why, size, "EGL init (EGL error 0x%x)", static_cast<unsigned>(api_.eglGetError()));
    display_ = NULL;
    return false;
  }
  // Some NBT drivers advertise a lockable window that has no renderable client API.
  // Realizing and presenting that configuration can crash the display driver.
  kd::EGLConfig chosen = mode_ == kGles2 ? kd::choose_gles_config(api_, display_, config_)
                                         : kd::choose_config(api_, display_, config.config_id, true,
                                                             false, config_, true);
  if (!chosen) {
    lock_unavailable_ = mode_ == kLocked;
    snprintf(why, size, "%s",
             lock_unavailable_ ? "no window config with both a lock surface and a client API"
                               : "no GLES 2 window config");
    return false;
  }
  char caption[16];
  snprintf(caption, sizeof(caption), "%u", config.wal_id);
  const kd::KDint wanted[2] = {width_, height_};
  window_ = api_.kdCreateWindow(display_, chosen, NULL);
  kd::NativeWindow native = NULL;
  if (!window_ || api_.kdSetWindowPropertycv(window_, kd::kKdWindowCaption, caption) ||
      api_.kdSetWindowPropertyiv(window_, kd::kKdWindowSize, wanted) ||
      api_.kdRealizeWindow(window_, &native)) {
    snprintf(why, size, "KD window %s", window_ ? "not realized" : "not created");
    return false;
  }
  surface_ = api_.eglCreateWindowSurface(display_, chosen, native, NULL);
  kd::EGLint w = 0, h = 0;
  if (!surface_ || !api_.eglQuerySurface(display_, surface_, kd::kEglWidth, &w) ||
      !api_.eglQuerySurface(display_, surface_, kd::kEglHeight, &h)) {
    snprintf(why, size, "window surface (EGL error 0x%x)",
             static_cast<unsigned>(api_.eglGetError()));
    return false;
  }
  width_ = w > 0 && w <= 4096 ? w : width_;
  height_ = h > 0 && h <= 4096 ? h : height_;
  if (mode_ == kGles2) {
    const kd::EGLint es2[] = {kd::kEglContextClientVersion, 2, kd::kEglNone};
    if (api_.eglBindAPI(kd::kEglOpenGlEsApi)) {
      context_ = api_.eglCreateContext(display_, chosen, NULL, es2);
    }
    if (!context_ || !api_.eglMakeCurrent(display_, surface_, surface_, context_)) {
      snprintf(why, size, "GLES context (EGL error 0x%x)",
               static_cast<unsigned>(api_.eglGetError()));
      return false;
    }
  }
  wal_id_ = config.wal_id;
  return true;
}

bool KdWindow::swap() {
  if (api_.eglSwapBuffers(display_, surface_)) return true;
  // A surface that wants a context current to be posted: one, current for the swap
  // only (a locked surface must not be current).
  if (!context_ && config_.es2() && api_.eglBindAPI(kd::kEglOpenGlEsApi)) {
    const kd::EGLint es2[] = {kd::kEglContextClientVersion, 2, kd::kEglNone};
    kd::EGLConfig configs[64];
    kd::EGLint count = 0;
    if (api_.eglGetConfigs(display_, configs, 64, &count)) {
      for (kd::EGLint i = 0; i < count && i < 64 && !context_; ++i) {
        kd::ConfigInfo c;
        if (kd::config_info(api_, display_, configs[i], c) && c.id == config_.id) {
          context_ = api_.eglCreateContext(display_, configs[i], NULL, es2);
        }
      }
    }
  }
  return context_ && api_.eglMakeCurrent(display_, surface_, surface_, context_) &&
         api_.eglSwapBuffers(display_, surface_) && api_.eglMakeCurrent(display_, NULL, NULL, NULL);
}

bool KdWindow::present(const void* pixels, kd::Source source, int width, int height, size_t pitch,
                       char* why, size_t size) {
  if (!surface_ || mode_ != kLocked) {
    snprintf(why, size, "no locked window");
    return false;
  }
  const size_t bytes = source == kd::kXrgb8888 ? 4 : 2;
  if (!pixels || width <= 0 || height <= 0 || width > width_ || height > height_ ||
      pitch < static_cast<size_t>(width) * bytes) {
    snprintf(why, size, "picture %dx%d does not fit the window %dx%d", width, height, width_,
             height_);
    return false;
  }
  const int scale = width_ / width < height_ / height ? width_ / width : height_ / height;
  const int x = (width_ - width * scale) / 2, y = (height_ - height * scale) / 2;
  arm("presenting a frame", call_ms_);
  kd::Bitmap bitmap;
  bool ok = kd::lock(api_, display_, surface_, config_, width_, height_, &bitmap, why, size);
  if (ok) {
    kd::blit(bitmap, width_, height_, pixels, source, width, height, pitch, scale, x, y);
    ok = kd::unlock(api_, display_, surface_, why, size);
  }
  if (ok && !swap()) {
    snprintf(why, size, "swap (EGL error 0x%x)", static_cast<unsigned>(api_.eglGetError()));
    ok = false;
  }
  disarm();
  return ok;
}

bool KdWindow::swap_gles(char* why, size_t size) {
  if (!surface_ || mode_ != kGles2) {
    snprintf(why, size, "no GLES window");
    return false;
  }
  arm("posting a GLES frame", call_ms_);
  const bool ok = api_.eglSwapBuffers(display_, surface_);
  if (!ok) {
    snprintf(why, size, "GLES swap (EGL error 0x%x)", static_cast<unsigned>(api_.eglGetError()));
  }
  disarm();
  return ok;
}

void KdWindow::close() {
  if (loaded_) arm("closing the display", call_ms_);
  if (display_) (void)api_.eglMakeCurrent(display_, NULL, NULL, NULL);
  if (surface_) (void)api_.eglDestroySurface(display_, surface_);
  if (context_) (void)api_.eglDestroyContext(display_, context_);
  // The window before eglTerminate, as OpenKODE wants.
  if (window_) (void)api_.kdDestroyWindow(window_);
  if (display_) (void)api_.eglTerminate(display_);
  if (loaded_) disarm();
  kd::unload(api_);
  surface_ = context_ = window_ = display_ = NULL;
  memset(&config_, 0, sizeof(config_));
  width_ = height_ = 0;
  wal_id_ = 0;
  loaded_ = false;
}

void KdWindow::describe(char* out, size_t size) const {
  snprintf(out, size, "%sconfig %d, %d-bit, %dx%d", mode_ == kGles2 ? "GLES " : "",
           static_cast<int>(config_.id), static_cast<int>(config_.buffer), width_, height_);
}

}  // namespace app
}  // namespace nbt

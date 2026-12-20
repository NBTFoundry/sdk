// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/audio_a2i.hpp"

#include <dlfcn.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/log.hpp"

namespace nbt {
namespace app {

namespace {

typedef int (*OpenFn)(void** handle, const A2iParams* params);
typedef int (*HandleFn)(void* handle);
typedef int (*CloseFn)(void** handle);
typedef int (*GetBufferFn)(void* handle, void** buffer, uint32_t* bytes);
typedef int (*WriteFn)(void* handle, const void* buffer, uint32_t bytes, uint32_t flags);

enum { F_OPEN = 0, F_START, F_STOP, F_CLOSE, F_NOTIFY, F_GET_BUFFER, F_WRITE, F_COUNT };
const char* const kNames[F_COUNT] = {
    "A2I_Client_Open",     "A2I_Client_Start",           "A2I_Client_Stop",
    "A2I_Client_Close",    "A2I_Client_GetNotification", "A2I_Client_GetBuffer",
    "A2I_Client_Out_Write"};

#ifdef __QNXNTO__
/* The head unit's layout: the endpoint name at 0x24, 0x50 bytes in all. */
typedef char A2iEndpointOffset[offsetof(A2iParams, endpoint) == 0x24 ? 1 : -1];
typedef char A2iParamsSize[sizeof(A2iParams) == 0x50 ? 1 : -1];
#endif

/* Give up on a buffer after half a second without one coming free (each
 * GetNotification waits at most the params' timeout, 185 ms at least), so a
 * stopped input is taken back at once. */
const uint64_t kMaxWaitUs = 500000;

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

/* The library and its functions into `fn`: its handle, or NULL. NBT Evo keeps
 * it in /opt/mm/lib, the original NBT in /opt/sys/lib (on the library path). */
void* load_library(void** fn) {
  const char* path = getenv("NBT_A2I_LIB");
  void* lib = NULL;
  if (!path || !path[0]) {
    path = "/opt/mm/lib/liba2i_client.so";
    lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) path = "liba2i_client.so";
  }
  if (!lib) lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    log_info("a2i: cannot load %s: %s", path, dlerror());
    return NULL;
  }
  for (int i = 0; i < F_COUNT; ++i) {
    fn[i] = dlsym(lib, kNames[i]);
    if (!fn[i]) {
      log_info("a2i: %s has no %s", path, kNames[i]);
      dlclose(lib);
      return NULL;
    }
  }
  return lib;
}

}  // namespace

void a2i_fill_format(A2iParams* params, const char* endpoint, const A2iFormat& format,
                     bool capture) {
  memset(params, 0, sizeof(*params));
  const int channels = format.channels == 1 ? 1 : 2;
  params->magic = kA2iMagic;
  params->direction = capture ? 1 : 0;
  params->one = 1;
  params->buffers = static_cast<uint32_t>(format.buffers);
  params->buffer_bytes = static_cast<uint32_t>(format.buffer_bytes);
  params->channels = static_cast<uint32_t>(channels);
  params->sample_bytes = 2;
  params->rate = static_cast<uint32_t>(format.rate);
  params->endpoint = endpoint;
  params->stereo = channels == 2 ? 1 : 0;
  params->format = 0;
  params->cookie = format.cookie;
  const uint64_t ms = 2000ull * static_cast<uint64_t>(format.buffer_bytes) *
                      static_cast<uint64_t>(format.buffers) /
                      (2ull * static_cast<uint64_t>(channels) * static_cast<uint64_t>(format.rate));
  // Never below the media player's own (8 buffers of 2048 bytes).
  params->timeout_ms =
      format.timeout_ms ? format.timeout_ms : static_cast<uint32_t>(ms < 185 ? 185 : ms);
}

void a2i_fill_params(A2iParams* params, const char* endpoint, int rate, int buffer_bytes,
                     int buffers) {
  const A2iFormat format = {2, rate, buffer_bytes, buffers, kA2iCookie, 0};
  a2i_fill_format(params, endpoint, format, false);
}

bool a2i_endpoint_valid(const char* endpoint) {
  if (!endpoint) return false;
  if (endpoint[0] == '/') ++endpoint;
  if (!endpoint[0]) return false;
  size_t n = 0;
  for (; endpoint[n]; ++n) {
    const char c = endpoint[n];
    const bool ok =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok || n >= 31) return false;
  }
  return true;
}

A2iOutput::A2iOutput()
    : lib_(NULL),
      handle_(NULL),
      cur_(NULL),
      cur_size_(0),
      cur_fill_(0),
      errors_(0) {
  memset(fn_, 0, sizeof(fn_));
  memset(&format_, 0, sizeof(format_));
  endpoint_[0] = '\0';
}

A2iOutput::~A2iOutput() {
  close();
}

bool A2iOutput::load() {
  if (!lib_) lib_ = load_library(fn_);
  return lib_ != NULL;
}

bool A2iOutput::open(const char* endpoint, int rate, int buffer_bytes, int buffers) {
  const A2iFormat format = {2, rate, buffer_bytes, buffers, kA2iCookie, 0};
  return open(endpoint, format);
}

bool A2iOutput::open(const char* endpoint, const A2iFormat& format) {
  if (handle_) return true;
  if (!a2i_endpoint_valid(endpoint) || !load()) return false;
  A2iParams params;
  a2i_fill_format(&params, endpoint, format, false);
  void* handle = NULL;
  const int rc = reinterpret_cast<OpenFn>(fn_[F_OPEN])(&handle, &params);
  if (rc != 0 || !handle) {
    log_info("a2i: open %s failed: %d", endpoint, rc);
    return false;
  }
  handle_ = handle;
  errors_ = 0;
  if (endpoint != endpoint_) snprintf(endpoint_, sizeof(endpoint_), "%s", endpoint);
  format_ = format;
  /* As the head unit's own clients: every buffer queued with silence, then Start. */
  int primed = 0;
  while (primed < format.buffers && next_buffer(false)) {
    memset(cur_, 0, cur_size_);
    cur_fill_ = cur_size_;
    if (!flush_buffer()) break;
    ++primed;
  }
  const int started = reinterpret_cast<HandleFn>(fn_[F_START])(handle_);
  log_info("a2i: %s open, %d Hz x%d, %d-byte buffers x%d, cookie 0x%08x, %d primed, start=%d",
           endpoint, format.rate, format.channels == 1 ? 1 : 2, format.buffer_bytes,
           format.buffers, static_cast<unsigned>(format.cookie), primed, started);
  return true;
}

bool A2iOutput::next_buffer(bool wait) {
  const uint64_t since = wait ? now_us() : 0;
  for (;;) {
    void* buffer = NULL;
    uint32_t bytes = 0;
    const int rc = reinterpret_cast<GetBufferFn>(fn_[F_GET_BUFFER])(handle_, &buffer, &bytes);
    if (rc == 0 && buffer && bytes > 0) {
      cur_ = static_cast<uint8_t*>(buffer);
      cur_size_ = bytes;
      cur_fill_ = 0;
      return true;
    }
    if (rc != kA2iNoBuffer) {
      if (++errors_ <= 5) log_info("a2i: get buffer failed: %d", rc);
      return false;
    }
    if (!wait) return false;
    if (now_us() - since >= kMaxWaitUs) break;
    reinterpret_cast<HandleFn>(fn_[F_NOTIFY])(handle_);
  }
  if (++errors_ <= 5) log_info("a2i: no buffer came free");
  return false;
}

bool A2iOutput::flush_buffer() {
  const int rc = reinterpret_cast<WriteFn>(fn_[F_WRITE])(handle_, cur_, cur_fill_, 0);
  cur_ = NULL;
  cur_size_ = cur_fill_ = 0;
  if (rc != 0 && ++errors_ <= 5) log_info("a2i: write failed: %d", rc);
  return rc == 0;
}

bool A2iOutput::write(const int16_t* pcm, int frames) {
  if (!handle_ || frames <= 0) return false;
  const uint8_t* src = reinterpret_cast<const uint8_t*>(pcm);
  uint32_t left = static_cast<uint32_t>(frames) * (format_.channels == 1 ? 2u : 4u);
  while (left > 0) {
    if (!cur_ && !next_buffer(true)) return false;
    uint32_t n = cur_size_ - cur_fill_;
    if (n > left) n = left;
    memcpy(cur_ + cur_fill_, src, n);
    cur_fill_ += n;
    src += n;
    left -= n;
    if (cur_fill_ == cur_size_ && !flush_buffer()) return false;
  }
  return true;
}

bool A2iOutput::restart() {
  if (!handle_) return false;
  const int rc = reinterpret_cast<HandleFn>(fn_[F_START])(handle_);
  return rc == 0;
}

bool A2iOutput::reopen() {
  if (!endpoint_[0]) return false;
  close();
  return open(endpoint_, format_);
}

void A2iOutput::close() {
  if (handle_) {
    cur_ = NULL;
    cur_size_ = cur_fill_ = 0;
    reinterpret_cast<HandleFn>(fn_[F_STOP])(handle_);
    reinterpret_cast<CloseFn>(fn_[F_CLOSE])(&handle_);
    handle_ = NULL;
    log_info("a2i: closed");
  }
  if (lib_) {
    dlclose(lib_);
    lib_ = NULL;
  }
}

A2iInput::A2iInput()
    : lib_(NULL), handle_(NULL), cookie_(0), timeout_ms_(0), errors_(0) {
  memset(fn_, 0, sizeof(fn_));
}

A2iInput::~A2iInput() {
  close();
}

bool A2iInput::open(const char* endpoint, const A2iFormat& format, const uint32_t* cookies,
                    int count) {
  if (handle_) return true;
  if (!a2i_endpoint_valid(endpoint) || count <= 0) return false;
  if (!lib_ && !(lib_ = load_library(fn_))) return false;
  for (int i = 0; i < count && !handle_; ++i) {
    A2iFormat with = format;
    with.cookie = cookies[i];
    A2iParams params;
    a2i_fill_format(&params, endpoint, with, true);
    void* handle = NULL;
    const int rc = reinterpret_cast<OpenFn>(fn_[F_OPEN])(&handle, &params);
    if (rc != 0 || !handle) {
      log_info("a2i: capture %s (cookie 0x%08x) failed: %d", endpoint,
               static_cast<unsigned>(cookies[i]), rc);
      continue;
    }
    handle_ = handle;
    cookie_ = cookies[i];
    timeout_ms_ = params.timeout_ms;
  }
  if (!handle_) {
    close();
    return false;
  }
  const int started = reinterpret_cast<HandleFn>(fn_[F_START])(handle_);
  log_info("a2i: capture %s open, %d Hz x%d, %d-byte buffers, cookie 0x%08x, start=%d", endpoint,
           format.rate, format.channels, format.buffer_bytes, static_cast<unsigned>(cookie_),
           started);
  if (started != 0) {
    close();
    return false;
  }
  errors_ = 0;
  return true;
}

/* As the head unit's capture clients: GetNotification until a buffer is
 * ready, then GetBuffer hands it over. */
int A2iInput::read(const uint8_t** data) {
  if (!handle_) return -1;
  const uint64_t since = now_us();
  while (reinterpret_cast<HandleFn>(fn_[F_NOTIFY])(handle_) != 0) {
    if (now_us() - since >= static_cast<uint64_t>(timeout_ms_) * 1000u) return 0;
    usleep(1000);
  }
  void* buffer = NULL;
  uint32_t bytes = 0;
  const int rc = reinterpret_cast<GetBufferFn>(fn_[F_GET_BUFFER])(handle_, &buffer, &bytes);
  if (rc == kA2iNoBuffer) return 0;
  if (rc != 0 || !buffer || bytes == 0) {
    if (++errors_ <= 5) log_info("a2i: capture get buffer failed: %d", rc);
    return errors_ > 50 ? -1 : 0;
  }
  errors_ = 0;
  *data = static_cast<const uint8_t*>(buffer);
  return bytes > 0x7fffffffu ? -1 : static_cast<int>(bytes);
}

void A2iInput::close() {
  if (handle_) {
    reinterpret_cast<HandleFn>(fn_[F_STOP])(handle_);
    reinterpret_cast<CloseFn>(fn_[F_CLOSE])(&handle_);
    handle_ = NULL;
    log_info("a2i: capture closed");
  }
  if (lib_) {
    dlclose(lib_);
    lib_ = NULL;
  }
}

}  // namespace app
}  // namespace nbt

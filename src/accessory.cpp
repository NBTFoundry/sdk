// SPDX-License-Identifier: MPL-2.0
// Capability `accessory`: Android phones on USB through NBT Manager (its
// docs/accessory-bridge.md). Requests; the thread that reads the answers is
// src/accessory_reader.cpp.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "accessory_internal.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/parse.hpp"

namespace nbt {
namespace app {

int accessory_errno(int reason) {
  switch (reason) {
    case NBT_ACCESSORY_UNAVAILABLE:
      return ENODEV;
    case NBT_ACCESSORY_NO_DEVICE:
      return ENOENT;
    case NBT_ACCESSORY_BUSY:
      return EBUSY;
    case NBT_ACCESSORY_IO:
      return EIO;
    case NBT_ACCESSORY_NOT_OPEN:
      return EBADF;
    case NBT_ACCESSORY_NO_HELLO:
      return ENOTCONN;
    default:
      return EINVAL;
  }
}

Accessory::Accessory()
    : fd_(-1),
      wake_(),
      thread_(),
      mutex_(),
      send_(),
      calls_(),
      answered_(),
      running_(false),
      started_(false),
      claimed_(false),
      session_(0),
      synced_(false),
      ready_(-1),
      switched_(-1),
      reset_(-1),
      switched_count_(0),
      devices_(NULL),
      device_count_(0),
      links_(NULL),
      in_(NULL),
      out_(NULL),
      in_start_(0),
      in_end_(0) {
  wake_[0] = wake_[1] = -1;
  pthread_mutex_init(&mutex_, NULL);
  pthread_mutex_init(&send_, NULL);
  pthread_mutex_init(&calls_, NULL);
  pthread_cond_init(&answered_, NULL);
}

Accessory::~Accessory() {
  stop();
  pthread_cond_destroy(&answered_);
  pthread_mutex_destroy(&calls_);
  pthread_mutex_destroy(&send_);
  pthread_mutex_destroy(&mutex_);
}

bool Accessory::init(int fd) {
  stop();
  int channel = fd;
  const char* text = getenv("NBT_ACCESSORY_FD");
  if (channel < 0 && !(text && parse_int_range(text, 3, 1023, &channel))) return false;
  if (fcntl(channel, F_GETFD) < 0) return false;
  devices_ = static_cast<Device*>(calloc(kAccessoryDevices, sizeof(Device)));
  links_ = static_cast<Link*>(calloc(NBT_ACCESSORY_LINKS, sizeof(Link)));
  in_ = static_cast<uint8_t*>(malloc(kAccessoryInput));
  out_ = static_cast<uint8_t*>(malloc(NBT_ACCESSORY_FRAME_MAX));
  if (!devices_ || !links_ || !in_ || !out_ || pipe(wake_)) {
    wake_[0] = wake_[1] = -1;
    stop();
    return false;
  }
  (void)fcntl(channel, F_SETFD, FD_CLOEXEC);
  for (int i = 0; i < 2; ++i) (void)fcntl(wake_[i], F_SETFD, FD_CLOEXEC);
  fd_ = channel;
  running_ = true;
  started_ = pthread_create(&thread_, NULL, &Accessory::main, this) == 0;
  if (!started_) {
    running_ = false;
    stop();
  }
  return started_;
}

void Accessory::stop() {
  if (started_) {
    pthread_mutex_lock(&mutex_);
    running_ = false;
    pthread_cond_broadcast(&answered_);
    pthread_mutex_unlock(&mutex_);
    const char byte = 0;
    (void)!::write(wake_[1], &byte, 1);
    pthread_join(thread_, NULL);
    started_ = false;
  }
  free(devices_);
  free(links_);
  free(in_);
  free(out_);
  devices_ = NULL;
  links_ = NULL;
  in_ = out_ = NULL;
  device_count_ = 0;
  in_start_ = in_end_ = 0;
  session_ = 0;
  synced_ = false;
  claimed_ = false;
  int* const fds[] = {&fd_, &wake_[0], &wake_[1]};
  for (unsigned i = 0; i < 3; ++i) {
    if (*fds[i] >= 0) ::close(*fds[i]);
    *fds[i] = -1;
  }
}

bool Accessory::put(uint8_t kind, int link, uint32_t value, const uint8_t* body, size_t size) {
  if (fd_ < 0 || !out_) {
    errno = ENOTCONN;
    return false;
  }
  pthread_mutex_lock(&send_);
  const int n =
      nbt_accessory_wire_encode(kind, link < 0 ? NBT_ACCESSORY_NO_LINK : static_cast<uint8_t>(link),
                                0, value, body, size, out_, NBT_ACCESSORY_FRAME_MAX);
  bool ok = n > 0;
  if (!ok) errno = EINVAL;
  for (int at = 0; ok && at < n;) {
    const ssize_t sent = send(fd_, out_ + at, static_cast<size_t>(n - at), MSG_NOSIGNAL);
    if (sent > 0) {
      at += static_cast<int>(sent);
    } else if (!(sent < 0 && errno == EINTR)) {
      ok = false;
      if (sent == 0) errno = ENOTCONN;
    }
  }
  pthread_mutex_unlock(&send_);
  return ok;
}

/* Waits under mutex_ for `answer` (>= 0); false (errno set) when the time
 * ran out, the session changed, the manager went away or the link was
 * aborted. */
bool Accessory::wait(const int* answer, int timeout_ms, uint32_t session, const Link* l) {
  struct timeval now;
  gettimeofday(&now, NULL);
  const long wait = timeout_ms > 0 ? timeout_ms : 0;
  struct timespec until;
  until.tv_sec = now.tv_sec + wait / 1000;
  until.tv_nsec = now.tv_usec * 1000L + (wait % 1000) * 1000000L;
  if (until.tv_nsec >= 1000000000L) {
    until.tv_sec += 1;
    until.tv_nsec -= 1000000000L;
  }
  for (;;) {
    if (*answer >= 0) return true;
    if (!running_ || session_ != session) {
      errno = ENOTCONN;
      return false;
    }
    if (l && l->aborted) {
      errno = ECANCELED;
      return false;
    }
    if (timeout_ms < 0) {
      pthread_cond_wait(&answered_, &mutex_);
    } else if (pthread_cond_timedwait(&answered_, &mutex_, &until) == ETIMEDOUT) {
      errno = ETIMEDOUT;
      return *answer >= 0;
    }
  }
}

Accessory::Link* Accessory::link(int link) const {
  return links_ && link >= 0 && link < static_cast<int>(NBT_ACCESSORY_LINKS) && links_[link].used &&
                 !links_[link].zombie
             ? &links_[link]
             : NULL;
}

/* A new session: what the earlier one knew goes (mutex_ held). */
void Accessory::forget() {
  device_count_ = 0;
  if (links_) memset(links_, 0, sizeof(Link) * NBT_ACCESSORY_LINKS);
  ready_ = switched_ = reset_ = -1;
  synced_ = false;
  pthread_cond_broadcast(&answered_);
}

bool Accessory::hello(const Identity& identity, int timeout_ms) {
  const char* fields[NBT_ACCESSORY_FIELDS] = {identity.manufacturer, identity.model,
                                              identity.description,  identity.version,
                                              identity.uri,          identity.serial};
  uint8_t body[NBT_ACCESSORY_FIELDS * (NBT_ACCESSORY_FIELD_MAX + 1)];
  size_t size = 0;
  for (unsigned i = 0; i < NBT_ACCESSORY_FIELDS; ++i) {
    const size_t n = fields[i] ? strlen(fields[i]) + 1 : 1;
    if (n > NBT_ACCESSORY_FIELD_MAX + 1) {
      errno = EINVAL;
      return false;
    }
    memcpy(body + size, fields[i] ? fields[i] : "", n);
    size += n;
  }
  const char* check[NBT_ACCESSORY_FIELDS];
  if (nbt_accessory_identity_parse(body, size, check)) {
    errno = EINVAL;
    return false;
  }
  pthread_mutex_lock(&calls_);
  pthread_mutex_lock(&mutex_);
  // A number no earlier process on this channel is likely to have used.
  static uint32_t last = 0;
  uint32_t session = static_cast<uint32_t>(getpid()) << 16 ^ static_cast<uint32_t>(monotonic_ms());
  if (session == 0 || session == last) session = last + 1;
  last = session;
  session_ = session;
  forget();
  pthread_mutex_unlock(&mutex_);
  bool ok = put(NBT_ACCESSORY_HELLO, -1, session, body, size);
  pthread_mutex_lock(&mutex_);
  ok = ok && wait(&ready_, timeout_ms, session);
  if (ok && ready_ != NBT_ACCESSORY_OK) {
    errno = accessory_errno(ready_);
    ok = false;
  }
  pthread_mutex_unlock(&mutex_);
  pthread_mutex_unlock(&calls_);
  return ok;
}

size_t Accessory::devices(Device* out, size_t max) {
  pthread_mutex_lock(&mutex_);
  size_t count = 0;
  for (; count < device_count_ && count < max; ++count) out[count] = devices_[count];
  pthread_mutex_unlock(&mutex_);
  return count;
}

bool Accessory::take_present_at_start(const char* key) {
  bool present = false;
  pthread_mutex_lock(&mutex_);
  for (size_t i = 0; key && i < device_count_; ++i) {
    if (!strcmp(devices_[i].key, key)) {
      present = devices_[i].present_at_start;
      devices_[i].present_at_start = false;
    }
  }
  pthread_mutex_unlock(&mutex_);
  return present;
}

int Accessory::switch_phones(uint32_t min_age_ms, int timeout_ms) {
  pthread_mutex_lock(&calls_);
  pthread_mutex_lock(&mutex_);
  const uint32_t session = session_;
  switched_ = -1;
  pthread_mutex_unlock(&mutex_);
  bool ok = session && put(NBT_ACCESSORY_SWITCH, -1, min_age_ms, NULL, 0);
  if (!session) errno = ENOTCONN;
  pthread_mutex_lock(&mutex_);
  ok = ok && wait(&switched_, timeout_ms, session);
  if (ok && switched_ != NBT_ACCESSORY_OK) {
    errno = accessory_errno(switched_);
    ok = false;
  }
  const int count = ok ? static_cast<int>(switched_count_) : -1;
  pthread_mutex_unlock(&mutex_);
  pthread_mutex_unlock(&calls_);
  return count;
}

bool Accessory::reset(const char* key, int timeout_ms) {
  const size_t n = key ? strlen(key) : 0;
  if (nbt_accessory_key_check(reinterpret_cast<const uint8_t*>(key), n)) {
    errno = EINVAL;
    return false;
  }
  pthread_mutex_lock(&calls_);
  pthread_mutex_lock(&mutex_);
  const uint32_t session = session_;
  reset_ = -1;
  pthread_mutex_unlock(&mutex_);
  bool ok = session && put(NBT_ACCESSORY_RESET, -1, 0, reinterpret_cast<const uint8_t*>(key), n);
  if (!session) errno = ENOTCONN;
  pthread_mutex_lock(&mutex_);
  ok = ok && wait(&reset_, timeout_ms, session);
  if (ok && reset_ != NBT_ACCESSORY_OK) {
    errno = accessory_errno(reset_);
    ok = false;
  }
  pthread_mutex_unlock(&mutex_);
  pthread_mutex_unlock(&calls_);
  return ok;
}

}  // namespace app
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
// Capability `dsi`: clients of iDrive's services carried over NBT_DSI_FD by
// one thread (NBT Manager's docs/dsi-bridge.md).
#include "nbt/app/dsi.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "nbt/dsi_wire.h"

namespace nbt {
namespace app {

namespace {

enum State { kFree = 0, kOpening, kOpen };

int parse_fd(const char* text) {
  if (!text || !*text) return -1;
  char* end = NULL;
  const long value = strtol(text, &end, 10);
  if (!end || *end || value < 3 || value > 1023) return -1;
  return fcntl(static_cast<int>(value), F_GETFD) < 0 ? -1 : static_cast<int>(value);
}

int errno_of(int answer) {
  switch (answer) {
    case NBT_DSI_UNDECLARED:
      return EACCES;
    case NBT_DSI_UNAVAILABLE:
      return ENODEV;
    case NBT_DSI_BUSY:
      return EBUSY;
    default:
      return EINVAL;
  }
}

}  // namespace

struct Dsi::Client {
  int state;
  int answer;  // OPENED's argument, -1 until it came
  Handlers handlers;
};

Dsi::Dsi()
    : fd_(-1),
      wake_(),
      thread_(),
      mutex_(),
      answered_(),
      running_(false),
      started_(false),
      clients_(NULL) {
  wake_[0] = wake_[1] = -1;
  pthread_mutex_init(&mutex_, NULL);
  pthread_cond_init(&answered_, NULL);
}

Dsi::~Dsi() {
  stop();
  pthread_cond_destroy(&answered_);
  pthread_mutex_destroy(&mutex_);
}

bool Dsi::init(int fd) {
  stop();
  const int channel = fd >= 0 ? fd : parse_fd(getenv("NBT_DSI_FD"));
  if (channel < 0) return false;
  clients_ = static_cast<Client*>(calloc(NBT_DSI_CLIENTS, sizeof(Client)));
  if (!clients_ || pipe(wake_)) {
    free(clients_);
    clients_ = NULL;
    wake_[0] = wake_[1] = -1;
    return false;
  }
  for (unsigned i = 0; i < NBT_DSI_CLIENTS; ++i) clients_[i].answer = -1;
  (void)fcntl(channel, F_SETFD, FD_CLOEXEC);
  for (int i = 0; i < 2; ++i) (void)fcntl(wake_[i], F_SETFD, FD_CLOEXEC);
  fd_ = channel;
  running_ = true;
  started_ = pthread_create(&thread_, NULL, &Dsi::main, this) == 0;
  if (!started_) {
    running_ = false;
    stop();
  }
  return started_;
}

void Dsi::stop() {
  if (started_) {
    pthread_mutex_lock(&mutex_);
    running_ = false;
    pthread_cond_broadcast(&answered_);
    pthread_mutex_unlock(&mutex_);
    const char byte = 0;
    (void)!write(wake_[1], &byte, 1);
    pthread_join(thread_, NULL);
    started_ = false;
  }
  for (unsigned i = 0; clients_ && i < NBT_DSI_CLIENTS; ++i) {
    if (clients_[i].state == kOpen) (void)put(NBT_DSI_CLOSE, static_cast<int>(i), 0, NULL, 0);
  }
  free(clients_);
  clients_ = NULL;
  int* const fds[] = {&fd_, &wake_[0], &wake_[1]};
  for (unsigned i = 0; i < 3; ++i) {
    if (*fds[i] >= 0) ::close(*fds[i]);
    *fds[i] = -1;
  }
}

bool Dsi::put(uint8_t kind, int client, uint32_t id, const uint8_t* body, size_t size) const {
  uint8_t datagram[NBT_DSI_WIRE_MAX];
  if (client < 0 || client >= static_cast<int>(NBT_DSI_CLIENTS)) return false;
  const int n = nbt_dsi_wire_encode(kind, static_cast<uint8_t>(client), 0, id, 0, 0, body, size,
                                    datagram, sizeof(datagram));
  if (n < 0 || fd_ < 0) {
    errno = n < 0 ? EINVAL : ENOTCONN;
    return false;
  }
  for (;;) {
    if (send(fd_, datagram, static_cast<size_t>(n), 0) == n) return true;
    if (errno != EINTR) return false;
  }
}

int Dsi::open(const char* name, const Handlers& handlers, int timeout_ms) {
  const size_t length = name ? strlen(name) : 0;
  if (fd_ < 0 || !clients_) {
    errno = ENOTCONN;
    return -1;
  }
  if (!length || length > NBT_DSI_WIRE_NAME_MAX) {
    errno = EINVAL;
    return -1;
  }
  pthread_mutex_lock(&mutex_);
  int client = -1;
  for (unsigned i = 0; i < NBT_DSI_CLIENTS && client < 0; ++i) {
    if (clients_[i].state == kFree) client = static_cast<int>(i);
  }
  if (client < 0 || !running_) {
    pthread_mutex_unlock(&mutex_);
    errno = client < 0 ? EMFILE : ENOTCONN;
    return -1;
  }
  Client& c = clients_[client];
  c.state = kOpening;
  c.answer = -1;
  c.handlers = handlers;
  pthread_mutex_unlock(&mutex_);
  const bool sent = put(NBT_DSI_OPEN, client, 0, reinterpret_cast<const uint8_t*>(name), length);
  const int send_error = errno;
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
  pthread_mutex_lock(&mutex_);
  while (sent && c.answer < 0 && running_) {
    if (pthread_cond_timedwait(&answered_, &mutex_, &until) == ETIMEDOUT) break;
  }
  const int answer = c.answer;
  const bool running = running_;
  if (sent && answer == static_cast<int>(NBT_DSI_OK)) {
    pthread_mutex_unlock(&mutex_);  // the thread made it open
    return client;
  }
  c.state = kFree;
  pthread_mutex_unlock(&mutex_);
  if (sent && answer < 0) (void)put(NBT_DSI_CLOSE, client, 0, NULL, 0);  // too late: let it go
  if (!sent) {
    errno = send_error ? send_error : ENOTCONN;
  } else if (answer < 0) {
    errno = running ? ETIMEDOUT : ENOTCONN;
  } else {
    errno = errno_of(answer);
  }
  return -1;
}

bool Dsi::request(int client, uint32_t id, const uint8_t* body, size_t size) const {
  return put(NBT_DSI_REQUEST, client, id, body, size);
}

bool Dsi::notify(int client, uint32_t id) const {
  return put(NBT_DSI_NOTIFY, client, id, NULL, 0);
}

void Dsi::close(int client) {
  if (!clients_ || client < 0 || client >= static_cast<int>(NBT_DSI_CLIENTS)) return;
  pthread_mutex_lock(&mutex_);
  const bool open = clients_[client].state == kOpen;
  if (open) clients_[client].state = kFree;
  pthread_mutex_unlock(&mutex_);
  if (open) (void)put(NBT_DSI_CLOSE, client, 0, NULL, 0);
}

void* Dsi::main(void* self) {
  static_cast<Dsi*>(self)->loop();
  return NULL;
}

void Dsi::loop() {
  uint8_t* data = static_cast<uint8_t*>(malloc(NBT_DSI_WIRE_MAX + 1));
  while (data) {
    struct pollfd ready[2] = {{wake_[0], POLLIN, 0}, {fd_, POLLIN, 0}};
    if (poll(ready, 2, -1) < 0 && errno != EINTR) break;
    if (ready[0].revents & POLLIN) break;
    if (ready[1].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
    if (!(ready[1].revents & POLLIN)) continue;
    const ssize_t n = recv(fd_, data, NBT_DSI_WIRE_MAX + 1, 0);
    if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) break;
    if (n > 0) datagram(data, static_cast<size_t>(n));
  }
  free(data);
  pthread_mutex_lock(&mutex_);
  running_ = false;  // the manager went away: open() stops waiting
  pthread_cond_broadcast(&answered_);
  pthread_mutex_unlock(&mutex_);
}

void Dsi::datagram(const uint8_t* data, size_t size) {
  nbt_dsi_datagram d;
  if (nbt_dsi_wire_decode(data, size, &d)) return;
  const int client = d.client;
  pthread_mutex_lock(&mutex_);
  Client& c = clients_[client];
  if (d.kind == NBT_DSI_OPENED) {
    if (c.state == kOpening) {
      c.answer = d.argument;
      if (d.argument == NBT_DSI_OK) c.state = kOpen;
      pthread_cond_broadcast(&answered_);
    }
    pthread_mutex_unlock(&mutex_);
    return;
  }
  // Events for an open client; the handlers stay until close() frees it.
  const bool open = c.state == kOpen;
  const Handlers h = c.handlers;
  pthread_mutex_unlock(&mutex_);
  if (!open) return;
  switch (d.kind) {
    case NBT_DSI_ATTACHED:
      if (h.attached) h.attached(client, h.user);
      break;
    case NBT_DSI_DETACHED:
      if (h.detached) h.detached(client, h.user);
      break;
    case NBT_DSI_DATA:
      if (h.message) h.message(client, d.type, d.id, d.sequence, d.body, d.size, h.user);
      break;
    case NBT_DSI_REFUSED:
      if (h.refused) h.refused(client, d.argument, d.id, h.user);
      break;
    default:
      break;
  }
}

}  // namespace app
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
// Capability `tap`: copies on NBT_TAP_FD, read by one thread (NBT Manager's
// docs/tap-bridge.md).
#include "nbt/app/tap.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "car_link_internal.hpp"
#include "nbt/tap_wire.h"

namespace nbt {
namespace app {

Tap::Tap() : fd_(-1), wake_(), thread_(), started_(false), handlers_() {
  wake_[0] = wake_[1] = -1;
}

Tap::~Tap() {
  stop();
}

bool Tap::init(const Handlers& handlers, int fd) {
  stop();
  if (!handlers.datagram && !handlers.frame) return false;
  const int channel = car_link::channel("NBT_TAP_FD", fd);
  if (channel < 0 || pipe(wake_)) {
    wake_[0] = wake_[1] = -1;
    return false;
  }
  for (int i = 0; i < 2; ++i) (void)fcntl(wake_[i], F_SETFD, FD_CLOEXEC);
  handlers_ = handlers;
  fd_ = channel;
  started_ = pthread_create(&thread_, NULL, &Tap::main, this) == 0;
  if (!started_) stop();
  return started_;
}

void Tap::stop() {
  if (started_) {
    const char byte = 0;
    (void)!write(wake_[1], &byte, 1);
    pthread_join(thread_, NULL);
    started_ = false;
  }
  int* const fds[] = {&fd_, &wake_[0], &wake_[1]};
  for (unsigned i = 0; i < 3; ++i) {
    if (*fds[i] >= 0) ::close(*fds[i]);
    *fds[i] = -1;
  }
}

void* Tap::main(void* self) {
  static_cast<Tap*>(self)->loop();
  return NULL;
}

void Tap::loop() {
  uint8_t data[NBT_TAP_WIRE_MAX + 1];
  for (;;) {
    struct pollfd p[2];
    p[0].fd = wake_[0];
    p[0].events = POLLIN;
    p[1].fd = fd_;
    p[1].events = POLLIN;
    p[0].revents = p[1].revents = 0;
    const int n = poll(p, 2, -1);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 || p[0].revents) return;
    if (!(p[1].revents & POLLIN)) {
      if (p[1].revents) return;  // the manager's end closed
      continue;
    }
    const ssize_t got = recv(fd_, data, sizeof(data), MSG_DONTWAIT);
    if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR)) return;
    nbt_tap_datagram d;
    if (got < 0 || nbt_tap_wire_decode(data, static_cast<size_t>(got), &d)) continue;
    if (d.kind == NBT_TAP_STATE) {
      if (handlers_.state) handlers_.state(d.rule, d.argument == NBT_TAP_ON, handlers_.user);
    } else if (d.kind == NBT_TAP_DATAGRAM) {
      if (handlers_.datagram)
        handlers_.datagram(d.rule, d.source, d.port, d.body, d.size, handlers_.user);
    } else if (d.kind == NBT_TAP_FRAME && handlers_.frame) {
      handlers_.frame(d.rule, d.body, d.size, handlers_.user);
    }
  }
}

}  // namespace app
}  // namespace nbt

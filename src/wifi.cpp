// SPDX-License-Identifier: MPL-2.0
// Capability `wifi`: questions on NBT_WIFI_FD (NBT Manager's
// docs/wifi-bridge.md).
#include "nbt/app/wifi.hpp"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "car_link_internal.hpp"

namespace nbt {
namespace app {

namespace {

void clear(void* data, size_t size) {
  volatile uint8_t* p = static_cast<volatile uint8_t*>(data);
  while (size--) *p++ = 0;
}

}  // namespace

Wifi::Wifi() : fd_(-1), mutex_() {
  pthread_mutex_init(&mutex_, NULL);
}

Wifi::~Wifi() {
  stop();
  pthread_mutex_destroy(&mutex_);
}

bool Wifi::init(int fd) {
  stop();
  fd_ = car_link::channel("NBT_WIFI_FD", fd);
  return fd_ >= 0;
}

void Wifi::stop() {
  pthread_mutex_lock(&mutex_);
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  pthread_mutex_unlock(&mutex_);
}

bool Wifi::ask(uint8_t network, nbt_wifi_ap* out, int timeout_ms) {
  uint8_t question[NBT_WIFI_WIRE_HEADER];
  if (!out || nbt_wifi_wire_ask(network, question, sizeof(question)) < 0) {
    errno = EINVAL;
    return false;
  }
  pthread_mutex_lock(&mutex_);
  bool ok = false;
  int error = ENOTCONN;
  if (fd_ >= 0) {
    uint8_t data[NBT_WIFI_WIRE_MAX + 1];
    // An answer a question before this one gave up on.
    while (recv(fd_, data, sizeof(data), MSG_DONTWAIT) > 0) {
    }
    const uint64_t until = car_link::deadline(timeout_ms);
    if (car_link::send_datagram(fd_, question, sizeof(question))) {
      while (!ok) {
        if (car_link::wait_readable(fd_, until) <= 0) {
          error = errno;
          break;
        }
        const ssize_t got = recv(fd_, data, sizeof(data), MSG_DONTWAIT);
        if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR)) break;
        uint8_t kind = 0, which = 0;
        ok = got > 0 && !nbt_wifi_wire_decode(data, static_cast<size_t>(got), &kind, &which, out) &&
             kind == NBT_WIFI_AP && which == network;
      }
    }
    clear(data, sizeof(data));
  }
  pthread_mutex_unlock(&mutex_);
  if (!ok) errno = error;
  return ok;
}

}  // namespace app
}  // namespace nbt

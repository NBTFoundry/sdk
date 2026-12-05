// SPDX-License-Identifier: MPL-2.0
// Capability `spp`: questions on NBT_SPP_FD, the open link passed with its
// answer (NBT Manager's docs/spp-bridge.md).
#include "nbt/app/spp.hpp"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "car_link_internal.hpp"
#include "nbt/spp_wire.h"

namespace nbt {
namespace app {

using car_link::close_all;
using car_link::kPassedMax;
using car_link::receive;

Spp::Spp() : fd_(-1), mutex_() {
  pthread_mutex_init(&mutex_, NULL);
}

Spp::~Spp() {
  stop();
  pthread_mutex_destroy(&mutex_);
}

bool Spp::init(int fd) {
  stop();
  fd_ = car_link::channel("NBT_SPP_FD", fd);
  return fd_ >= 0;
}

void Spp::stop() {
  pthread_mutex_lock(&mutex_);
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  pthread_mutex_unlock(&mutex_);
}

bool Spp::ask(unsigned kind, unsigned node, int timeout_ms, unsigned* argument, int* link) {
  uint8_t question[NBT_SPP_WIRE_SIZE], data[NBT_SPP_WIRE_SIZE + 1];
  int passed[kPassedMax];
  unsigned count = 0;
  *link = -1;
  if (nbt_spp_wire_encode(static_cast<uint8_t>(kind), static_cast<uint8_t>(node), 0, question,
                          sizeof(question)) < 0) {
    errno = EINVAL;
    return false;
  }
  const unsigned answer = kind == NBT_SPP_LIST ? NBT_SPP_NODES_KIND : NBT_SPP_OPENED;
  pthread_mutex_lock(&mutex_);
  bool ok = false;
  int error = ENOTCONN;
  if (fd_ >= 0) {
    // Answers a question before this one gave up on, with their links.
    for (;;) {
      const ssize_t got = receive(fd_, data, sizeof(data), passed, &count);
      close_all(passed, count);
      if (got <= 0) break;
    }
    const uint64_t until = car_link::deadline(timeout_ms);
    if (car_link::send_datagram(fd_, question, sizeof(question))) {
      while (!ok) {
        if (car_link::wait_readable(fd_, until) <= 0) {
          error = errno;
          break;
        }
        const ssize_t got = receive(fd_, data, sizeof(data), passed, &count);
        if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR)) break;
        nbt_spp_datagram d;
        ok = got > 0 && !nbt_spp_wire_decode(data, static_cast<size_t>(got), &d) &&
             d.kind == answer && (kind == NBT_SPP_LIST || d.node == node);
        if (ok) {
          *argument = d.argument;
          if (count && d.kind == NBT_SPP_OPENED && d.argument == NBT_SPP_OK) {
            *link = passed[0];
            close_all(passed + 1, count - 1);
            count = 0;
          }
        }
        close_all(passed, count);
      }
    }
  }
  pthread_mutex_unlock(&mutex_);
  if (!ok) errno = error;
  return ok;
}

int Spp::list(int timeout_ms) {
  unsigned present = 0;
  int link;
  return ask(NBT_SPP_LIST, 0, timeout_ms, &present, &link) ? static_cast<int>(present) : -1;
}

int Spp::open(unsigned node, int timeout_ms) {
  unsigned why = 0;
  int link = -1;
  if (node >= NBT_SPP_NODES) {
    errno = EINVAL;
    return -1;
  }
  if (!ask(NBT_SPP_OPEN, node, timeout_ms, &why, &link)) return -1;
  if (link >= 0) return link;
  errno = why == NBT_SPP_ABSENT ? ENOENT : why == NBT_SPP_MALFORMED ? EINVAL : EIO;
  return -1;
}

}  // namespace app
}  // namespace nbt

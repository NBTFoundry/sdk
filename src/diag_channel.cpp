// SPDX-License-Identifier: MPL-2.0
// nbt/app/diag.hpp's channel: datagrams on NBT_DIAG_FD (bridge 1.8 `diag`).
// A module's or guest's goes through the runner (bridge_fd.hpp).
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bridge_fd.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/diag.hpp"
#include "nbt/diag_wire.h"

namespace nbt {
namespace app {

Diag::Diag() : fd_(-1), next_id_(1), via_(kViaNone), cancelled_(false) {
  wake_fd_[0] = wake_fd_[1] = -1;
  pthread_mutex_init(&mu_, NULL);
}

Diag::~Diag() {
  if (wake_fd_[0] >= 0) close(wake_fd_[0]);
  if (wake_fd_[1] >= 0) close(wake_fd_[1]);
  pthread_mutex_destroy(&mu_);
}

bool Diag::init() {
  fd_ = bridge_fd("NBT_DIAG_FD", 10);
  if (fd_ < 0) return false;
  pthread_mutex_lock(&mu_);
  if (wake_fd_[0] < 0 && pipe(wake_fd_) == 0) {
    for (int i = 0; i < 2; ++i) {
      const int flags = fcntl(wake_fd_[i], F_GETFL, 0);
      if (flags >= 0) (void)fcntl(wake_fd_[i], F_SETFL, flags | O_NONBLOCK);
      const int fd_flags = fcntl(wake_fd_[i], F_GETFD, 0);
      if (fd_flags >= 0) (void)fcntl(wake_fd_[i], F_SETFD, fd_flags | FD_CLOEXEC);
    }
    if (cancelled_) {
      const uint8_t b = 1;
      const ssize_t ignored = write(wake_fd_[1], &b, 1);
      (void)ignored;
    }
  }
  pthread_mutex_unlock(&mu_);
  return true;
}

void Diag::cancel() {
  pthread_mutex_lock(&mu_);
  cancelled_ = true;
  if (wake_fd_[1] >= 0) {
    const uint8_t b = 1;
    const ssize_t ignored = write(wake_fd_[1], &b, 1);
    (void)ignored;
  }
  pthread_mutex_unlock(&mu_);
}

Diag::Status Diag::request(uint8_t ecu, const uint8_t* uds, size_t uds_size, uint8_t* answer,
                           size_t capacity, size_t* size, unsigned timeout_ms) {
  uint8_t wire[NBT_DIAG_WIRE_MAX];
  if (size) *size = 0;
  via_ = kViaNone;
  pthread_mutex_lock(&mu_);
  const bool aborted = cancelled_;
  const int wake = wake_fd_[0];
  pthread_mutex_unlock(&mu_);
  if (aborted) return kCancelled;
  if (fd_ < 0) return kNoChannel;
  const uint16_t id = next_id_++;
  const int n = nbt_diag_request_encode(ecu, id, static_cast<uint16_t>(timeout_ms), uds, uds_size,
                                        wire, sizeof(wire));
  if (n < 0) return kMalformed;
  if (send(fd_, wire, static_cast<size_t>(n), 0) != n) return kNoChannel;
  // The manager waits for the control unit, and for "response pending" up to
  // five times as long: a reply always comes, unless the manager is gone.
  const uint64_t deadline =
      monotonic_ms() + 6u * (timeout_ms ? timeout_ms : NBT_DIAG_WIRE_TIMEOUT_DEFAULT) + 5000u;
  for (;;) {
    pthread_mutex_lock(&mu_);
    const bool stopped = cancelled_;
    pthread_mutex_unlock(&mu_);
    if (stopped) return kCancelled;
    const uint64_t now = monotonic_ms();
    if (now >= deadline) return kNoChannel;
    uint64_t wait_ms = deadline - now;
    if (wake < 0 && wait_ms > 100u) wait_ms = 100u;
    struct pollfd p[2] = {{fd_, POLLIN, 0}, {wake, POLLIN, 0}};
    const nfds_t nfds = wake >= 0 ? 2 : 1;
    const int ready = poll(p, nfds, static_cast<int>(wait_ms));
    if (ready < 0 && errno == EINTR) continue;
    if (ready < 0) return kNoChannel;
    if (nfds == 2 && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) return kCancelled;
    // Read whatever poll said: a module's tells no readiness.
    const ssize_t got = recv(fd_, wire, sizeof(wire), MSG_DONTWAIT);
    if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
    if (got <= 0) return kNoChannel;
    nbt_diag_reply reply;
    if (nbt_diag_reply_decode(wire, static_cast<size_t>(got), &reply) || reply.id != id) {
      continue;  // an answer to a request given up on
    }
    via_ = reply.transport == NBT_DIAG_VIA_MOST   ? kViaMost
           : reply.transport == NBT_DIAG_VIA_HSFZ ? kViaGateway
                                                  : kViaNone;
    if (reply.status == NBT_DIAG_OK) {
      const size_t copy = reply.size < capacity ? reply.size : capacity;
      if (answer && copy) memcpy(answer, reply.uds, copy);
      if (size) *size = copy;
    }
    return static_cast<Status>(reply.status);
  }
}

}  // namespace app
}  // namespace nbt

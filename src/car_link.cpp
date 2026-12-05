// SPDX-License-Identifier: MPL-2.0
#include "car_link_internal.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>

#include "nbt/app/clock.hpp"
#include "nbt/app/parse.hpp"

namespace nbt {
namespace app {
namespace car_link {

int channel(const char* variable, int fd) {
  int value = fd;
  if (value < 0 && !parse_int_range(getenv(variable), 3, 1023, &value)) return -1;
  if (fcntl(value, F_GETFD) < 0) return -1;
  (void)fcntl(value, F_SETFD, FD_CLOEXEC);
  return value;
}

uint64_t deadline(int timeout_ms) {
  return monotonic_ms() + static_cast<uint64_t>(timeout_ms > 0 ? timeout_ms : 0);
}

int wait_readable(int fd, uint64_t deadline_ms) {
  for (;;) {
    const uint64_t now = monotonic_ms();
    const int left = now >= deadline_ms ? 0 : static_cast<int>(deadline_ms - now);
    struct pollfd p;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    const int n = poll(&p, 1, left);
    if (n < 0 && errno == EINTR) continue;
    if (n == 0) {
      errno = ETIMEDOUT;
      return 0;
    }
    if (n < 0 || !(p.revents & POLLIN)) {
      errno = ENOTCONN;
      return -1;
    }
    return 1;
  }
}

bool send_datagram(int fd, const uint8_t* data, size_t size) {
  for (;;) {
    if (send(fd, data, size, 0) == static_cast<ssize_t>(size)) return true;
    if (errno != EINTR) {
      errno = ENOTCONN;
      return false;
    }
  }
}

}  // namespace car_link
}  // namespace app
}  // namespace nbt

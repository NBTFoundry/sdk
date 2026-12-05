// SPDX-License-Identifier: MPL-2.0
#include "car_link_internal.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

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

ssize_t receive(int fd, uint8_t* data, size_t size, int passed[kPassedMax], unsigned* count) {
  struct iovec part = {data, size};
  // QNX computes CMSG_SPACE at run time (__cmsg_alignbytes()): a fixed room, its use checked.
  union {
    struct cmsghdr header;
    char room[96];
  } control;
  memset(&control, 0, sizeof(control));
  *count = 0;
  const size_t space = CMSG_SPACE(sizeof(int) * kPassedMax);
  if (space > sizeof(control.room)) {
    errno = EMSGSIZE;
    return -1;
  }
  struct msghdr message;
  memset(&message, 0, sizeof(message));
  message.msg_iov = &part;
  message.msg_iovlen = 1;
  message.msg_control = control.room;
  message.msg_controllen = space;
  const ssize_t got = recvmsg(fd, &message, MSG_DONTWAIT);
  if (got < 0) return got;
  for (struct cmsghdr* c = CMSG_FIRSTHDR(&message); c; c = CMSG_NXTHDR(&message, c)) {
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
    const size_t n = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
    for (size_t i = 0; i < n && *count < kPassedMax; ++i) {
      int link;
      memcpy(&link, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
      (void)fcntl(link, F_SETFD, FD_CLOEXEC);
      passed[(*count)++] = link;
    }
  }
  return got;
}

void close_all(const int* fds, unsigned count) {
  for (unsigned i = 0; i < count; ++i) ::close(fds[i]);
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

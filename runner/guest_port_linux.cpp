// SPDX-License-Identifier: MPL-2.0
// The guest's connection on Linux (guest_port.h): one packet per request and
// per answer on a socket pair, which ends with either process.
#include "guest_port.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include "nbt/app/child.hpp"

namespace {

enum { kGuestFd = 3 };
int g_runner = -1, g_guest = -1;  // the pair's two ends

void close_end(int* fd) {
  if (*fd >= 0) close(*fd);
  *fd = -1;
}

}  // namespace

int guest_port_open(char* spec, size_t size) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0) {
    printf("runner: socketpair failed: %s\n", strerror(errno));
    return -1;
  }
  // Room for the largest packet each way, whatever the system's default is.
  const int room = 4 * static_cast<int>(GUEST_MSG_MAX);
  for (int i = 0; i < 2; ++i) (void)setsockopt(pair[i], SOL_SOCKET, SO_SNDBUFFORCE, &room, sizeof(room));
  g_runner = pair[0];
  g_guest = pair[1];
  snprintf(spec, size, "NBT_GUEST_SOCKET=%d", static_cast<int>(kGuestFd));
  return 0;
}

pid_t guest_port_spawn(const char* path, char* const argv[], char* const envp[], int arena) {
  const int fds[GUEST_ARENA_FD + 1] = {0, 1, 2, g_guest, arena};
  pid_t pid = -1;
  const int rc = nbt::app::spawn_child(path, argv, envp, fds, GUEST_ARENA_FD + 1, false, &pid);
  close_end(&g_guest);  // the guest's end closes with the guest
  if (rc == 0) return pid;
  errno = rc;
  return -1;
}

int guest_port_receive(void* buf, size_t size, pid_t guest) {
  (void)guest;  // nobody else has the other end
  struct pollfd p = {g_runner, POLLIN, 0};
  if (g_runner < 0) {  // the guest is going: wait for its status
    usleep(10000);
    return 0;
  }
  const int ready = poll(&p, 1, 200);
  if (ready < 0 && errno != EINTR) {
    printf("runner: poll failed: %s\n", strerror(errno));
    return -1;
  }
  if (ready <= 0) return 0;
  ssize_t n;
  do {
    n = recv(g_runner, buf, size, 0);
  } while (n < 0 && errno == EINTR);
  if (n > 0) return static_cast<int>(n);
  close_end(&g_runner);
  return 0;
}

void guest_port_reply(const nbt_guest_rep* rep, const void* out, size_t len) {
  struct iovec iov[2] = {{const_cast<nbt_guest_rep*>(rep), sizeof(*rep)}, {const_cast<void*>(out), len}};
  struct msghdr msg;
  memset(&msg, 0, sizeof(msg));
  msg.msg_iov = iov;
  msg.msg_iovlen = len ? 2 : 1;
  while (g_runner >= 0 && sendmsg(g_runner, &msg, MSG_NOSIGNAL) < 0 && errno == EINTR) {
  }
}

void guest_port_refuse() {
  if (g_runner >= 0) (void)send(g_runner, "", 1, MSG_NOSIGNAL);  // too short to be an answer
}

void guest_port_close() {
  close_end(&g_runner);
  close_end(&g_guest);
}

// SPDX-License-Identifier: MPL-2.0
// A loopback port a test's mixer has to itself.
#ifndef NBT_TESTS_TEST_PORT_HPP
#define NBT_TESTS_TEST_PORT_HPP

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* A free loopback port in `*port`, and the socket that keeps it until the
 * test closes it (-1: none). The socket is bound with SO_REUSEADDR and never
 * listens: a server that binds the port with SO_REUSEADDR too (the mixer)
 * still binds and listens on it, again after an earlier one ended, while no
 * other socket can bind it nor take it as a connection's own port. Fixed
 * ports did collide: in the range connections take their own ports from
 * (Linux: 32768-60999), and between test programs run at once. */
inline int reserve_port(int* port) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  const int on = 1;
  struct sockaddr_in where;
  memset(&where, 0, sizeof(where));
  where.sin_family = AF_INET;
  where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof(where);
  if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) ||
      setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) ||
      bind(fd, reinterpret_cast<struct sockaddr*>(&where), sizeof(where)) ||
      getsockname(fd, reinterpret_cast<struct sockaddr*>(&where), &size)) {
    if (fd >= 0) close(fd);
    *port = 0;
    return -1;
  }
  *port = ntohs(where.sin_port);
  return fd;
}

#endif

// SPDX-License-Identifier: MPL-2.0
// The page of a native program, and of nbt-runner for its module or guest:
// descriptor 11 (NBT_COMPANION_FD) and the events file NBT_COMPANION_EVENTS
// (NBT Manager's docs/companion-bridge.md).
#include "companion_port.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace nbt {
namespace app {
namespace companion_port {

namespace {

char g_events[256];

}  // namespace

// Asked each time (a few system calls): the runner asks at each publish.
bool open() {
  const char* fd = getenv("NBT_COMPANION_FD");
  const char* events = getenv("NBT_COMPANION_EVENTS");
  // The page is a file this process inherited: one it can seek in.
  if (!fd || strcmp(fd, "11") || fcntl(11, F_GETFD) < 0 || lseek(11, 0, SEEK_CUR) < 0 || !events ||
      events[0] != '/' || strlen(events) >= sizeof(g_events)) {
    return false;
  }
  snprintf(g_events, sizeof(g_events), "%s", events);
  return true;
}

bool write(const char* page, size_t length) {
  if (!open()) return false;
  // Rewritten at offset 0, then cut to its length: the worker reads it until
  // two reads agree.
  ssize_t n = -1;
  if (lseek(11, 0, SEEK_SET) == 0) {
    do {
      n = ::write(11, page, length);
    } while (n < 0 && errno == EINTR);
  }
  return n == static_cast<ssize_t>(length) && !ftruncate(11, static_cast<off_t>(length));
}

long events(char* out, size_t size) {
  if (!open()) return -1;
  const int fd = ::open(g_events, O_RDONLY | O_NONBLOCK);
  if (fd < 0) return 0;
  ssize_t n;
  do {
    n = read(fd, out, size);
  } while (n < 0 && errno == EINTR);
  close(fd);
  return n > 0 ? static_cast<long>(n) : 0;
}

}  // namespace companion_port
}  // namespace app
}  // namespace nbt

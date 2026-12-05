// SPDX-License-Identifier: MPL-2.0
// Capability `capture`: questions on NBT_CAPTURE_FD, the copy passed with its
// answer (NBT Manager's docs/capture-bridge.md).
#include "nbt/app/capture.hpp"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "car_link_internal.hpp"
#include "nbt/capture_wire.h"

namespace nbt {
namespace app {

using car_link::close_all;
using car_link::kPassedMax;
using car_link::receive;

Capture::Capture() : fd_(-1), mutex_() {
  pthread_mutex_init(&mutex_, NULL);
}

Capture::~Capture() {
  stop();
  pthread_mutex_destroy(&mutex_);
}

bool Capture::init(int fd) {
  stop();
  fd_ = car_link::channel("NBT_CAPTURE_FD", fd);
  return fd_ >= 0;
}

void Capture::stop() {
  pthread_mutex_lock(&mutex_);
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  pthread_mutex_unlock(&mutex_);
}

bool Capture::ask(unsigned kind, unsigned argument, int timeout_ms, unsigned* answer,
                  int* passed_out) {
  uint8_t question[NBT_CAPTURE_WIRE_SIZE], data[NBT_CAPTURE_WIRE_SIZE + 1];
  int passed[kPassedMax];
  unsigned count = 0;
  *passed_out = -1;
  if (nbt_capture_wire_encode(static_cast<uint8_t>(kind), static_cast<uint8_t>(argument), question,
                              sizeof(question)) < 0) {
    errno = EINVAL;
    return false;
  }
  const unsigned reply = kind == NBT_CAPTURE_COPY ? NBT_CAPTURE_COPIED : NBT_CAPTURE_BAR_SET;
  pthread_mutex_lock(&mutex_);
  bool ok = false;
  int error = ENOTCONN;
  if (fd_ >= 0) {
    // Answers a question before this one gave up on, with their copies.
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
        nbt_capture_datagram d;
        ok = got > 0 && !nbt_capture_wire_decode(data, static_cast<size_t>(got), &d) &&
             d.kind == reply;
        if (ok) {
          *answer = d.argument;
          if (count && d.kind == NBT_CAPTURE_COPIED && d.argument == NBT_CAPTURE_OK) {
            *passed_out = passed[0];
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

int Capture::copy(int timeout_ms) {
  unsigned why = 0;
  int file = -1;
  if (!ask(NBT_CAPTURE_COPY, 0, timeout_ms, &why, &file)) return -1;
  if (file >= 0) return file;
  errno = why == NBT_CAPTURE_MALFORMED ? EINVAL : EAGAIN;
  return -1;
}

bool Capture::bar(bool visible, int timeout_ms) {
  unsigned why = 0;
  int unused = -1;
  if (!ask(NBT_CAPTURE_BAR, visible ? 1 : 0, timeout_ms, &why, &unused)) return false;
  if (why == NBT_CAPTURE_OK) return true;
  errno = why == NBT_CAPTURE_FAILED ? EIO : why == NBT_CAPTURE_MALFORMED ? EINVAL : EAGAIN;
  return false;
}

}  // namespace app
}  // namespace nbt

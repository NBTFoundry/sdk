// SPDX-License-Identifier: MPL-2.0
// nbt/app/someip.hpp for app modules and guests: the runner has no SOME/IP
// channel, so there is none. Same interface as src/someip.cpp.
#include "nbt/app/someip.hpp"

#include <errno.h>
#include <string.h>

namespace nbt {
namespace app {

Someip::Someip() : fd_(-1), running_(false), started_(false), links_(NULL) {
  wake_[0] = wake_[1] = -1;
  memset(&thread_, 0, sizeof(thread_));
  memset(&mutex_, 0, sizeof(mutex_));
  memset(&answered_, 0, sizeof(answered_));
}

Someip::~Someip() {}

bool Someip::init(int) {
  return false;
}

int Someip::connect(const char*, int) {
  errno = ENOTCONN;
  return -1;
}

bool Someip::send_now(const char*, const uint8_t* const*, const size_t*, size_t) const {
  return false;
}

void Someip::stop() {}

}  // namespace app
}  // namespace nbt

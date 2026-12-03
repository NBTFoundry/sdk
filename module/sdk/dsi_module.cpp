// SPDX-License-Identifier: MPL-2.0
// nbt/app/dsi.hpp for app modules and guests: the runner has no DSI channel,
// so there is none. Same interface as src/dsi.cpp.
#include "nbt/app/dsi.hpp"

#include <errno.h>
#include <string.h>

namespace nbt {
namespace app {

Dsi::Dsi() : fd_(-1), running_(false), started_(false), clients_(NULL) {
  wake_[0] = wake_[1] = -1;
  memset(&thread_, 0, sizeof(thread_));
  memset(&mutex_, 0, sizeof(mutex_));
  memset(&answered_, 0, sizeof(answered_));
}

Dsi::~Dsi() {}

bool Dsi::init(int) {
  return false;
}

int Dsi::open(const char*, const Handlers&, int) {
  errno = ENOTCONN;
  return -1;
}

bool Dsi::request(int, uint32_t, const uint8_t*, size_t) const {
  return false;
}

bool Dsi::notify(int, uint32_t) const {
  return false;
}

void Dsi::close(int) {}

void Dsi::stop() {}

}  // namespace app
}  // namespace nbt

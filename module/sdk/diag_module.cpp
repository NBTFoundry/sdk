// SPDX-License-Identifier: MPL-2.0
// nbt/app/diag.hpp's channel for app modules and guests: the runner has no
// diagnostics channel, so there is none. Same interface as src/diag_channel.cpp.
#include "nbt/app/diag.hpp"

#include <string.h>

namespace nbt {
namespace app {

Diag::Diag() : fd_(-1), next_id_(1), via_(kViaNone), cancelled_(false) {
  wake_fd_[0] = wake_fd_[1] = -1;
  memset(&mu_, 0, sizeof(mu_));
}

Diag::~Diag() {}

bool Diag::init() {
  fd_ = -1;
  return false;
}

void Diag::cancel() {
  cancelled_ = true;
}

Diag::Status Diag::request(uint8_t, const uint8_t*, size_t, uint8_t*, size_t, size_t* size,
                           unsigned) {
  if (size) *size = 0;
  return cancelled_ ? kCancelled : kNoChannel;
}

}  // namespace app
}  // namespace nbt

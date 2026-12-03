// SPDX-License-Identifier: MPL-2.0
// nbt/app/accessory.hpp for app modules and guests: the runner has no
// accessory channel, so there is none. Same interface as src/accessory*.cpp.
#include <errno.h>
#include <string.h>

#include "nbt/app/accessory.hpp"

namespace nbt {
namespace app {

Accessory::Accessory()
    : fd_(-1),
      running_(false),
      started_(false),
      claimed_(false),
      session_(0),
      synced_(false),
      ready_(-1),
      switched_(-1),
      reset_(-1),
      switched_count_(0),
      devices_(NULL),
      device_count_(0),
      links_(NULL),
      in_(NULL),
      out_(NULL),
      in_start_(0),
      in_end_(0) {
  wake_[0] = wake_[1] = -1;
  memset(&thread_, 0, sizeof(thread_));
  memset(&mutex_, 0, sizeof(mutex_));
  memset(&send_, 0, sizeof(send_));
  memset(&calls_, 0, sizeof(calls_));
  memset(&answered_, 0, sizeof(answered_));
}

Accessory::~Accessory() {}

bool Accessory::init(int) {
  return false;
}

bool Accessory::hello(const Identity&, int) {
  errno = ENOTCONN;
  return false;
}

size_t Accessory::devices(Device*, size_t) {
  return 0;
}

bool Accessory::take_present_at_start(const char*) {
  return false;
}

int Accessory::switch_phones(uint32_t, int) {
  errno = ENOTCONN;
  return -1;
}

bool Accessory::reset(const char*, int) {
  errno = ENOTCONN;
  return false;
}

int Accessory::open(const char*, int) {
  errno = ENOTCONN;
  return -1;
}

bool Accessory::receive(int, Receive, void*) {
  errno = ENOTCONN;
  return false;
}

bool Accessory::write(int, const uint8_t*, size_t, int) {
  errno = ENOTCONN;
  return false;
}

void Accessory::abort(int) {}

const char* Accessory::why(int) const {
  return "";
}

void Accessory::close(int, int) {}

void Accessory::stop() {}

}  // namespace app
}  // namespace nbt

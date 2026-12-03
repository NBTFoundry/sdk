// SPDX-License-Identifier: MPL-2.0
// nbt::app::Accessory's parts shared by src/accessory.cpp (requests) and
// src/accessory_reader.cpp (the thread).
#ifndef NBT_SRC_ACCESSORY_INTERNAL_HPP
#define NBT_SRC_ACCESSORY_INTERNAL_HPP

#include "nbt/app/accessory.hpp"

namespace nbt {
namespace app {

const size_t kAccessoryDevices = 16;
const size_t kAccessoryInput = NBT_ACCESSORY_FRAME_MAX + 16384;

struct Accessory::Link {
  bool used;
  bool zombie;     // a timed-out open or close: free once CLOSED comes
  bool receiving;  // RECEIVE sent, not ended, not aborted
  bool aborted;
  bool calling;                 // its callback runs: abort() and close() wait for it
  int opened, written, closed;  // answers, -1 until they came
  Receive receive;
  void* user;
  char why[96];
};

/* An answer (NBT_ACCESSORY_*) as errno. */
int accessory_errno(int reason);

}  // namespace app
}  // namespace nbt

#endif

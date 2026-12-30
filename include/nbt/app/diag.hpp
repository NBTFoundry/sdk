// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_DIAG_HPP
#define NBT_APP_DIAG_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* Capability `diag` (bridge 1.8): UDS requests to the car's control units,
 * sent by NBT Manager as the car's one tester (its docs/diag-bridge.md). The
 * signed package lists the control units and what may be asked of each
 * (`bridge-diag`, e.g. `12:read+codes+clear` for the engine; classes read,
 * codes, mhd-monitor (bridge 1.24: 2C 88 01 only), clear, control, mhd-control
 * (bridge 1.27: MHD+'s map slot, exhaust flap and Max Cooling only), drive);
 * anything else is refused. Calls block until the answer: make them off the
 * drawing thread. */
class Diag {
 public:
  enum Status {
    kOk = 0,         // the control unit's answer, positive or 7F negative
    kTimeout = 1,    // no answer in time
    kRefused = 2,    // not allowed by the signed policy
    kNoRoute = 3,    // no gateway reached
    kNotParked = 4,  // a clear while the car is not known to stand still
    kBusy = 5,       // another tester held the gateway
    kMalformed = 6,  // the request was not valid
    kNoChannel = 7,  // not granted, or the manager went away
    kCancelled = 8,  // cancel() was called
  };
  /* How the last answer travelled. */
  enum Via {
    kViaNone = 0,     // nothing was sent
    kViaGateway = 1,  // the car's gateway
    kViaMost = 2,     // the head unit's MOST tunnel, with no gateway in reach
  };
  Diag();
  ~Diag();
  /* From NBT_DIAG_FD; false when the capability was not granted. */
  bool init();
  bool available() const { return fd_ >= 0; }
  /* Aborts any request in flight and makes later requests return kCancelled
   * immediately. Safe to call from another thread. */
  void cancel();
  /* Sends `uds` to control unit `ecu` and waits up to `timeout_ms` (1-10000,
   * 0: 2000) plus a margin for its answer into `answer` (`*size` bytes). */
  Status request(uint8_t ecu, const uint8_t* uds, size_t uds_size, uint8_t* answer, size_t capacity,
                 size_t* size, unsigned timeout_ms = 0);
  /* 22 <did>: the data after the identifier in `out` (`*size` bytes); a
   * negative answer gives kOk with *size 0 and `*nrc` set (may be NULL). */
  Status read(uint8_t ecu, uint16_t did, uint8_t* out, size_t capacity, size_t* size,
              uint8_t* nrc = NULL);
  /* 19 02 <mask>: the stored fault codes, 4 bytes each (3-byte code, status). */
  Status codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t capacity, size_t* size,
               uint8_t* nrc = NULL);
  /* 14 FF FF FF: clears every fault code; only parked. *nrc set when refused. */
  Status clear(uint8_t ecu, uint8_t* nrc = NULL);
  /* The path of the last request answered by NBT Manager, whatever its
   * status: kNoRoute with kViaMost is a unit the tunnel does not reach. */
  Via last_via() const { return via_; }

 private:
  Diag(const Diag&);
  Diag& operator=(const Diag&);

  int fd_;
  int wake_fd_[2];
  uint16_t next_id_;
  Via via_;
  bool cancelled_;
  pthread_mutex_t mu_;
};

}  // namespace app
}  // namespace nbt

#endif

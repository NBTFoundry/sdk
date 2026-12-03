// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_ACCESSORY_HPP
#define NBT_APP_ACCESSORY_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "nbt/accessory_wire.h"

namespace nbt {
namespace app {

/* Capability `accessory` (bridge 1.19): Android phones on the head unit's USB
 * in Android Open Accessory mode, through NBT Manager (its
 * docs/accessory-bridge.md). The manager switches phones with the
 * application's identity and carries each accessory's bulk pair as a link
 * (0-3). Native builds only: modules and guests have none.
 *
 * Calls that wait answer false or -1 with errno: ENOTCONN (no session, or the
 * manager went away), ETIMEDOUT, ENODEV (no USB host), ENOENT (not plugged in
 * any more), EBUSY (in use), EIO (a transfer failed), EBADF (not open),
 * ECANCELED (aborted), EINVAL. One thread at a time per link. */
class Accessory {
 public:
  /* What the phone shows of the application (AOA's six strings, printable,
   * 127 characters at most each). */
  struct Identity {
    const char* manufacturer;
    const char* model;
    const char* description;
    const char* version;
    const char* uri;
    const char* serial;
  };
  struct Device {
    char key[NBT_ACCESSORY_KEY_MAX + 1];  // a reset or a replug gives a new one
    uint16_t vendor, product;
    uint64_t plugged_ms;    // monotonic_ms() when the manager told it
    bool present_at_start;  // in accessory mode before this session: one may run on it
  };
  /* Each read of a link, in order, on Accessory's thread; `data` NULL:
   * receiving ended (why() says why). Return false to stop receiving. Queue
   * and return: no write() or close() from it. */
  typedef bool (*Receive)(int link, const uint8_t* data, size_t size, void* user);

  Accessory();
  ~Accessory();
  /* From NBT_ACCESSORY_FD, or `fd` when not -1; starts the thread. False
   * without the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* Starts a session with `identity`: anything an earlier process left on
   * the channel is skipped, its links are closed, and the accessories are
   * told again. */
  bool hello(const Identity& identity, int timeout_ms);
  /* iDrive's accessory driver cannot start while the application runs. */
  bool driver_claimed() const { return claimed_; }
  /* The accessories ready to open now: how many, at most `max` in `out`. */
  size_t devices(Device* out, size_t max);
  /* True once per accessory that was present at the session's start. */
  bool take_present_at_start(const char* key);
  /* Switches the devices plugged in for at least `min_age_ms` that answer
   * as Android phones; blocks for the USB requests. How many, or -1. */
  int switch_phones(uint32_t min_age_ms, int timeout_ms);
  /* USB reset of an accessory that is not open; it comes back under a new
   * key, or not at all. */
  bool reset(const char* key, int timeout_ms);

  /* A link to accessory `key`: 0-3, or -1. */
  int open(const char* key, int timeout_ms);
  /* Starts receiving: each read through `receive`. */
  bool receive(int link, Receive receive, void* user);
  /* One USB transfer (several above NBT_ACCESSORY_BODY_MAX), waited for;
   * `timeout_ms` -1: as long as it takes. */
  bool write(int link, const uint8_t* data, size_t size, int timeout_ms);
  /* Ends receiving and a write in progress (that write fails ECANCELED); no
   * callback runs for the link once it returns. */
  void abort(int link);
  /* Why receiving ended ("" while it runs). */
  const char* why(int link) const;
  /* Waits for the manager to close it; the link is free afterwards. */
  void close(int link, int timeout_ms);
  /* Ends the thread and the channel: the manager closes the links. */
  void stop();

  struct Link;  // src/accessory_internal.hpp

 private:
  Accessory(const Accessory&);
  Accessory& operator=(const Accessory&);
  static void* main(void* self);
  void loop();
  bool scan();
  void frame(const nbt_accessory_frame& f);
  void data(const nbt_accessory_frame& f);
  void ended(const nbt_accessory_frame& f);
  void plugged(const nbt_accessory_frame& f);
  bool put(uint8_t kind, int link, uint32_t value, const uint8_t* body, size_t size);
  bool wait(const int* answer, int timeout_ms, uint32_t session, const Link* l = NULL);
  Link* link(int link) const;
  void forget();
  void settle(const Link* l);

  int fd_, wake_[2];
  pthread_t thread_;
  pthread_mutex_t mutex_, send_, calls_;
  pthread_cond_t answered_;
  bool running_, started_;
  volatile bool claimed_;
  uint32_t session_;              // the one hello() waits for or runs; 0: none
  bool synced_;                   // the reader found its READY
  int ready_, switched_, reset_;  // answers, -1 until they came
  uint32_t switched_count_;
  Device* devices_;
  size_t device_count_;
  Link* links_;
  uint8_t *in_, *out_;  // the reader's buffer, the encoder's (under send_)
  size_t in_start_, in_end_;
};

}  // namespace app
}  // namespace nbt

#endif

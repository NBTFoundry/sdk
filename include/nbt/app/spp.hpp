// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SPP_HPP
#define NBT_APP_SPP_HPP

#include <pthread.h>

namespace nbt {
namespace app {

/* Capability `spp` (bridge 1.21): the head unit's Bluetooth serial links
 * (/dev/btspp0-7, one per open SPP connection), listed and opened by NBT
 * Manager, which hands over the open link (its docs/spp-bridge.md). */
class Spp {
 public:
  Spp();
  ~Spp();
  /* From NBT_SPP_FD, or `fd` when not -1. False without the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* The links there now, bit n for /dev/btsppn; -1 with errno ENOTCONN or
   * ETIMEDOUT. */
  int list(int timeout_ms);
  /* Opens link `node` (0-7): its descriptor, the caller's to read, write and
   * close; -1 with errno ENOENT (no such link now), EIO (it did not open),
   * EINVAL, ENOTCONN or ETIMEDOUT. Any thread, one question at a time. */
  int open(unsigned node, int timeout_ms);
  void stop();

 private:
  Spp(const Spp&);
  Spp& operator=(const Spp&);
  /* Sends the question, then waits for `kind`'s answer; `link` gets the
   * descriptor that came with it, if any. */
  bool ask(unsigned kind, unsigned node, int timeout_ms, unsigned* argument, int* link);

  int fd_;
  pthread_mutex_t mutex_;
};

}  // namespace app
}  // namespace nbt

#endif

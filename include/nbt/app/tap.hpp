// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_TAP_HPP
#define NBT_APP_TAP_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* Capability `tap` (bridge 1.21): copies of the UDP datagrams and TCP
 * segments the signed `bridge-tap` policy names, as they pass the head unit
 * (NBT Manager's docs/tap-bridge.md). Their peers still get each one;
 * nothing is sent. */
class Tap {
 public:
  /* Called on Tap's own thread, one after another; `rule` is the rule's
   * index in the policy. */
  struct Handlers {
    /* Copies follow (`on`), or the rule's interface is missing or cannot be
     * watched. Once per rule at the start. Optional. */
    void (*state)(unsigned rule, bool on, void* user);
    /* A `udp` rule's copy: the sender's IPv4 address (network order) and
     * port, the UDP payload (valid during the call). Optional. */
    void (*datagram)(unsigned rule, const uint8_t source[4], uint16_t port, const uint8_t* body,
                     size_t size, void* user);
    /* A `tcp` rule's copy: one segment's Ethernet frame as captured (valid
     * during the call). Optional. */
    void (*frame)(unsigned rule, const uint8_t* data, size_t size, void* user);
    void* user;
  };

  Tap();
  ~Tap();
  /* From NBT_TAP_FD, or `fd` when not -1; starts the thread. False without
   * the grant or without `datagram` and `frame`. */
  bool init(const Handlers& handlers, int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* Ends the thread; no handler runs after it returns. */
  void stop();

 private:
  Tap(const Tap&);
  Tap& operator=(const Tap&);
  static void* main(void* self);
  void loop();

  int fd_, wake_[2];
  pthread_t thread_;
  bool started_;
  Handlers handlers_;
};

}  // namespace app
}  // namespace nbt

#endif

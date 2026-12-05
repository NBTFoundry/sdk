// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_WIFI_HPP
#define NBT_APP_WIFI_HPP

#include <pthread.h>
#include <stdint.h>

#include "nbt/wifi_wire.h"

namespace nbt {
namespace app {

/* Capability `wifi` (bridge 1.21): what a phone needs to join the car's
 * Wi-Fi (the CarPlay hotspot or the Wi-Fi Direct group), read by NBT
 * Manager (its docs/wifi-bridge.md). */
class Wifi {
 public:
  Wifi();
  ~Wifi();
  /* From NBT_WIFI_FD, or `fd` when not -1. False without the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* `network` (NBT_WIFI_HOTSPOT or NBT_WIFI_DIRECT) as the manager sees it
   * now, waiting up to `timeout_ms`: true with `out` filled (an empty SSID or
   * no passphrase: the car keeps none the manager can read); false with
   * errno ENOTCONN, EINVAL or ETIMEDOUT. Any thread, one question at a time.
   * Clear `out` after use: it holds passphrases. */
  bool ask(uint8_t network, nbt_wifi_ap* out, int timeout_ms);
  void stop();

 private:
  Wifi(const Wifi&);
  Wifi& operator=(const Wifi&);

  int fd_;
  pthread_mutex_t mutex_;
};

}  // namespace app
}  // namespace nbt

#endif

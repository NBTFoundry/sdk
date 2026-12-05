// SPDX-License-Identifier: MPL-2.0
// What Wifi, Spp and Tap share: their channel and waiting on it.
#ifndef NBT_APP_CAR_LINK_INTERNAL_HPP
#define NBT_APP_CAR_LINK_INTERNAL_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {
namespace car_link {

/* `fd` when not -1, else the descriptor `variable` names; -1 when neither is
 * an open descriptor. Marked close-on-exec. */
int channel(const char* variable, int fd);
/* The deadline `timeout_ms` from now (CLOCK_MONOTONIC, ms). */
uint64_t deadline(int timeout_ms);
/* 1: `fd` is readable; 0: `deadline_ms` passed (errno ETIMEDOUT); -1: the
 * channel closed or failed (errno ENOTCONN). */
int wait_readable(int fd, uint64_t deadline_ms);
/* One datagram, retried on EINTR; false with errno ENOTCONN. */
bool send_datagram(int fd, const uint8_t* data, size_t size);

}  // namespace car_link
}  // namespace app
}  // namespace nbt

#endif

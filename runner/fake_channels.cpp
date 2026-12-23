// SPDX-License-Identifier: MPL-2.0
#include "fake_channels.hpp"

#include <stdint.h>
#include <string.h>

#include "nbt/app/clock.hpp"
#include "nbt/diag_wire.h"
#include "nbt/hud_wire.h"

namespace {

int32_t (*g_app_info)(nbt_app_info*);
uint8_t g_answer[NBT_DIAG_WIRE_MAX];
int g_answer_size;

int32_t fake_app_info(nbt_app_info* out) {
  const int32_t rc = g_app_info(out);
  if (rc == 0) out->flags |= NBT_APP_DIAG | NBT_APP_HUD;
  return rc;
}

/* Any 22 <did> is answered with 1A F8. */
int32_t fake_bridge_send(int32_t source, const void* buf, uint32_t len) {
  if (source == NBT_BRIDGE_HUD) {
    nbt_hud_packet packet;
    return nbt_hud_decode(buf, len, nbt::app::monotonic_ms(), packet) ? static_cast<int32_t>(len) : -NBT_EINVAL;
  }
  nbt_diag_request r;
  if (source != NBT_BRIDGE_DIAG || nbt_diag_request_decode(static_cast<const uint8_t*>(buf), len, &r) || r.size != 3)
    return -NBT_EINVAL;
  const uint8_t value[] = {static_cast<uint8_t>(r.uds[0] + 0x40), r.uds[1], r.uds[2], 0x1a, 0xf8};
  g_answer_size = nbt_diag_reply_encode(r.ecu, r.id, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, value, sizeof(value), g_answer,
                                        sizeof(g_answer));
  return static_cast<int32_t>(len);
}

int32_t fake_bridge_recv(int32_t source, void* buf, uint32_t len) {
  if (source == NBT_BRIDGE_HUD) {
    const nbt_hud_frame f = nbt_hud_make(NBT_HUD_FEATURES, nbt::app::monotonic_ms(), 0, NBT_HUD_INSTRUMENTS);
    if (len < sizeof(f)) return -NBT_EINVAL;
    memcpy(buf, &f, sizeof(f));
    return sizeof(f);
  }
  const int32_t n = g_answer_size;
  if (source != NBT_BRIDGE_DIAG) return -NBT_EBADF;
  if (n <= 0 || static_cast<uint32_t>(n) > len) return -NBT_EAGAIN;
  memcpy(buf, g_answer, static_cast<size_t>(n));
  g_answer_size = 0;
  return n;
}

}  // namespace

void runner_fake_channels(nbt_host_v1* host) {
  g_app_info = host->app_info;
  host->app_info = fake_app_info;
  host->bridge_send = fake_bridge_send;
  host->bridge_recv = fake_bridge_recv;
}

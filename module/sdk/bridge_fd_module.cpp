// SPDX-License-Identifier: MPL-2.0
// The bridge's datagram channels of a module or guest: the runner has the
// descriptors; the C library's send, recv and poll reach them through the
// host table (nbt_module.h). An older runner offers none.
#include "bridge_fd.hpp"

#include <string.h>

#include "nbt_module.h"

namespace nbt {
namespace app {

int bridge_fd(const char* variable, int) {
  if (!NBT_HAS(bridge_send) || !NBT_HAS(app_info)) return -1;
  nbt_app_info info;
  memset(&info, 0, sizeof(info));
  if (nbt_host->app_info(&info) != 0) return -1;
  if (!strcmp(variable, "NBT_DIAG_FD") && (info.flags & NBT_APP_DIAG)) return NBT_FD_BRIDGE + NBT_BRIDGE_DIAG;
  if (!strcmp(variable, "NBT_HUD_FD") && (info.flags & NBT_APP_HUD)) return NBT_FD_BRIDGE + NBT_BRIDGE_HUD;
  return -1;
}

}  // namespace app
}  // namespace nbt

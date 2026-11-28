// SPDX-License-Identifier: MPL-2.0
// The page of an app module or guest: the runner has the page's descriptor
// and events file, and gives them through the host table (companion_*,
// NBT Manager 0.8.0's runner). Same interface as src/companion_port.cpp.
#include <string.h>

#include "companion_port.hpp"
#include "nbt_module.h"

namespace nbt {
namespace app {
namespace companion_port {

namespace {

int g_state;  // 0 not asked, 1 a page, -1 none

}  // namespace

bool open() {
  if (g_state) return g_state > 0;
  g_state = -1;
  if (!NBT_HAS(companion_publish) || !NBT_HAS(companion_events) || !NBT_HAS(app_info)) return false;
  nbt_app_info info;
  memset(&info, 0, sizeof(info));
  // A guest under an older runner: the flag is not set.
  if (nbt_host->app_info(&info) != 0 || !(info.flags & NBT_APP_COMPANION)) return false;
  g_state = 1;
  return true;
}

bool write(const char* page, size_t length) {
  return open() && nbt_host->companion_publish(page, static_cast<uint32_t>(length)) == 0;
}

long events(char* out, size_t size) {
  if (!open()) return -1;
  const int32_t n = nbt_host->companion_events(out, static_cast<uint32_t>(size));
  return n > 0 ? n : 0;
}

}  // namespace companion_port
}  // namespace app
}  // namespace nbt

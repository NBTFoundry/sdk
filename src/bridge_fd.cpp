// SPDX-License-Identifier: MPL-2.0
// Modules and guests use module/sdk/bridge_fd_module.cpp.
#include "bridge_fd.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace nbt {
namespace app {

int bridge_fd(const char* variable, int number) {
  char expected[12];
  snprintf(expected, sizeof(expected), "%d", number);
  const char* value = getenv(variable);
  return value && !strcmp(value, expected) ? number : -1;
}

}  // namespace app
}  // namespace nbt

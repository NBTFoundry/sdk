// SPDX-License-Identifier: MPL-2.0
// Where nbt::app::Companion's page goes (internal): the process's own page
// descriptor and events file in a native program and in nbt-runner
// (src/companion_port.cpp), the runner's host table in a module or guest
// (module/sdk/companion_port_module.cpp).
#ifndef NBT_SDK_COMPANION_PORT_HPP
#define NBT_SDK_COMPANION_PORT_HPP

#include <stddef.h>

namespace nbt {
namespace app {
namespace companion_port {

/* Whether this process has a page (NBT Manager gave one); asks once. */
bool open();
/* Replaces the page with `length` bytes, its sequence line first. */
bool write(const char* page, size_t length);
/* The phone's last events, whole: bytes, 0 when none, -1 without a page. */
long events(char* out, size_t size);

}  // namespace companion_port
}  // namespace app
}  // namespace nbt

#endif

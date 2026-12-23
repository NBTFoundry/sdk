// SPDX-License-Identifier: MPL-2.0
// The descriptor of one of the bridge's datagram channels, or -1 when it was
// not granted: the application's own (src/bridge_fd.cpp), or in a module or
// guest the one its C library passes on to the runner
// (module/sdk/bridge_fd_module.cpp).
#ifndef NBT_SDK_BRIDGE_FD_HPP
#define NBT_SDK_BRIDGE_FD_HPP

namespace nbt {
namespace app {

/* `variable` names the channel in the environment, `number` is its fixed
 * descriptor there: NBT_DIAG_FD 10, NBT_HUD_FD 21. */
int bridge_fd(const char* variable, int number);

}  // namespace app
}  // namespace nbt

#endif

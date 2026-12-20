// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace nbt {
namespace app {

// Compile-time limits of the installed SDK backend. Manager grants (panel,
// accessory, etc.) must still be checked independently on every launch.
struct ProjectionCapabilities {
  bool screen_windows;
  bool wireless;
  int max_width;
  int max_height;
  int max_fps;
};

#if defined(__QNXNTO__) && defined(__X86__)
constexpr ProjectionCapabilities projection = {false, false, 800, 480, 30};
#else
constexpr ProjectionCapabilities projection = {true, true, 1920, 1088, 60};
#endif

}  // namespace app
}  // namespace nbt

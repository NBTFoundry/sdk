// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace nbt {
namespace app {

// How a projection transport is offered on this head unit.
enum WirelessSupport {
  kWirelessAbsent = 0,   // not on this unit: never offered
  kWirelessOptIn = 1,    // experimental: only when the user chooses it, never a default
  kWirelessDefault = 2,  // supported: an automatic choice may pick it
};

// Compile-time limits of the installed SDK backend. Manager grants (panel,
// accessory, etc.) must still be checked independently on every launch.
struct ProjectionCapabilities {
  bool screen_windows;
  // Compatibility (SDK 0.22 and older): an automatic choice may go wireless,
  // i.e. one of the two below is kWirelessDefault.
  bool wireless;
  // The car's Wi-Fi Direct group (wfd0): NBT Evo.
  WirelessSupport wireless_direct;
  // The phone joins the car's access point (uap0): NBT Evo's CarPlay hotspot,
  // the original NBT's iDrive access point (experimental there).
  WirelessSupport wireless_hotspot;
  int max_width;
  int max_height;
  int max_fps;
};

// NBT_TEST_ORIGINAL_NBT: host test builds that behave as the original NBT.
#if (defined(__QNXNTO__) && defined(__X86__)) || defined(NBT_TEST_ORIGINAL_NBT)
constexpr ProjectionCapabilities projection = {false, false, kWirelessAbsent, kWirelessOptIn, 800,
                                               480,   30};
#else
constexpr ProjectionCapabilities projection = {true, true, kWirelessDefault, kWirelessDefault, 1920,
                                               1088, 60};
#endif

static_assert(projection.wireless == (projection.wireless_direct == kWirelessDefault ||
                                      projection.wireless_hotspot == kWirelessDefault),
              "projection.wireless: an automatic choice may go wireless");

}  // namespace app
}  // namespace nbt

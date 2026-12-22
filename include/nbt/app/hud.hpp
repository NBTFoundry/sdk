// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_HUD_HPP
#define NBT_APP_HUD_HPP
#include "nbt/hud_wire.h"
namespace nbt {
namespace app {
// Native bridge 1.25. Keep one instance per application. Nonblocking, no
// background thread. Refresh at 2-5 Hz while the information is current.
class Hud {
 public:
  enum Feature {
    Text = NBT_HUD_LINES,
    Instruments = NBT_HUD_INSTRUMENTS,
    Guidance = NBT_HUD_GUIDANCE,
    Map = NBT_HUD_MAP,
    Graphics = NBT_HUD_GRAPHICS
  };
  enum Gear {
    Unknown = 0,
    Park = 1,
    Reverse = 2,
    Neutral = 3,
    First = 4,
    Second,
    Third,
    Fourth,
    Fifth,
    Sixth,
    Seventh,
    Eighth,
    Ninth,
    Tenth,
    Eleventh,
    Twelfth
  };
  enum Turn {
    Depart = 1,
    Straight = 2,
    KeepLeft = 3,
    KeepRight = 4,
    SlightLeft = 5,
    SlightRight = 6,
    Left = 7,
    Right = 8,
    SharpLeft = 9,
    SharpRight = 10,
    UTurnLeft = 11,
    UTurnRight = 12,
    ExitLeft = 21,
    ExitRight = 22,
    ForkLeft = 25,
    ForkRight = 26,
    MergeLeft = 27,
    MergeRight = 28,
    Destination = 39
  };
  Hud() : fd_(-1), features_() {}
  // Borrows the bridge descriptor, or an injected nonblocking socket for tests.
  bool init(int fd = -1);
  unsigned features();
  bool text(const char* line);
  // -1 omits RPM. Unknown omits gear. At least one value is needed.
  bool instruments(int rpm, Gear gear);
  bool guidance(Turn turn, unsigned metres, const char* road = "");
  // 160 x 96, 2 bits per pixel, high bits first. Black, white, cyan, amber.
  bool map(const uint8_t* pixels, size_t bytes);
  enum Color { Black, White, Cyan, Amber };
  class Canvas {
   public:
    Canvas() : data_() {}
    bool line(unsigned x, unsigned y, unsigned endX, unsigned endY, Color color);
    bool box(unsigned x, unsigned y, unsigned endX, unsigned endY, Color color);

   private:
    friend class Hud;
    bool add(unsigned x, unsigned y, unsigned endX, unsigned endY, Color color, bool fill);
    nbt_hud_frame data_;
  };
  bool draw(const Canvas& canvas);
  bool clear();

 private:
  bool send_frame(nbt_hud_frame frame, const char* label);
  int fd_;
  nbt_hud_frame features_;
};
}  // namespace app
}  // namespace nbt
#endif

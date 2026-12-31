// SPDX-License-Identifier: MPL-2.0
/* Every input as the same few moves (docs/ui.md, "Input"): the iDrive
 * controller, a finger on the touch screen, a USB gamepad and the desktop's
 * keyboard; and what a move does on a page (Page): the focus through its
 * items, tabs and gear, a dialog's answers, a choice. No LVGL. */
#ifndef NBT_UI_NAV_HPP
#define NBT_UI_NAV_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/app/back_gesture.hpp"
#include "nbt/controller/input.hpp"
#include "nbt/gamepad/input.hpp"
#include "nbt/touch/input.hpp"
#include "nbt/ui/page.hpp"

namespace nbt {
namespace ui {

enum NavKey {
  kNavNone,
  kNavPrev,      // the knob turned left, a finger dragged down a row
  kNavNext,      // the knob turned right, a finger dragged up a row
  kNavUp,        // a tilt, the pad's D-pad or stick, the arrow keys
  kNavDown,
  kNavLeft,
  kNavRight,
  kNavPageUp,    // the pad's shoulder buttons, Page Up and Down
  kNavPageDown,
  kNavSelect,    // the knob pushed, the pad's south button, Return
  kNavBack,      // BACK tapped, the pad's east button, Backspace, a swipe to the right
  kNavOption,    // the OPTION key, the pad's north button, Tab
  kNavTap,       // a finger lifted where it went down: at (x, y)
  kNavHold,      // a finger held there for a while, then lifted
  kNavQuit,      // BACK held long (before NBT Manager's own escape), Escape, the window closed
};

struct NavEvent {
  NavKey key;
  int x, y;  // kNavTap, kNavHold: frame pixels
};

/* The moves of every input, in order. A key held when the application
 * started counts only once released. */
class Nav {
 public:
  Nav();
  void reset();
  /* Drops the moves not taken yet, and a pad's buttons and a finger down
   * now (they count once released): the application read the input itself
   * until now (a game) and shows a page. An already held BACK can still
   * become a long press, but its release does not go back. */
  void drop();
  /* A finger's travel per row of a drag, the travel a tap forgives, the
   * travel to the right that is BACK, and how long a hold is (frame pixels,
   * ms). Defaults: 60, 24, a quarter of 1280, 1000. */
  void configure_touch(int step_px, int slop_px, int back_px, unsigned hold_ms);

  /* BACK held while the link to the controller goes is no BACK. */
  void controller(const nbt_controller_wire_state& state, const controller::Event& event,
                  uint64_t now_ms);
  void touch(const touch::Event& event, uint64_t now_ms);
  void gamepad(const nbt_gamepad_wire_state& state, uint64_t now_ms);
  /* A desktop key (nbt::app::HostKey), down or up. */
  void host_key(int key, bool down, uint64_t now_ms);
  void push(NavKey key, int x = 0, int y = 0);

  /* The timers first (a pad's repeat, BACK held long), then the next move;
   * false when there is none. Each call is a look at BACK held: a release
   * read after 250 ms without one (the loop stood still) goes back, however
   * late it is read; it never quits. */
  bool next(uint64_t now_ms, NavEvent* out);
  /* How soon next() needs calling again without new input (ms): a pad's
   * direction or BACK held; 0 when nothing waits. */
  unsigned due_ms() const;

 private:
  enum { kQueue = 32 };
  NavEvent queue_[kQueue];
  size_t head_, count_;
  app::BackGesture back_;
  bool back_dropped_;
  bool back_linked_;  // BACK down, pressed over a link that was up
  uint64_t back_seen_ms_;  // BACK down: when it was last known held (its press, a look)
  gamepad::Navigation pad_nav_;
  nbt_gamepad_wire_state pad_;
  bool pad_seen_, pad_down_;
  // The finger (manager's TouchTracker on the first finger's events).
  int step_px_, slop_px_, back_px_;
  unsigned hold_ms_;
  bool down_, dragging_, swiped_;
  uint64_t down_ms_;
  int start_x_, start_y_, last_x_, last_y_, step_y_;
};

/* Grid columns for `count` tiles: all in one row up to five. */
size_t grid_columns(size_t count);

/* Moves page.focus for a move: kNavPrev/kNavNext through the items, then
 * the tabs, then the gear, and round; in a list kNavUp/kNavDown as they, a
 * page at a time for kNavPageUp/kNavPageDown (`rows` in sight); in a grid
 * by row and by tile. A dialog's focus moves instead while there is one.
 * True when a focus changed. */
bool move_focus(Page& page, NavKey key, size_t rows);

/* What a move asks of the application, the focus moved already. */
struct Action {
  enum Kind {
    kNone,    // nothing for the application (the focus moved, or nothing at all)
    kChoose,  // item `index` chosen (selected, tapped)
    kHold,    // item `index` held (a finger: to move it, a menu)
    kAnswer,  // the dialog's answer `index`
    kDismiss, // BACK or a tap beside a dialog
    kTab,     // tab `index` chosen
    kGear,    // the gear: the application's settings
    kBack,    // BACK on the page
    kOption,  // OPTION on the page
    kQuit,    // leave the application
    kOther,   // a move the page has no use for (kNavLeft in a list): `event`
  };
  Kind kind;
  size_t index;
  NavEvent event;
};

class PageRenderer;

/* `event` on `page` as last drawn by `renderer` (for a finger: what is
 * where): the focus moved, and what the application does with it. */
Action handle(Page& page, const NavEvent& event, const PageRenderer& renderer);

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_NAV_HPP

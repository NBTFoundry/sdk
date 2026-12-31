// SPDX-License-Identifier: MPL-2.0
/* Every input as the same moves, and what they do on a page
 * (nbt/ui/nav.hpp). The finger's gestures are NBT Manager's (its
 * TouchTracker), the focus order its application menu's. */
#include "nbt/ui/nav.hpp"

#include <string.h>

#include "nbt/app/video.hpp"
#include "nbt/ui/renderer.hpp"

namespace nbt {
namespace ui {
namespace {

int distance(int a, int b) {
  return a > b ? a - b : b - a;
}

/* BACK held is looked at every 50 ms (Nav::due_ms). With no look for this
 * long the loop stood still (a file scan, a request that blocks), and the
 * time its release is read at tells nothing of how long the key was held. */
const uint64_t kBackWatchedMs = 250;

/* Slots in the order the knob visits them: the items, the tabs, the gear. */
size_t position_of(const Page& p, size_t n) {
  if (p.focus < n) return p.focus;
  const size_t tabs = p.header.tab_count ? 1u : 0u;
  if (tabs && p.focus == p.tabs_slot()) return n;
  return n + tabs;  // the gear, or a focus out of range
}

size_t slot_at(const Page& p, size_t n, size_t position) {
  if (position < n) return position;
  if (p.header.tab_count && position == n) return p.tabs_slot();
  return p.gear_slot();
}

bool set(size_t& focus, size_t to) {
  if (focus == to) return false;
  focus = to;
  return true;
}

bool turn(Page& p, int delta) {
  const size_t n = p.item_count();
  const size_t total = n + (p.header.tab_count ? 1u : 0u) + (p.header.gear ? 1u : 0u);
  if (!total) return false;
  const size_t at = position_of(p, n);
  const size_t to = delta > 0 ? (at + 1 >= total ? 0 : at + 1) : (at == 0 || at >= total ? total - 1 : at - 1);
  return set(p.focus, slot_at(p, n, to));
}

/* Between the tabs and the gear, in the title row. */
bool header_side(Page& p, NavKey key) {
  if (key == kNavRight && p.header.tab_count && p.header.gear && p.focus == p.tabs_slot()) {
    return set(p.focus, p.gear_slot());
  }
  if (key == kNavLeft && p.header.tab_count && p.header.gear && p.focus == p.gear_slot()) {
    return set(p.focus, p.tabs_slot());
  }
  return false;
}

/* The header's first slot (the tabs, else the gear); slots() when none. */
size_t header_first(const Page& p) {
  return p.header.tab_count ? p.tabs_slot() : p.header.gear ? p.gear_slot() : p.slots();
}

bool grid_move(Page& p, NavKey key, size_t n) {
  const size_t columns = grid_columns(n);
  const bool in_items = p.focus < n;
  switch (key) {
    case kNavLeft:
    case kNavRight:
      if (!in_items) return header_side(p, key);
      if (key == kNavLeft) return p.focus % columns ? set(p.focus, p.focus - 1) : false;
      return p.focus + 1 < n && (p.focus + 1) % columns ? set(p.focus, p.focus + 1) : false;
    case kNavUp:
      if (!in_items) return false;
      if (p.focus >= columns) return set(p.focus, p.focus - columns);
      return header_first(p) < p.slots() ? set(p.focus, header_first(p)) : false;
    case kNavDown:
      if (!in_items) return n ? set(p.focus, 0) : false;
      if (p.focus + columns < n) return set(p.focus, p.focus + columns);
      // A shorter last row: its last tile.
      return p.focus / columns < (n - 1) / columns ? set(p.focus, n - 1) : false;
    case kNavPageUp:
      return in_items ? set(p.focus, p.focus >= 2 * columns ? p.focus - 2 * columns : p.focus % columns)
                      : false;
    case kNavPageDown: {
      if (!in_items) return false;
      const size_t to = p.focus + 2 * columns;
      return set(p.focus, to < n ? to : n - 1);
    }
    default:
      return false;
  }
}

bool list_move(Page& p, NavKey key, size_t n, size_t rows) {
  const size_t page = rows > 1 ? rows - 1 : 1;
  switch (key) {
    case kNavUp:
      return turn(p, -1);
    case kNavDown:
      return turn(p, 1);
    case kNavLeft:
    case kNavRight:
      return header_side(p, key);
    case kNavPageUp:
      if (!n) return false;
      return set(p.focus, p.focus < n && p.focus > page ? p.focus - page : 0);
    case kNavPageDown:
      if (!n) return false;
      return set(p.focus, p.focus < n && p.focus + page < n ? p.focus + page : n - 1);
    default:
      return false;
  }
}

bool dialog_move(Dialog& d, NavKey key) {
  const size_t n = d.item_count < kDialogItems ? d.item_count : kDialogItems;
  if (!n) return false;
  const bool back = key == kNavPrev || key == kNavUp || key == kNavLeft || key == kNavPageUp;
  const bool on = key == kNavNext || key == kNavDown || key == kNavRight || key == kNavPageDown;
  if (back && d.focus > 0) return set(d.focus, d.focus > n ? n - 1 : d.focus - 1);
  if (on && d.focus + 1 < n) return set(d.focus, d.focus + 1);
  return false;
}

}  // namespace

Nav::Nav() {
  app::BackGestureConfig back;
  app::back_gesture_defaults(&back);
  back.tap_max_ms = back.hold_ms = back.long_hold_ms;
  back_.configure(back);
  configure_touch(60, 24, 320, 1000);
  reset();
}

void Nav::reset() {
  head_ = count_ = 0;
  back_.reset();
  back_dropped_ = back_linked_ = false;
  back_seen_ms_ = 0;
  pad_nav_.reset();
  memset(&pad_, 0, sizeof(pad_));
  pad_seen_ = pad_down_ = false;
  down_ = dragging_ = swiped_ = false;
  down_ms_ = 0;
  start_x_ = start_y_ = last_x_ = last_y_ = step_y_ = 0;
}

void Nav::drop() {
  head_ = count_ = 0;
  back_dropped_ = back_.held();
  pad_nav_.reset();
  memset(&pad_, 0, sizeof(pad_));
  pad_seen_ = pad_down_ = false;
  down_ = dragging_ = swiped_ = false;
}

void Nav::configure_touch(int step_px, int slop_px, int back_px, unsigned hold_ms) {
  step_px_ = step_px > 0 ? step_px : 1;
  slop_px_ = slop_px > 0 ? slop_px : 1;
  back_px_ = back_px > 0 ? back_px : 1;
  hold_ms_ = hold_ms;
}

void Nav::push(NavKey key, int x, int y) {
  if (key == kNavNone || count_ == kQueue) return;
  NavEvent& e = queue_[(head_ + count_++) % kQueue];
  e.key = key;
  e.x = x;
  e.y = y;
}

void Nav::controller(const nbt_controller_wire_state& state, const controller::Event& event,
                     uint64_t now_ms) {
  for (int32_t i = 0; i < event.rotation && i < 8; ++i) push(kNavNext);
  for (int32_t i = 0; i > event.rotation && i > -8; --i) push(kNavPrev);
  if (event.pressed & NBT_CONTROLLER_TILT_UP) push(kNavUp);
  if (event.pressed & NBT_CONTROLLER_TILT_DOWN) push(kNavDown);
  if (event.pressed & NBT_CONTROLLER_TILT_LEFT) push(kNavLeft);
  if (event.pressed & NBT_CONTROLLER_TILT_RIGHT) push(kNavRight);
  if (event.pressed & NBT_CONTROLLER_PUSH) push(kNavSelect);
  if (event.pressed & NBT_CONTROLLER_OPTION) push(kNavOption);
  // BACK: its release goes back; held long, the application leaves: seen at
  // a look (next()), and at the release in case no look fell on the
  // threshold. `now_ms` is when the input was read, not when the key moved:
  // the key is known to have been held only until the last look (what is
  // read after a stall, BACK still down in it or not, was all sent before).
  // A release read after the loop stood still counts from that look, so a
  // press before a stall goes back and does not quit.
  const bool back_down = (state.keys & NBT_CONTROLLER_BACK) != 0;
  // The link to the controller gone while BACK is held: its keys read as up,
  // and nobody let go. The press is forgotten, it neither goes back nor quits.
  if (back_linked_ && !state.connected) {
    back_.reset();
    back_linked_ = back_dropped_ = false;
    return;
  }
  if (back_down && !back_.held()) {  // its press
    back_seen_ms_ = now_ms;
    back_linked_ = state.connected != 0;
  }
  const bool watched = now_ms >= back_seen_ms_ && now_ms - back_seen_ms_ <= kBackWatchedMs;
  const uint64_t back_ms = back_down || watched ? now_ms : back_seen_ms_;
  if (!back_down && back_.poll(back_ms) == app::BackGesture::kLongHold) push(kNavQuit);
  if (back_.update(back_down, back_ms, false) == app::BackGesture::kTap && !back_dropped_) {
    push(kNavBack);
  }
  if (!back_down) back_dropped_ = back_linked_ = false;
}

void Nav::touch(const touch::Event& event, uint64_t now_ms) {
  const int x = event.x, y = event.y;
  if (event.phase == touch::Down) {
    down_ = true;
    dragging_ = swiped_ = false;
    down_ms_ = now_ms;
    start_x_ = last_x_ = x;
    start_y_ = last_y_ = step_y_ = y;
    return;
  }
  if (!down_) return;
  if (event.phase == touch::Cancel) {
    down_ = false;
    return;
  }
  last_x_ = x;
  last_y_ = y;
  if (event.phase == touch::Up) {
    down_ = false;
    if (!dragging_ && !swiped_ && distance(last_x_, start_x_) <= slop_px_ &&
        distance(last_y_, start_y_) <= slop_px_) {
      const bool hold = hold_ms_ && now_ms >= down_ms_ && now_ms - down_ms_ >= hold_ms_;
      push(hold ? kNavHold : kNavTap, start_x_, start_y_);
    }
    return;
  }
  if (swiped_) return;
  const int right = last_x_ - start_x_, vertical = distance(last_y_, start_y_);
  if (!dragging_) {
    if (right >= back_px_ && vertical * 2 < right) {
      swiped_ = true;
      push(kNavBack);
      return;
    }
    if (vertical > slop_px_ && vertical >= distance(last_x_, start_x_)) {
      dragging_ = true;
    } else {
      return;  // sideways or still: no step, maybe a swipe yet
    }
  }
  const int steps = (step_y_ - last_y_) / step_px_;  // the finger up: the list goes on
  step_y_ -= steps * step_px_;
  for (int i = 0; i < steps && i < 16; ++i) push(kNavNext);
  for (int i = 0; i > steps && i > -16; --i) push(kNavPrev);
}

void Nav::gamepad(const nbt_gamepad_wire_state& state, uint64_t now_ms) {
  const uint32_t before = pad_seen_ ? pad_.buttons : state.buttons;
  pad_ = state;
  pad_seen_ = true;
  const gamepad::NavigationEvent e = pad_nav_.update(state, now_ms);
  const uint32_t moves = e.pressed | e.repeated;
  if (moves & NBT_GAMEPAD_UP) push(kNavUp);
  if (moves & NBT_GAMEPAD_DOWN) push(kNavDown);
  if (moves & NBT_GAMEPAD_LEFT) push(kNavLeft);
  if (moves & NBT_GAMEPAD_RIGHT) push(kNavRight);
  const uint32_t pressed = state.buttons & ~before;
  if (pressed & NBT_GAMEPAD_SOUTH) push(kNavSelect);
  if (pressed & NBT_GAMEPAD_EAST) push(kNavBack);
  if (pressed & NBT_GAMEPAD_NORTH) push(kNavOption);
  if (pressed & NBT_GAMEPAD_LB) push(kNavPageUp);
  if (pressed & NBT_GAMEPAD_RB) push(kNavPageDown);
  // A direction held (as gamepad::Navigation reads the stick) repeats.
  const uint32_t dirs = NBT_GAMEPAD_UP | NBT_GAMEPAD_DOWN | NBT_GAMEPAD_LEFT | NBT_GAMEPAD_RIGHT;
  pad_down_ = state.connected && ((state.buttons & dirs) || state.lx < -6553 || state.lx > 6553 ||
                                  state.ly < -6553 || state.ly > 6553);
}

void Nav::host_key(int key, bool down, uint64_t now_ms) {
  (void)now_ms;
  if (!down) return;
  switch (key) {
    case app::kHostKeyUp:
      push(kNavUp);
      break;
    case app::kHostKeyDown:
      push(kNavDown);
      break;
    case app::kHostKeyLeft:
      push(kNavLeft);
      break;
    case app::kHostKeyRight:
      push(kNavRight);
      break;
    case app::kHostKeyReturn:
      push(kNavSelect);
      break;
    case app::kHostKeyBackspace:
      push(kNavBack);
      break;
    case app::kHostKeyTab:
      push(kNavOption);
      break;
    case app::kHostKeyEscape:
      push(kNavQuit);
      break;
    default:
      break;
  }
}

bool Nav::next(uint64_t now_ms, NavEvent* out) {
  if (back_.poll(now_ms) == app::BackGesture::kLongHold) push(kNavQuit);
  if (back_.held()) back_seen_ms_ = now_ms;  // a look while it is held
  if (pad_seen_ && pad_.connected) {
    const gamepad::NavigationEvent e = pad_nav_.update(pad_, now_ms);
    if (e.repeated & NBT_GAMEPAD_UP) push(kNavUp);
    if (e.repeated & NBT_GAMEPAD_DOWN) push(kNavDown);
    if (e.repeated & NBT_GAMEPAD_LEFT) push(kNavLeft);
    if (e.repeated & NBT_GAMEPAD_RIGHT) push(kNavRight);
  }
  if (!count_) return false;
  *out = queue_[head_];
  head_ = (head_ + 1) % kQueue;
  --count_;
  return true;
}

unsigned Nav::due_ms() const {
  // A held direction repeats, BACK held may become a long hold: look again soon.
  return count_ ? 1u : (pad_down_ || back_.held()) ? 50u : 0u;
}

size_t grid_columns(size_t count) {
  return count == 0 ? 1u : count < 5 ? count : 5u;
}

bool move_focus(Page& p, NavKey key, size_t rows) {
  if (p.dialog) return dialog_move(*p.dialog, key);
  if (key == kNavPrev) return turn(p, -1);
  if (key == kNavNext) return turn(p, 1);
  const size_t n = p.item_count();
  return p.list == kListGrid ? grid_move(p, key, n) : list_move(p, key, n, rows);
}

Action handle(Page& p, const NavEvent& e, const PageRenderer& renderer) {
  Action a;
  a.kind = Action::kNone;
  a.index = 0;
  a.event = e;
  if (e.key == kNavQuit) {
    a.kind = Action::kQuit;
    return a;
  }
  const size_t n = p.item_count();
  if (p.dialog) {
    Dialog& d = *p.dialog;
    if (e.key == kNavSelect) {
      a.kind = d.item_count ? Action::kAnswer : Action::kDismiss;
      a.index = d.focus;
    } else if (e.key == kNavBack) {
      a.kind = Action::kDismiss;
    } else if (e.key == kNavTap || e.key == kNavHold) {
      const Hit hit = renderer.hit(e.x, e.y);
      if (hit.kind == Hit::kDialogItem) {
        d.focus = hit.index;
        a.kind = Action::kAnswer;
        a.index = hit.index;
      } else if (hit.kind == Hit::kDialogOutside) {
        a.kind = Action::kDismiss;
      }
    } else {
      (void)move_focus(p, e.key, renderer.rows_in_sight());
    }
    return a;
  }
  size_t slot = p.focus;
  bool hold = false;
  switch (e.key) {
    case kNavSelect:
      break;
    case kNavTap:
    case kNavHold: {
      const Hit hit = renderer.hit(e.x, e.y);
      if (hit.kind == Hit::kTab) {
        a.kind = Action::kTab;
        a.index = hit.index;
        return a;
      }
      if (hit.kind != Hit::kSlot || hit.index >= p.slots()) return a;
      slot = p.focus = hit.index;
      hold = e.key == kNavHold;
      break;
    }
    case kNavBack:
      a.kind = Action::kBack;
      return a;
    case kNavOption:
      a.kind = Action::kOption;
      return a;
    default:
      if (!move_focus(p, e.key, renderer.rows_in_sight())) a.kind = Action::kOther;
      return a;
  }
  if (slot < n) {
    a.kind = hold ? Action::kHold : Action::kChoose;
    a.index = slot;
  } else if (hold) {
    a.kind = Action::kNone;
  } else if (p.header.gear && slot == p.gear_slot()) {
    a.kind = Action::kGear;
  } else if (p.header.tab_count && slot == p.tabs_slot()) {
    a.kind = Action::kTab;
    a.index = (p.header.tab + 1) % p.header.tab_count;
  }
  return a;
}

}  // namespace ui
}  // namespace nbt

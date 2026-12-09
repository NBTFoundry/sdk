// SPDX-License-Identifier: MPL-2.0
/* A Page on the phone too (docs/ui.md, "On the phone"): its texts as the
 * phone app's widgets (capability `companion`, nbt/app/companion.hpp) and the
 * driver's taps back as the same Actions as the car's controls (nav.hpp). No
 * LVGL.
 *
 *   title, status, lines, aside, code, toast   texts
 *   progress, step                             bars
 *   items                                      buttons; a paged list beyond 8
 *   tabs, gear                                 a choice (else buttons), a button
 *   dialog                                     only it: its texts, bar, answers
 *
 * Hints (about the car's controls), the badge, custom drawing and the QR code
 * stay on the car. */
#ifndef NBT_UI_PHONE_HPP
#define NBT_UI_PHONE_HPP

#include "nbt/app/companion.hpp"
#include "nbt/ui/nav.hpp"
#include "nbt/ui/page.hpp"

namespace nbt {
namespace ui {

/* Items shown as buttons; more go in a list the phone pages through. */
static const size_t kPhoneButtons = 8;

class PhonePage {
 public:
  explicit PhonePage(app::Companion& companion) : companion_(companion), first_(0) {}

  /* `page` as the phone's page, published when it changed (each frame is
   * fine): false when the companion is not there or did not take it. `back`:
   * a Back button (Action::kBack). */
  bool show(const Page& page, bool back = false);
  /* The phone's next event on `page`, as last shown, into *out (the focus
   * follows it, as with handle()); false when none is left. A list asking for
   * other rows gives kNone: the next show() has them. */
  bool next(Page& page, Action* out);

 private:
  app::Companion& companion_;
  unsigned first_;
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_PHONE_HPP

// SPDX-License-Identifier: MPL-2.0
/* What a page does by itself (docs/ui.md, "Motion"): the cursor slides to the
 * focused row or tile, a bar fills smoothly, a dialog rises into place, a
 * notice comes and fades, the dots after a busy title run; a page deeper or
 * less deep in the menus than the last comes in from the side, a countdown
 * drains, a line fills along an item held down. Short, and only the parts
 * that move are drawn again (a page coming in: all of it, a few times).
 * Process state, as the theme: on by default. No LVGL. */
#ifndef NBT_UI_MOTION_HPP
#define NBT_UI_MOTION_HPP

namespace nbt {
namespace ui {

/* Off: every page is drawn as it ends up, at once (a slow frame rate, a
 * picture for a test or a screenshot). */
void set_motion(bool on);
bool motion();

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_MOTION_HPP

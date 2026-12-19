// SPDX-License-Identifier: MPL-2.0
/* The phone's link at the title row's right end (Header::link): a phone, and
 * Wi-Fi's arcs or USB's trident beside it; the phone muted and slashed when
 * no phone is linked. Vector pieces only: the kit's fonts hold no symbols. */
#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace page {
namespace {

using draw::box;
using draw::px;

// LVGL keeps a line's points, not a copy: one array per density.
const lv_point_precise_t kStem[] = {{8, 2}, {8, 17}},
                         kStem2[] = {{16, 4}, {16, 34}};
const lv_point_precise_t kHead[] = {{5, 6}, {8, 2}, {11, 6}},
                         kHead2[] = {{10, 12}, {16, 4}, {22, 12}};
const lv_point_precise_t kLeft[] = {{8, 16}, {3, 12}, {3, 11}},
                         kLeft2[] = {{16, 32}, {6, 24}, {6, 22}};
const lv_point_precise_t kRight[] = {{8, 14}, {13, 11}, {13, 10}},
                         kRight2[] = {{16, 28}, {26, 22}, {26, 20}};
const lv_point_precise_t kSlash[] = {{0, 22}, {15, 0}}, kSlash2[] = {{0, 44}, {30, 0}};

const int32_t kPhoneW = 11, kPhoneH = 18, kGap = 5, kWifiW = 18, kUsbW = 16;

bool line(lv_obj_t* parent, const lv_point_precise_t* one, const lv_point_precise_t* two,
          uint32_t count, int32_t x, int32_t y, uint32_t color) {
  lv_obj_t* l = lv_line_create(parent);
  if (!l) return false;
  lv_line_set_points(l, draw::density() >= 2 ? two : one, count);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_style_line_width(l, px(2), 0);
  lv_obj_set_style_line_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_line_rounded(l, true, 0);
  return true;
}

/* Arcs of a fan opening upwards, centred on (cx, cy), `r` their outer radius. */
bool arc(lv_obj_t* parent, int32_t cx, int32_t cy, int32_t r, uint32_t color) {
  lv_obj_t* a = lv_arc_create(parent);
  if (!a) return false;
  lv_obj_remove_style_all(a);
  lv_obj_set_pos(a, cx - r, cy - r);
  lv_obj_set_size(a, 2 * r, 2 * r);
  lv_arc_set_bg_angles(a, 225, 315);
  lv_arc_set_angles(a, 225, 315);
  const lv_part_t parts[] = {LV_PART_MAIN, LV_PART_INDICATOR};
  for (size_t i = 0; i < 2; ++i) {
    lv_obj_set_style_arc_width(a, px(2), parts[i]);
    lv_obj_set_style_arc_color(a, lv_color_hex(color), parts[i]);
    lv_obj_set_style_arc_opa(a, LV_OPA_COVER, parts[i]);
    lv_obj_set_style_arc_rounded(a, true, parts[i]);
  }
  return true;
}

bool phone(lv_obj_t* icon, int32_t top, uint32_t color) {
  lv_obj_t* body = box(icon, 0, top, px(kPhoneW), px(kPhoneH), 0, LV_OPA_TRANSP, 0);
  if (!body || !box(icon, px(4), top + px(kPhoneH - 5), px(3), px(2), color, LV_OPA_COVER, px(1))) {
    return false;
  }
  lv_obj_set_style_radius(body, px(3), 0);
  lv_obj_set_style_border_width(body, px(2), 0);
  lv_obj_set_style_border_color(body, lv_color_hex(color), 0);
  lv_obj_set_style_border_opa(body, LV_OPA_COVER, 0);
  return true;
}

}  // namespace

int32_t link_width(Link link) {
  switch (link) {
    case kLinkNone:
      return px(kPhoneW + 5);
    case kLinkWifi:
      return px(kPhoneW + kGap + kWifiW);
    case kLinkUsb:
      return px(kPhoneW + kGap + kUsbW);
    default:
      return 0;
  }
}

int link_icon(const Palette& c, lv_obj_t* parent, Link link, int32_t x, int32_t y, int32_t height) {
  const int32_t width = link_width(link);
  if (!width) return 0;
  lv_obj_t* icon = box(parent, x, y, width, height, 0, LV_OPA_TRANSP, 0);
  if (!icon) return -1;
  const int32_t mid = height / 2, top = mid - px(kPhoneH / 2);
  if (link == kLinkNone) {
    return phone(icon, top, c.muted) &&
                   line(icon, kSlash, kSlash2, 2, 0, top - px(2), c.muted)
               ? 0
               : -1;
  }
  if (!phone(icon, top, c.foreground)) return -1;
  const int32_t gx = px(kPhoneW + kGap);
  const uint32_t color = draw::kLive;
  if (link == kLinkWifi) {
    const int32_t cx = gx + px(kWifiW / 2), cy = mid + px(5);
    return arc(icon, cx, cy, px(12), color) && arc(icon, cx, cy, px(7), color) &&
                   box(icon, cx - px(2), cy - px(2), px(4), px(4), color, LV_OPA_COVER,
                       LV_RADIUS_CIRCLE)
               ? 0
               : -1;
  }
  const int32_t gy = mid - px(10);
  return line(icon, kStem, kStem2, 2, gx, gy, color) &&
                 line(icon, kHead, kHead2, 3, gx, gy, color) &&
                 line(icon, kLeft, kLeft2, 3, gx, gy, color) &&
                 line(icon, kRight, kRight2, 3, gx, gy, color) &&
                 box(icon, gx + px(1), gy + px(8), px(4), px(4), color, LV_OPA_COVER,
                     LV_RADIUS_CIRCLE) &&
                 box(icon, gx + px(11), gy + px(7), px(4), px(4), color, LV_OPA_COVER, 0) &&
                 box(icon, gx + px(6), gy + px(16), px(4), px(4), color, LV_OPA_COVER,
                     LV_RADIUS_CIRCLE)
             ? 0
             : -1;
}

}  // namespace page
}  // namespace ui
}  // namespace nbt

// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_FRONTEND_PIXEL_CONVERT_HPP
#define NBT_FRONTEND_PIXEL_CONVERT_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace frontend {

/* `count` pixels of 0RGB1555 to RGB565, green widened to 6 bits by repeating
 * its top bit. Both rows at even addresses; they may be the same row. With
 * NEON on the head unit (eight pixels a step), plain C elsewhere. */
void rgb1555_to_565(const uint16_t* in, uint16_t* out, size_t count);

}  // namespace frontend
}  // namespace nbt

#endif /* NBT_FRONTEND_PIXEL_CONVERT_HPP */

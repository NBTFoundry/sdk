// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_KD_RGBA_HPP
#define NBT_APP_SRC_VIDEO_KD_RGBA_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/app/video_kd.hpp"

namespace nbt {
namespace app {

// A picture as GLES takes it: R, G, B, 255 in memory, rows tightly packed.
void to_rgba(uint32_t* out, const void* pixels, kd::Source source, int w, int h, size_t pitch);

}  // namespace app
}  // namespace nbt
#endif

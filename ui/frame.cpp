// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/frame.hpp"

namespace nbt {
namespace ui {

void Area::add(const Area& other) {
  if (other.empty()) return;
  if (empty()) {
    *this = other;
    return;
  }
  const size_t right = x + width > other.x + other.width ? x + width : other.x + other.width;
  const size_t bottom = y + height > other.y + other.height ? y + height : other.y + other.height;
  x = x < other.x ? x : other.x;
  y = y < other.y ? y : other.y;
  width = right - x;
  height = bottom - y;
}

bool Frame::valid() const {
  return pixels && width && height && stride >= width * 4 && stride % 4 == 0 &&
         reinterpret_cast<uintptr_t>(pixels) % 4 == 0 && height <= SIZE_MAX / stride;
}

uint32_t Frame::digest() const {
  uint32_t h = 2166136261u;
  if (!valid()) return h;
  for (size_t y = 0; y < height; ++y) {
    const unsigned char* row = pixels + y * stride;
    for (size_t i = 0; i < width * 4; ++i) h = (h ^ row[i]) * 16777619u;
  }
  return h;
}

}  // namespace ui
}  // namespace nbt

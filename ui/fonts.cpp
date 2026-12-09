// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/fonts.hpp"

namespace nbt {
namespace ui {
namespace {

const nbt_ui_font_set* chosen = NULL;

}  // namespace

void use_fonts(const nbt_ui_font_set* set) {
  chosen = set;
}

Fonts fonts(Language language, int density) {
  const nbt_ui_font_set& set = chosen ? *chosen : nbt_ui_fonts;
  const unsigned face = language == kChinese ? 1u : language == kJapanese ? 2u : 0u;
  const unsigned big = density >= 2 ? 3u : 0u;  // 14, 18, 24 or 28, 36, 48
  Fonts f;
  f.line = set.fonts[face][big + 0];
  f.item = set.fonts[face][big + 1];
  f.title = set.fonts[face][big + 2];
  f.code = set.code[density >= 2 ? 1 : 0];
  return f;
}

}  // namespace ui
}  // namespace nbt

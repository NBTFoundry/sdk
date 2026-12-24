// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/fonts.hpp"

namespace nbt {
namespace ui {
namespace {

const nbt_ui_font_set* chosen = NULL;

/* The set's face of `language`: latin, sc, jp, kr, tc. */
unsigned face_of(Language language) {
  switch (language) {
    case kChinese:
      return 1;
    case kJapanese:
      return 2;
    case kKorean:
      return 3;
    case kChineseTaiwan:
      return 4;
    default:
      return 0;
  }
}

}  // namespace

void use_fonts(const nbt_ui_font_set* set) {
  chosen = set;
}

Fonts fonts(Language language, int density) {
  const nbt_ui_font_set& set = chosen ? *chosen : nbt_ui_fonts;
  const unsigned face = face_of(language);
  /* An application's set made before the face existed: it has no text in that
   * language either, so the kit's words are all there is to draw. */
  const nbt_ui_font_set& drawn = set.fonts[face][0] ? set : nbt_ui_fonts;
  const unsigned big = density >= 2 ? 3u : 0u;  // 14, 18, 24 or 28, 36, 48
  Fonts f;
  f.line = drawn.fonts[face][big + 0];
  f.item = drawn.fonts[face][big + 1];
  f.title = drawn.fonts[face][big + 2];
  f.code = set.code[density >= 2 ? 1 : 0];
  return f;
}

}  // namespace ui
}  // namespace nbt

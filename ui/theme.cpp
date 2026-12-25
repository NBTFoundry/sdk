// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/theme.hpp"

#include <string.h>

namespace nbt {
namespace ui {
namespace {

/* Each follows photographs of that make's own screen (NBT Manager's
 * docs/head-unit-interfaces.md, "The car's make and iDrive's look"). BMW: a
 * black page of dark tiles under a header strip, the selected one filled deep
 * red. MINI: a solid blue bar with a dot at its left, over a page that turns
 * deep blue, behind it the rings of the round display. Supra: an orange-red
 * glow under the selected row, fading to the right, with a bright edge and
 * underline, a line under the title and a rail down the left with the
 * controller's knob on it. Sport is a separate manual choice, not a make:
 * a static dark neutral surface, cool-blue focus, and warm warning ink. */
const Palette kPalettes[kThemes] = {
    {0x080808, 0xffffff, 0xa9abae, 0xb01414, 0x6a0a0a, 0x2a2a2a, 0xff8a80, 0xc82020, 0x161616,
     0xf01212, 0x3a3a3a, 0, 0, 0, 0, kLookTiles, 0x181818, 0x080808},
    {0x05080c, 0xffffff, 0xa8b4c0, 0x0a7cc4, 0x0a7cc4, 0x1a2430, 0x7fd0ff, 0x1296e6, 0x0e1620,
     0x38d8f0, 0x24384c, 6, 0, 0, 0, kLookBars, 0x0b1622, 0x06233b},
    {0x060606, 0xffffff, 0xb0aeac, 0x7a2606, 0x361204, 0x242220, 0xffa07a, 0x9c3a0c, 0x151312,
     0xf85828, 0x7a3a22, 0, 4, 2, 1, kLookGlow, 0x0c0c0c, 0x060606},
    {0x090f18, 0xeef4ff, 0xa8b7c8, 0x203b5a, 0x203b5a, 0x2a3949, 0xf6ce86, 0x46351f, 0x14202e,
     0x80bbff, 0x314354, 7, 3, 0, 2, kLookFlat, 0x111b28, 0x090f18},
};
const char* const kCodes[kThemes] = {"bmw", "mini", "supra", "sport"};
const char* const kNames[kThemes] = {"BMW", "MINI", "Supra", "Sport"};
Theme shown = kThemeBmw;

char lower(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/* `word` (lower case) in the `n` bytes at `s`, whatever their case. */
bool contains(const char* s, size_t n, const char* word) {
  const size_t length = strlen(word);
  for (size_t i = 0; i + length <= n; ++i) {
    size_t k = 0;
    while (k < length && lower(s[i + k]) == word[k]) ++k;
    if (k == length) return true;
  }
  return false;
}

/* A make named in a value: Toyota is the Supra, MINI, BMW (BMW i too). */
bool make_of(const char* s, size_t n, Theme* theme) {
  if (contains(s, n, "toyota")) {
    *theme = kThemeSupra;
  } else if (contains(s, n, "mini")) {
    *theme = kThemeMini;
  } else if (contains(s, n, "bmw")) {
    *theme = kThemeBmw;
  } else {
    return false;
  }
  return true;
}

/* The value of `key=` when the line `s` (n bytes) is that key, else NULL. */
const char* value_of(const char* s, size_t n, const char* key, size_t* length) {
  const size_t k = strlen(key);
  if (n <= k || memcmp(s, key, k) || s[k] != '=') return NULL;
  *length = n - k - 1;
  return s + k + 1;
}

}  // namespace

const char* theme_name(Theme theme) {
  return static_cast<unsigned>(theme) < kThemes ? kNames[theme] : kNames[0];
}

bool theme_setting_parse(const char* text, int* choice) {
  if (!text) return false;
  if (!strcmp(text, "auto")) {
    *choice = kThemeAuto;
    return true;
  }
  for (unsigned i = 0; i < kThemes; ++i) {
    if (!strcmp(text, kCodes[i])) {
      *choice = static_cast<int>(i);
      return true;
    }
  }
  return false;
}

const char* theme_setting_code(int choice) {
  return choice >= 0 && static_cast<unsigned>(choice) < kThemes ? kCodes[choice] : "auto";
}

bool theme_from_car_config(const char* text, size_t size, Theme* theme) {
  static const char* const kKeys[] = {"OEMIconLabel", "OEMIcon", "Manufacturer"};
  const size_t kKeyCount = sizeof(kKeys) / sizeof(kKeys[0]);
  Theme found[kKeyCount];
  bool has[kKeyCount] = {false, false, false};
  bool general = false;
  if (!text) return false;
  for (size_t at = 0; at < size;) {
    const char* line = text + at;
    const char* end = static_cast<const char*>(memchr(line, '\n', size - at));
    size_t n = end ? static_cast<size_t>(end - line) : size - at;
    at += n + 1;
    if (n && line[n - 1] == '\r') --n;
    if (n && line[0] == '[') {
      general = n == 9 && !memcmp(line, "[General]", 9);
      continue;
    }
    for (size_t k = 0; general && k < kKeyCount; ++k) {
      size_t length = 0;
      const char* value = value_of(line, n, kKeys[k], &length);
      if (value && !has[k]) has[k] = make_of(value, length, &found[k]);
    }
  }
  for (size_t k = 0; k < kKeyCount; ++k) {
    if (has[k]) {
      *theme = found[k];
      return true;
    }
  }
  return false;
}

Theme theme_effective(int choice, int car) {
  if (choice >= 0 && static_cast<unsigned>(choice) < kThemes) return static_cast<Theme>(choice);
  return car >= 0 && car < kThemeSport ? static_cast<Theme>(car) : kThemeBmw;
}

Theme theme_from_code(const char* code) {
  for (unsigned i = 0; code && i < kThemes; ++i) {
    if (!strcmp(code, kCodes[i])) return static_cast<Theme>(i);
  }
  return kThemeBmw;
}

const char* theme_code(Theme theme) {
  return static_cast<unsigned>(theme) < kThemes ? kCodes[theme] : kCodes[0];
}

const Palette& palette(Theme theme) {
  return kPalettes[static_cast<unsigned>(theme) < kThemes ? theme : kThemeBmw];
}

void set_theme(Theme theme) {
  shown = static_cast<unsigned>(theme) < kThemes ? theme : kThemeBmw;
}

Theme theme() {
  return shown;
}

}  // namespace ui
}  // namespace nbt

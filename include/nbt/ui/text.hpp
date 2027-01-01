// SPDX-License-Identifier: MPL-2.0
/* Texts in NBT Manager's languages, for an application's screen and
 * its phone page (docs/ui.md, "Texts"). No LVGL: an application that draws
 * nothing itself uses them too. (The status line is printable ASCII: not a
 * catalog text.)
 *
 * A catalog is a folder of <code>.txt files, one `key = text` per line,
 * turned into C++ by tools/ui_text.py: an enum of ids and a Catalog. The
 * language shown is process state: set_language(lifecycle.language()) once
 * at start-up. Texts take {1} and {2}, replaced by strings only (textf), so
 * a translation cannot change argument types. */
#ifndef NBT_UI_TEXT_HPP
#define NBT_UI_TEXT_HPP

#include <stddef.h>

namespace nbt {
namespace ui {

/* NBT Manager's order (NBT_LANGUAGE codes en, fr, de, it, es, zh, ja, cs, pl,
 * pt, ru, ko, zh-TW): a new language goes at the end. Portuguese is
 * Portugal's, kChinese is Simplified. */
enum Language {
  kEnglish,
  kFrench,
  kGerman,
  kItalian,
  kSpanish,
  kChinese,
  kJapanese,
  kCzech,
  kPolish,
  kPortuguese,
  kRussian,
  kKorean,
  kChineseTaiwan,
};
static const unsigned kLanguages = 13;

/* The code's language; English for NULL or an unknown code. */
Language language_from_code(const char* code);
/* "en", "fr", ...; "en" for a value out of range. */
const char* language_code(Language language);
/* The language shown (English until set). */
void set_language(Language language);
Language language();

/* A generated catalog: `count` rows of `languages` texts each (0: kLanguages);
 * an empty text, or a language the catalog does not have, shows English. The
 * array tells how many: an application's tables from before a language was
 * added stay right with this SDK (read as wider ones, they ended it). */
struct Catalog {
  const char* const* rows;
  unsigned count;
  unsigned languages;
#if __cplusplus >= 201103L
  constexpr Catalog() : rows(nullptr), count(0), languages(0) {
  }
  template <size_t N>
  constexpr Catalog(const char* const (&table)[N], unsigned texts)
      : rows(table), count(texts), languages(texts ? static_cast<unsigned>(N / texts) : 0) {
  }
#endif
};

/* Text `id` in the language shown, or in `language`; "" for an unknown id. */
const char* text(const Catalog& catalog, unsigned id);
const char* text_in(const Catalog& catalog, unsigned id, Language language);

/* `format` with {1} and {2} replaced by `a` and `b` (NULL: nothing), cut to
 * fit `size` at a whole character. */
void textf(char* out, size_t size, const char* format, const char* a = NULL, const char* b = NULL);

/* Drops an incomplete UTF-8 sequence a cut left at the end of `s`. */
void utf8_trim_end(char* s);
/* The bytes of `s` (at most `max`) that fit in `columns` display columns,
 * cut at a whole character: one column for most characters, two for CJK and
 * full-width ones. */
size_t utf8_fit(const char* s, size_t max, size_t columns);
/* `s` copied into `out` (`size` bytes), cut at a whole character. */
void utf8_copy(char* out, size_t size, const char* s);

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_TEXT_HPP

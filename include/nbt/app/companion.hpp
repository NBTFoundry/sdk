// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_COMPANION_HPP
#define NBT_APP_COMPANION_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/companion_wire.h"

namespace nbt {
namespace app {

/* Capability `companion` (bridge 1.9): a page of a few widgets in the phone
 * app, and the driver's taps and choices back (NBT Manager's
 * docs/companion-bridge.md). The service has it when the application declares
 * one. Build the page from the main loop, publish it (written only when it
 * changed), and read the events: both are cheap. A native program has it with
 * any NBT Manager that grants it; a module or guest from NBT Manager 0.8.0's
 * runner on (bridge 1.11). */
class Companion {
 public:
  struct Event {
    char id[NBT_COMPANION_ID_MAX + 1];
    char value[NBT_COMPANION_VALUE_MAX + 1]; /* empty for a button, 0/1 for a toggle */
  };

  /* A row of a list: the key the phone sends back, the text it shows. */
  struct Row {
    const char* key;
    const char* text;
  };

  Companion();
  /* False when not granted (or, in a module or guest, under an older runner). */
  bool init();
  bool available() const { return open_; }

  /* A new page: widgets in order, then publish(). A widget that is invalid
   * (texts 1-120 bytes without tabs or control characters, ids 1-24 of
   * a-z 0-9 _ -) or does not fit (32 widgets, 4 KiB) is left out: false. */
  void begin();
  bool title(const char* text);
  bool text(const char* text);
  bool button(const char* id, const char* label);
  bool toggle(const char* id, const char* label, bool on);
  /* `value` among `choices` (1-12, each 1-24 bytes without commas). */
  bool choice(const char* id, const char* label, const char* value, const char* const* choices,
              size_t count);
  bool progress(const char* label, unsigned percent);
  /* A button that opens a web search for `query` in the phone's browser
   * (texts as above). The phone does it alone: no event comes back. A phone
   * app without it leaves it out. */
  bool search(const char* label, const char* query);
  /* A list of `total` rows the phone pages through (bridge 1.11; an older
   * phone app leaves it out). `rows` are rows `first`, `first` + 1, ...: as
   * many as fit in the page are written, at most NBT_COMPANION_ROWS_MAX.
   * Returns how many, or -1 for an invalid list (keys 1-24 bytes without
   * tabs, commas or control characters and not starting with '@'; texts as
   * above). A tap sends the row's key as the list's value; the phone asks for
   * another window with window() events. */
  int list(const char* id, const char* label, unsigned total, unsigned first, const Row* rows,
           size_t count);
  /* Writes the page when it differs from the last one; false on an error. */
  bool publish();

  /* The phone's next event, oldest first; false when there is none. */
  bool next(Event* out);
  /* Whether `event` asks list `event.id` for the rows from *first on. */
  static bool window(const Event& event, unsigned* first);

 private:
  bool add(const char* line, size_t length);

  bool open_;
  char page_[NBT_COMPANION_PAGE_MAX];
  size_t used_;
  unsigned widgets_;
  char shown_[NBT_COMPANION_PAGE_MAX];
  size_t shownLength_;
  bool published_;
  uint64_t sequence_;
  uint64_t lastEvent_;
};

}  // namespace app
}  // namespace nbt

#endif

// SPDX-License-Identifier: MPL-2.0
#include "nbt/ui/phone.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nbt/ui/kit_text.hpp"

namespace nbt {
namespace ui {
namespace {

typedef char Text[NBT_COMPANION_TEXT_MAX + 1];

/* `s` as a phone text: cut at a whole character, control characters (a
 * dialog's line breaks) as spaces. False when nothing is left. */
bool fit(Text out, const char* s) {
  utf8_copy(out, sizeof(Text), s ? s : "");
  size_t n = 0;
  for (char* p = out; *p; ++p) {
    if (static_cast<unsigned char>(*p) < 0x20) *p = ' ';
    if (*p != ' ') n = static_cast<size_t>(p - out) + 1;
  }
  out[n] = 0;
  return n > 0;
}

void text(app::Companion& c, const char* s) {
  Text t;
  if (fit(t, s)) (void)c.text(t);
}

void bar(app::Companion& c, const char* label, int percent) {
  Text t;
  if (percent < 0 || !fit(t, label)) return;
  (void)c.progress(t, percent > 100 ? 100u : static_cast<unsigned>(percent));
}

void button(app::Companion& c, const char* id, const char* label) {
  Text t;
  if (fit(t, label)) (void)c.button(id, t);
}

/* An item's text, " · " and its value. */
void row_text(Text out, const Item& item) {
  Text v;
  if (item.value && fit(v, item.value)) {
    char both[2 * sizeof(Text)];
    snprintf(both, sizeof(both), "%s \xc2\xb7 %s", item.text ? item.text : "", v);
    (void)fit(out, both);
  } else {
    (void)fit(out, item.text);
  }
}

bool choice_value(const char* s) {
  const size_t n = s ? strlen(s) : 0;
  return n > 0 && n <= NBT_COMPANION_VALUE_MAX && !strchr(s, ',');
}

void tabs(app::Companion& c, const Header& h) {
  bool as_choice = h.tab < h.tab_count;
  for (size_t i = 0; i < h.tab_count; ++i) as_choice = as_choice && choice_value(h.tabs[i]);
  if (as_choice && c.choice("tab", h.tabs[h.tab], h.tabs[h.tab], h.tabs, h.tab_count)) return;
  for (size_t i = 0; i < h.tab_count; ++i) {
    char id[8];
    snprintf(id, sizeof(id), "t%u", static_cast<unsigned>(i));
    button(c, id, h.tabs[i]);
  }
}

void items(app::Companion& c, const Items& list, unsigned* first) {
  const size_t n = list.count();
  Text t;
  Item item;
  if (n <= kPhoneButtons) {
    for (size_t i = 0; i < n; ++i) {
      memset(&item, 0, sizeof(item));
      list.get(i, item);
      row_text(t, item);
      char id[8];
      snprintf(id, sizeof(id), "i%u", static_cast<unsigned>(i));
      if (t[0]) (void)c.button(id, t);
    }
    return;
  }
  if (*first >= n) *first = 0;
  static const size_t kRows = 20;  // a window: the page's 4 KiB holds them
  char keys[kRows][12];
  Text texts[kRows];
  app::Companion::Row rows[kRows];
  size_t count = 0;
  for (size_t i = *first; i < n && count < kRows; ++i, ++count) {
    memset(&item, 0, sizeof(item));
    list.get(i, item);
    row_text(texts[count], item);
    if (!texts[count][0]) snprintf(texts[count], sizeof(Text), "%u", static_cast<unsigned>(i + 1));
    snprintf(keys[count], sizeof(keys[count]), "%u", static_cast<unsigned>(i));
    rows[count].key = keys[count];
    rows[count].text = texts[count];
  }
  Text label;
  (void)fit(label, kit::word(kit::K_LIST));
  (void)c.list("items", label, static_cast<unsigned>(n), *first, rows, count);
}

void dialog(app::Companion& c, const Page& p, const Dialog& d) {
  Text t;
  if (fit(t, d.title) || fit(t, p.title)) (void)c.title(t);
  text(c, d.text);
  bar(c, d.title && d.title[0] ? d.title : p.title, d.progress);
  for (size_t i = 0; i < d.item_count && i < kDialogItems; ++i) {
    char id[8];
    snprintf(id, sizeof(id), "a%u", static_cast<unsigned>(i));
    button(c, id, d.items[i]);
  }
  if (!d.item_count && d.progress < 0 && !d.spinner) button(c, "close", kit::word(kit::K_CLOSE));
}

/* The number after `prefix` in `id`, or -1. */
long index_of(const char* id, char prefix) {
  if (id[0] != prefix || id[1] < '0' || id[1] > '9') return -1;
  char* end = NULL;
  const long v = strtol(id + 1, &end, 10);
  return *end ? -1 : v;
}

}  // namespace

bool PhonePage::show(const Page& p, bool back) {
  app::Companion& c = companion_;
  if (!c.available()) return false;
  c.begin();
  if (p.dialog) {
    dialog(c, p, *p.dialog);
  } else {
    Text t;
    if (fit(t, p.title)) {
      if (p.busy) {
        char busy[sizeof(Text) + 4];
        snprintf(busy, sizeof(busy), "%s\xe2\x80\xa6", t);
        (void)fit(t, busy);
      }
      (void)c.title(t);
    }
    text(c, p.status);
    for (size_t i = 0; i < p.line_count && i < kPageLines; ++i) text(c, p.lines[i]);
    text(c, p.aside);
    text(c, p.code);
    bar(c, p.line_count ? p.lines[0] : p.title, p.progress);
    if (p.step_label) bar(c, p.step_label, p.step_progress);
    if (p.items) items(c, *p.items, &first_);
    if (p.header.tab_count) tabs(c, p.header);
    if (p.header.gear) button(c, "gear", kit::word(kit::K_SETTINGS));
  }
  text(c, p.toast);
  if (back) button(c, "back", kit::word(kit::K_BACK));
  return c.publish();
}

bool PhonePage::next(Page& p, Action* out) {
  app::Companion::Event e;
  if (!companion_.next(&e)) return false;
  Action& a = *out;
  a.kind = Action::kNone;
  a.index = 0;
  a.event.key = kNavNone;
  a.event.x = a.event.y = 0;
  unsigned first = 0;
  const size_t n = p.item_count();
  long i;
  if (strcmp(e.id, "back") == 0) {
    a.kind = p.dialog ? Action::kDismiss : Action::kBack;
  } else if (p.dialog) {
    Dialog& d = *p.dialog;
    if (strcmp(e.id, "close") == 0) {
      a.kind = Action::kDismiss;
    } else if ((i = index_of(e.id, 'a')) >= 0 && static_cast<size_t>(i) < d.item_count) {
      d.focus = static_cast<size_t>(i);
      a.kind = Action::kAnswer;
      a.index = d.focus;
    }
  } else if (app::Companion::window(e, &first)) {
    if (strcmp(e.id, "items") == 0) first_ = first;
  } else if (strcmp(e.id, "items") == 0) {
    char* end = NULL;
    const unsigned long v = strtoul(e.value, &end, 10);
    if (e.value[0] && !*end && v < n) {
      p.focus = static_cast<size_t>(v);
      a.kind = Action::kChoose;
      a.index = p.focus;
    }
  } else if ((i = index_of(e.id, 'i')) >= 0 && static_cast<size_t>(i) < n) {
    p.focus = static_cast<size_t>(i);
    a.kind = Action::kChoose;
    a.index = p.focus;
  } else if (strcmp(e.id, "gear") == 0 && p.header.gear) {
    a.kind = Action::kGear;
  } else if (strcmp(e.id, "tab") == 0) {
    for (size_t t = 0; t < p.header.tab_count; ++t) {
      if (p.header.tabs[t] && strcmp(p.header.tabs[t], e.value) == 0) {
        a.kind = Action::kTab;
        a.index = t;
      }
    }
  } else if ((i = index_of(e.id, 't')) >= 0 && static_cast<size_t>(i) < p.header.tab_count) {
    a.kind = Action::kTab;
    a.index = static_cast<size_t>(i);
  }
  return true;
}

}  // namespace ui
}  // namespace nbt

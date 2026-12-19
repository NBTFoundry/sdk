// SPDX-License-Identifier: MPL-2.0
/* What one screen shows, in NBT Manager's look (docs/ui.md, "Pages"): a
 * title, a few lines, a progress bar or a wait, a list of rows or a grid of
 * tiles with one focused, and over it all a dialog, a notice or a badge. The
 * application fills a Page from its state each frame and a PageRenderer
 * (nbt/ui/renderer.hpp) draws it, redrawing only what changed. No LVGL. */
#ifndef NBT_UI_PAGE_HPP
#define NBT_UI_PAGE_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "nbt/ui/text.hpp"

namespace nbt {
namespace ui {

static const size_t kPageLines = 6;
static const size_t kDialogItems = 4;
static const size_t kHeaderTabs = 4;
/* Bytes of a text the kit keeps itself (ItemList): translated texts are
 * longer than English ones, and a Chinese or Japanese character takes three. */
static const size_t kTextMax = 128;

enum ItemStyle {
  kItemEntry,   // something to open or start
  kItemAction,  // something done at once: in the action colour, its own cursor
};

enum ItemFlag {
  kItemActive = 1 << 0,  // running (an application): a green body
  kItemPicked = 1 << 1,  // being moved: an orange body
  kItemWarn = 1 << 2,    // the value in the warning colour
  kItemSmall = 1 << 3,   // the text in the smaller font (a sentence)
  kItemNav = 1 << 4,     // opens another screen: a disclosure chevron at the right
  kItemOk = 1 << 5,      // the value in the healthy/active green colour
};

/* A row of a list or a tile of a grid. A tile shows `icon` (an
 * lv_image_dsc_t, ARGB8888, best at 48 pixels times the density: any size
 * is centred in that square) or the text's first letter, and the text under
 * it; a row shows the text, `detail` at the page's detail column and `value`
 * at its right end. */
struct Item {
  const char* text;
  const char* detail;
  const char* value;
  const void* icon;
  uint8_t style;  // ItemStyle
  uint8_t flags;  // ItemFlag bits
};

/* A page's items, as many as the application has (only the rows in sight
 * are drawn): its own list behind this interface, or an ItemList. */
class Items {
 public:
  virtual size_t count() const = 0;
  /* Item `index` < count(); its texts stay valid until the next call. */
  virtual void get(size_t index, Item& item) const = 0;

 protected:
  ~Items() {}
};

/* A short list kept in place, its texts copied (a menu, a choice). Not a
 * global: a member or a local. */
template <size_t N>
class ItemList : public Items {
 public:
  ItemList() : count_(0) {}
  void clear() { count_ = 0; }
  /* False when full. */
  bool add(const char* text, uint8_t style = kItemEntry, const char* value = NULL,
           uint8_t flags = 0, const void* icon = NULL) {
    if (count_ == N) return false;
    Row& r = rows_[count_++];
    utf8_copy(r.text, sizeof(r.text), text);
    utf8_copy(r.value, sizeof(r.value), value);
    r.detail[0] = 0;
    r.style = style;
    r.flags = flags;
    r.icon = icon;
    return true;
  }
  void set_detail(size_t i, const char* detail) {
    if (i < count_) utf8_copy(rows_[i].detail, sizeof(rows_[i].detail), detail);
  }
  size_t count() const { return count_; }
  void get(size_t index, Item& item) const {
    const Row& r = rows_[index];
    item.text = r.text;
    item.detail = r.detail[0] ? r.detail : NULL;
    item.value = r.value[0] ? r.value : NULL;
    item.icon = r.icon;
    item.style = r.style;
    item.flags = r.flags;
  }

 private:
  struct Row {
    char text[kTextMax + 1], detail[kTextMax + 1], value[kTextMax + 1];
    const void* icon;
    uint8_t style, flags;
  };
  Row rows_[N];
  size_t count_;
};

struct Art;  // nbt/ui/art.hpp

/* A box over the page, the page dimmed under it: a question with its
 * answers, a message, a wait (a bar, or a spinner while nothing tells how
 * far it is). `art` is a picture left of its title and text (a failure, a
 * success): it plays from when the dialog comes. */
struct Dialog {
  const char* title;
  const char* text;
  int lines;     // lines the text may wrap onto; 1 (the default): cut with dots
  int progress;  // a bar 0-100; -1 none
  bool spinner;  // a wait without a bar: a turning arc beside the title
  int spin_angle;
  const char* items[kDialogItems];
  size_t item_count;
  size_t focus;
  const Art* art;  // NULL (the default): none

  Dialog()
      : title(""), text(""), lines(1), progress(-1), spinner(false), spin_angle(0),
        item_count(0), focus(0), art(NULL) {
    memset(items, 0, sizeof(items));
  }
};

/* How a phone reaches the car: drawn at the title row's right end as a phone
 * and Wi-Fi's arcs or USB's trident; muted and slashed when none does. */
enum Link { kLinkHidden, kLinkNone, kLinkWifi, kLinkUsb };

/* The title row's right end: tabs (one is current; focused, the next one
 * lights) and a gear (the application's settings). Each is one focus slot
 * after the items: the gear first, then the tabs. Right of them, the phone's
 * link (no focus slot). */
struct Header {
  const char* tabs[kHeaderTabs];
  size_t tab_count;
  size_t tab;
  bool gear;
  Link link;

  Header() : tab_count(0), tab(0), gear(false), link(kLinkHidden) { memset(tabs, 0, sizeof(tabs)); }
};

enum ListKind {
  kListRows,  // rows under each other, a scroll bar when they do not fit
  kListGrid,  // tiles with a picture, two rows in sight
};

enum Backdrop {
  kBackdropPage,  // the theme's page: its colours, header strip and decoration
  kBackdropDim,   // over the application's own picture: dimmed, no decoration
  kBackdropNone,  // over it as it is: only the dialog, notice and badge
};

struct DrawContext;  // nbt/ui/renderer.hpp

/* Drawn where the list would be, by the application, with the kit's pieces
 * (nbt/ui/draw.hpp): a card, a gauge. `key` digests what it shows: when it
 * changes, the page is drawn again. */
struct Custom {
  /* Returns 0, or -1 when LVGL could not create an object. */
  int (*draw)(void* context, const DrawContext& where);
  /* The focus slot at (x, y), or -1. May be NULL. */
  int (*hit)(void* context, int x, int y);
  void* context;
  uint32_t key;
};

class QrCode;  // nbt/ui/qr.hpp

struct Page {
  const char* title;
  const char* status;  // muted, at the title row's right end
  bool busy;           // "..." after the title
  const char* lines[kPageLines];
  size_t line_count;
  const char* aside;  // muted, right of the first line; the lines then in the foreground
  const char* code;   // large digits, a cell each (a pairing code)
  int progress;       // a bar under the lines, 0-100; -1 none
  const char* step_label;  // a second bar under it, named: the step under way
  int step_progress;
  bool spinner;    // a wait: the lines centred in the title's font, a moving mark under them
  int spin_angle;  // no longer read: the mark moves by itself
  /* A moving picture (nbt/ui/art.hpp): on a wait in place of its mark (a
   * success: centred under the lines); else where the list would be
   * (art::kEmpty for a list without items), or in the room left under a few
   * rows (a pairing). Not shown without room, with a grid's tiles or a
   * `custom`. */
  const Art* art;
  /* A wait's still picture, centred over its lines (an application's icon
   * while it starts): an image as an Item's `icon`; NULL: none. */
  const void* picture;
  const Items* items;
  size_t focus;  // an item, or a header slot after them (Header)
  ListKind list;
  int32_t detail_x;    // where an item's detail starts, from its text (density 1 pixels)
  unsigned name_tick;  // a grid: how far the focused tile's long name scrolled (animate())
  Header header;
  Dialog* dialog;  // its focus moves with the input (nav.hpp)
  const char* toast;  // a notice near the bottom, over everything
  const char* badge;  // a small box at the top right (frame rate)
  const char* hint;   // a muted line at the page's bottom
  Backdrop backdrop;
  const Custom* custom;
  const QrCode* qr;  // drawn at the right in a frame, the page's text left of it
  int theme;         // a Theme; -1 (the default): the one shown (theme())
  /* The focused item is held down and acts once held this long (ms): a line
   * fills along its cursor meanwhile. 0 (the default): not held. */
  unsigned hold_ms;
  bool hold_warn;  // tint the hold line as a destructive/stop action
  int countdown;   // a thin bar under the lines that drains: 0-100 of the time left; -1 none
  /* How deep in the menus the page is: one deeper than the page before comes
   * in from the right, one less deep from the left (nbt/ui/motion.hpp); the
   * same depth (0, the default, everywhere): at once. */
  int depth;

  Page()
      : title(""), status(NULL), busy(false), line_count(0), aside(NULL), code(NULL),
        progress(-1), step_label(NULL), step_progress(0), spinner(false), spin_angle(0),
        art(NULL), picture(NULL), items(NULL), focus(0), list(kListRows), detail_x(150), name_tick(0), dialog(NULL),
        toast(NULL), badge(NULL), hint(NULL), backdrop(kBackdropPage), custom(NULL), qr(NULL),
        theme(-1), hold_ms(0), hold_warn(false), countdown(-1), depth(0) {
    memset(lines, 0, sizeof(lines));
  }
  /* Appends a line; false when kPageLines are there. */
  bool add_line(const char* line) {
    if (line_count == kPageLines) return false;
    lines[line_count++] = line;
    return true;
  }
  size_t item_count() const { return items ? items->count() : 0; }
  /* Focus slots: the items, the gear, the tabs. */
  size_t slots() const { return item_count() + (header.gear ? 1 : 0) + (header.tab_count ? 1 : 0); }
  /* The gear's and the tabs' slots; slots() when absent. */
  size_t gear_slot() const { return header.gear ? item_count() : slots(); }
  size_t tabs_slot() const { return header.tab_count ? slots() - 1 : slots(); }
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_PAGE_HPP

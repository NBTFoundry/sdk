// SPDX-License-Identifier: MPL-2.0
/* The UI kit's unit tests: texts, the page's digests (an unchanged page is
 * not drawn again, a focus move redraws its rows only), only the rows in
 * sight made, touches, the moves of every input, what a window's observer
 * sees, the focus order, the QR code, the page on the phone, a window
 * showing an application's own screen between pages, and its wait. */
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/lifecycle.hpp"
#include "nbt/app/video.hpp"
#include "nbt/ui/art.hpp"
#include "nbt/ui/draw.hpp"
#include "nbt/ui/kit_text.hpp"
#include "nbt/ui/motion.hpp"
#include "nbt/ui/nav.hpp"
#include "nbt/ui/phone.hpp"
#include "nbt/ui/picture.hpp"
#include "nbt/ui/qr.hpp"
#include "nbt/ui/renderer.hpp"
#include "nbt/ui/surface.hpp"
#include "nbt/ui/window.hpp"

using namespace nbt::ui;

namespace {

int g_suites = 0;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

/* The first y where a touch at x hits `kind` `index`; -1 when none. */
int find_y(const PageRenderer& r, int x, int height, Hit::Kind kind, size_t index) {
  for (int y = 0; y < height; ++y) {
    const Hit hit = r.hit(x, y);
    if (hit.kind == kind && hit.index == index) return y;
  }
  return -1;
}

struct TestFrame : Frame {
  TestFrame(size_t w, size_t h) {
    width = w;
    height = h;
    stride = w * 4;
    pixels = static_cast<unsigned char*>(calloc(stride, h));
  }
  ~TestFrame() { free(pixels); }
};

class Many : public Items {
 public:
  explicit Many(size_t n) : n_(n), reads_(0) {}
  size_t count() const { return n_; }
  void get(size_t i, Item& item) const {
    ++reads_;
    snprintf(text_, sizeof(text_), "Item %u", static_cast<unsigned>(i));
    memset(&item, 0, sizeof(item));
    item.text = text_;
  }
  size_t reads() const { return reads_; }

 private:
  size_t n_;
  mutable size_t reads_;
  mutable char text_[32];
};

/* Whether each of `f`'s text fonts has every character of `s`. */
bool drawn(const char* s, const Fonts& f) {
  const lv_font_t* const all[] = {f.line, f.item, f.title};
  while (*s) {
    const unsigned char lead = static_cast<unsigned char>(*s++);
    uint32_t c = lead < 0x80 ? lead : lead < 0xe0 ? lead & 0x1fu : lead & 0x0fu;  // up to three bytes
    while ((static_cast<unsigned char>(*s) & 0xc0) == 0x80) c = c << 6 | (static_cast<unsigned char>(*s++) & 0x3fu);
    for (size_t n = 0; n < 3; ++n) {
      lv_font_glyph_dsc_t g;
      if (!lv_font_get_glyph_dsc(all[n], &g, c, 0) || g.is_placeholder) return false;
    }
  }
  return true;
}

void test_text() {
  CHECK(language_from_code("fr") == kFrench);
  CHECK(language_from_code("xx") == kEnglish);
  CHECK(language_from_code(NULL) == kEnglish);
  CHECK(!strcmp(language_code(kJapanese), "ja"));
  CHECK(language_from_code("zh-TW") == kChineseTaiwan && language_from_code("zh") == kChinese);
  CHECK(!strcmp(language_code(kChineseTaiwan), "zh-TW") && kLanguages == kChineseTaiwan + 1u);
  // A catalog made without a language shows English in it.
  static const char* const rows[kLanguages] = {"Hello", "Bonjour", "Hallo", "Ciao", "Hola", "z", "j", "Ahoj"};
  const Catalog older = {rows, 1};
  CHECK(!strcmp(text_in(older, 0, kCzech), "Ahoj") && !strcmp(text_in(older, 0, kRussian), "Hello"));
  // Tables made by an SDK with fewer languages (0.25: seven) keep their own width.
  static const char* const narrow[] = {"Hello", "Bonjour", "Hallo", "Ciao", "Hola", "z", "j",
                                       "Bye",   "Salut",   "",      "Addio", "Adios", "z2", "j2"};
  const Catalog seven = {narrow, 2u};
  CHECK(!strcmp(text_in(seven, 1, kFrench), "Salut") && !strcmp(text_in(seven, 1, kJapanese), "j2"));
  CHECK(!strcmp(text_in(seven, 1, kGerman), "Bye") && !strcmp(text_in(seven, 1, kCzech), "Bye"));
  CHECK(!strcmp(text_in(seven, 0, kChineseTaiwan), "Hello") && !strcmp(text_in(seven, 2, kFrench), ""));
  // Every language has the kit's words, and a font that draws them.
  for (unsigned l = 0; l < kLanguages; ++l) {
    const Language language = static_cast<Language>(l);
    CHECK(l == kEnglish || strcmp(text_in(kit::kTexts, kit::K_SETTINGS, language), "Settings"));
    for (unsigned id = 0; id < kit::kTexts.count; ++id) {
      const char* t = text_in(kit::kTexts, id, language);
      CHECK(drawn(t, fonts(language, 1)) && drawn(t, fonts(language, 2)));
    }
  }
  // An application's set from before Korean: the kit's own font draws the kit's words.
  nbt_ui_font_set before = nbt_ui_fonts;
  for (unsigned i = 0; i < 6; ++i) before.fonts[3][i] = before.fonts[4][i] = NULL;
  before.fonts[0][0] = &lv_font_montserrat_48;
  use_fonts(&before);
  CHECK(fonts(kKorean, 1).line == nbt_ui_fonts.fonts[3][0] && fonts(kKorean, 2).title == nbt_ui_fonts.fonts[3][5]);
  CHECK(fonts(kRussian, 1).line == &lv_font_montserrat_48);
  use_fonts(NULL);
  set_language(kFrench);
  CHECK(!strcmp(kit::word(kit::K_CANCEL), "Annuler"));
  set_language(kEnglish);
  CHECK(!strcmp(kit::word(kit::K_CANCEL), "Cancel"));
  char out[32];
  textf(out, sizeof(out), "{1} of {2}", "3", "7");
  CHECK(!strcmp(out, "3 of 7"));
  textf(out, 6, "{1}", "日本語");  // three bytes each: one whole character fits
  CHECK(!strcmp(out, "日"));
  CHECK(utf8_fit("日本語", 9, 4) == 6);  // two columns each
  ItemList<2> list;
  CHECK(list.add("One", kItemEntry, "1"));
  CHECK(list.add("Two"));
  CHECK(!list.add("Three"));
  Item item;
  list.get(0, item);
  CHECK(!strcmp(item.text, "One") && !strcmp(item.value, "1") && !item.detail);
  ++g_suites;
}

void test_theme() {
  CHECK(theme_from_code("mini") == kThemeMini);
  CHECK(theme_from_code("pink") == kThemeBmw);
  CHECK(theme_from_code("sport") == kThemeSport);
  CHECK(!strcmp(theme_code(kThemeSport), "sport"));
  CHECK(!strcmp(theme_name(kThemeSport), "Sport"));
  CHECK(palette(kThemeSport).look == kLookFlat);
  CHECK(palette(kThemeSport).radius > 0 && palette(kThemeSport).edge > 0);
  CHECK(palette(kThemeSport).highlight != palette(kThemeSport).highlight_fade);
  CHECK(palette(kThemeSport).background != palette(kThemeSport).deep);
  CHECK(!strcmp(theme_name(kThemeSupra), "Supra"));
  int choice = 7;
  CHECK(theme_setting_parse("auto", &choice) && choice == kThemeAuto);
  CHECK(theme_setting_parse("supra", &choice) && choice == kThemeSupra);
  CHECK(!theme_setting_parse("Supra", &choice));
  CHECK(!strcmp(theme_setting_code(kThemeAuto), "auto"));
  // A MINI keeps BMW as its manufacturer: the logo comes first.
  const char mini[] = "[General]\r\nManufacturer=BMW\r\nOEMIcon=/x/mini_logo.png\r\n[Other]\nOEMIconLabel=Toyota\n";
  Theme t = kThemeBmw;
  CHECK(theme_from_car_config(mini, sizeof(mini) - 1, &t) && t == kThemeMini);
  const char supra[] = "[General]\nOEMIconLabel=TOYOTA\nManufacturer=BMW\n";
  CHECK(theme_from_car_config(supra, sizeof(supra) - 1, &t) && t == kThemeSupra);
  const char none[] = "[General]\nManufacturer=Audi\n";
  CHECK(!theme_from_car_config(none, sizeof(none) - 1, &t));
  CHECK(theme_effective(kThemeAuto, kThemeMini) == kThemeMini);
  CHECK(theme_effective(kThemeSupra, kThemeMini) == kThemeSupra);
  CHECK(theme_effective(kThemeAuto, -1) == kThemeBmw);
  CHECK(theme_setting_parse("sport", &choice) && choice == kThemeSport);
  CHECK(!strcmp(theme_setting_code(choice), "sport"));
  CHECK(theme_effective(kThemeSport, kThemeMini) == kThemeSport);
  CHECK(theme_effective(kThemeAuto, kThemeSport) == kThemeBmw);
  ++g_suites;
}

void test_redraw() {
  set_language(kEnglish);
  TestFrame frame(1440, 540);
  PageRenderer r;
  ItemList<8> menu;
  for (int i = 0; i < 6; ++i) {
    char name[16];
    snprintf(name, sizeof(name), "Row %d", i);
    menu.add(name);
  }
  Page p;
  p.title = "Test";
  p.items = &menu;
  Area changed;
  CHECK(r.render(p, frame, &changed));
  CHECK(changed.width == 1440 && changed.height == 540);  // all of it, the first time
  const uint32_t first = frame.digest();
  // The same page: nothing drawn.
  CHECK(r.render(p, frame, &changed));
  CHECK(changed.empty());
  CHECK(frame.digest() == first);
  // The focus one row down: those two rows only.
  p.focus = 1;
  CHECK(r.render(p, frame, &changed));
  CHECK(!changed.empty());
  CHECK(changed.height <= static_cast<size_t>(3 * r.row_height()));
  CHECK(changed.y > 60);  // below the title
  // Back: the first picture again, pixel for pixel.
  p.focus = 0;
  CHECK(r.render(p, frame, &changed));
  CHECK(frame.digest() == first);
  // A dialog's answer: within the dialog.
  Dialog d;
  d.title = "Quit?";
  d.items[0] = "Yes";
  d.items[1] = "No";
  d.item_count = 2;
  p.dialog = &d;
  CHECK(r.render(p, frame, &changed));
  CHECK(changed.width == 1440);  // a dialog dims everything
  d.focus = 1;
  CHECK(r.render(p, frame, &changed));
  CHECK(!changed.empty() && changed.width < 1000 && changed.height < 360);  // with its frame
  // Its bar filling: the bar only.
  d.progress = 10;
  CHECK(r.render(p, frame, &changed));
  d.progress = 60;
  CHECK(r.render(p, frame, &changed));
  CHECK(!changed.empty() && changed.width < 900 && changed.height < 40);
  d.progress = -1;
  CHECK(r.render(p, frame, &changed));
  // The status text: the title row only.
  p.dialog = NULL;
  CHECK(r.render(p, frame, &changed));
  p.status = "12:00";
  CHECK(r.render(p, frame, &changed));  // a status appears: the layout changed
  p.status = "12:01";
  CHECK(r.render(p, frame, &changed));
  CHECK(!changed.empty() && changed.y < 60 && changed.height < 80);
  // The phone's link: the title row only, each way it shows; hidden again, no icon left.
  const uint32_t no_link = frame.digest();
  const Link links[] = {kLinkNone, kLinkWifi, kLinkUsb};
  uint32_t drawn[3];
  for (size_t i = 0; i < 3; ++i) {
    p.header.link = links[i];
    CHECK(r.render(p, frame, &changed));
    CHECK(!changed.empty() && changed.y < 60 && changed.height < 80);
    drawn[i] = frame.digest();
    CHECK(drawn[i] != no_link && (!i || drawn[i] != drawn[i - 1]));
  }
  CHECK(r.render(p, frame, &changed) && changed.empty());
  p.header.link = kLinkHidden;
  CHECK(r.render(p, frame, &changed) && frame.digest() == no_link);
  // Another theme: all of it.
  p.theme = kThemeMini;
  CHECK(r.render(p, frame, &changed));
  CHECK(changed.width == 1440 && changed.height == 540);
  ++g_suites;
}

/* The page at rest: what a renderer that never moved anything draws. */
uint32_t at_rest(const Page& p, size_t width, size_t height) {
  TestFrame frame(width, height);
  PageRenderer r;
  CHECK(r.render(p, frame, NULL));
  return frame.digest();
}

// Sport's focus mark stays on the tile edge and inside its redraw rectangle.
void test_sport_grid_geometry() {
  set_language(kEnglish);
  set_motion(false);
  ItemList<6> items;
  for (int i = 0; i < 6; ++i) items.add("App");
  const size_t widths[] = {800, 1280, 1440};
  const size_t heights[] = {480, 480, 540};
  for (size_t i = 0; i < 3; ++i) {
    TestFrame frame(widths[i], heights[i]);
    Page p;
    p.title = "Grid";
    p.items = &items;
    p.list = kListGrid;
    p.theme = kThemeSport;
    p.focus = 0;
    PageRenderer r;
    CHECK(r.render(p, frame, NULL));
    const int top = find_y(r, 100, static_cast<int>(frame.height), Hit::kSlot, 0);
    CHECK(top > 0);
    int bottom = top;
    while (r.hit(100, bottom).kind == Hit::kSlot && r.hit(100, bottom).index == 0) ++bottom;
    const int y = (top + bottom) / 2;
    int left = 0;
    while (left < 100 && r.hit(left, y).kind != Hit::kSlot) ++left;
    CHECK(left < 100 && r.hit(left, y).index == 0);
    int right = left;
    while (r.hit(right, y).kind == Hit::kSlot && r.hit(right, y).index == 0) ++right;
    int next = right;
    while (next < static_cast<int>(frame.width) && r.hit(next, y).kind != Hit::kSlot) ++next;
    CHECK(next < static_cast<int>(frame.width) && r.hit(next, y).index == 1);
    CHECK(next - right == draw::px(8));
    uint32_t pixel = 0;
    memcpy(&pixel, frame.pixels + y * frame.stride + (left + 1) * 4, 4);
    CHECK((pixel & 0xffffffu) == palette(kThemeSport).accent);
    // Moving the cursor must not leave the old mark behind.
    p.focus = 1;
    CHECK(r.render(p, frame, NULL));
    CHECK(frame.digest() == at_rest(p, widths[i], heights[i]));
  }
  set_motion(true);
  ++g_suites;
}

// A bar on a transparent surface (an overlay page, NBT Manager's volume bar)
// has its fill as on an opaque one: LVGL draws the gradient from RGB888.
void test_bar_on_alpha() {
  TestFrame frame(200, 20);
  Surface surface;
  bool rebound = false;
  CHECK(surface.bind(frame, true, &rebound));
  const Palette& c = palette(kThemeBmw);
  CHECK(draw::bar_to(c, surface.screen(), 0, 4, 200, 800) == 0);
  lv_obj_invalidate(surface.screen());
  surface.refresh(NULL);
  size_t accent = 0;
  for (size_t y = 0; y < frame.height; ++y) {
    for (size_t x = 0; x < frame.width; ++x) {
      uint32_t pixel;
      memcpy(&pixel, frame.pixels + y * frame.stride + x * 4, 4);
      accent += pixel == (0xff000000u | c.accent);
    }
  }
  CHECK(accent > 100);
  surface.release();
}

size_t count_color(const Frame& frame, uint32_t color) {
  size_t n = 0;
  for (size_t y = 0; y < frame.height; ++y) {
    for (size_t x = 0; x < frame.width; ++x) {
      uint32_t pixel;
      memcpy(&pixel, frame.pixels + y * frame.stride + x * 4, 4);
      n += (pixel & 0xffffffu) == color;
    }
  }
  return n;
}

// The kit's pictures: every frame reads at both densities, in the theme's two
// colours; a page's picture moves by itself, its own part only.
// A Custom with a picture or two playing by themselves.
struct Placed {
  const Art* first;
  const Art* second;
};
int placed_card(void* context, const DrawContext& where) {
  const Placed& placed = *static_cast<const Placed*>(context);
  if (placed.first && draw::play(where, *placed.first, where.left, where.top)) return -1;
  if (placed.second && draw::play(where, *placed.second, where.left + draw::px(200), where.top)) return -1;
  return 0;
}

void test_art() {
  set_language(kEnglish);
  const Art* all[] = {&art::kLoading, &art::kSuccess, &art::kFailure, &art::kEmpty,   &art::kPairing,
                      &art::kDownload, &art::kUnpack, &art::kInstall, &art::kCheck};
  for (int density = 1; density <= 2; ++density) {
    TestFrame frame(160, 160);
    Surface surface;
    bool rebound = false;
    CHECK(surface.bind(frame, false, &rebound));
    draw::set_density(density);
    const Palette c = draw::scaled(palette(kThemeMini));
    size_t ink = 0;
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
      const Art& a = *all[i];
      CHECK(a.frames > 1 && a.rest < a.frames && a.size * 2u <= 160);
      CHECK(draw::art_frame(a, 0) == 0 && draw::art_frame(a, 1000000) < a.frames);
      CHECK(draw::art_frame(a, 3600000) == (a.loop ? draw::art_frame(a, 0) : a.frames - 1u));
      size_t accent = 0;
      for (unsigned f = 0; f < a.frames; ++f) {
        lv_obj_clean(surface.screen());
        CHECK(draw::picture(c, surface.screen(), 0, 0, a, f) == 0);
        lv_obj_invalidate(surface.screen());
        surface.refresh(NULL);
        ink += count_color(frame, c.foreground);
        accent += count_color(frame, c.accent);
      }
      CHECK(accent > 50);  // the theme's accent, whatever the picture
    }
    CHECK(ink > 500);  // and its foreground (some pictures have theirs fainter)
    surface.release();
  }
  set_motion(true);
  TestFrame frame(1440, 540);
  PageRenderer r;
  Page p;
  p.title = "Wait";
  p.add_line("Starting");
  p.spinner = true;
  Area changed;
  uint64_t now = 3000;
  r.animate(p, now);
  CHECK(r.render(p, frame, &changed) && r.animating());
  CHECK(r.due_ms(now) > 0 && r.due_ms(now) <= 50);
  const uint32_t first = frame.digest();
  r.animate(p, now += 100);
  CHECK(r.render(p, frame, &changed) && frame.digest() != first);
  CHECK(!changed.empty() && changed.width <= 136 && changed.height <= 136);  // the mark alone
  p.spin_angle = 77;  // no longer drawn: nothing to do
  r.animate(p, now);
  CHECK(r.render(p, frame, &changed) && changed.empty());
  r.animate(p, now += 1200 - 100);  // once round
  CHECK(r.render(p, frame, &changed) && frame.digest() == first);
  // Shown once: it runs, then stays on its last frame and the page rests.
  p.art = &art::kSuccess;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  CHECK(frame.digest() != at_rest(p, 1440, 540));
  r.animate(p, now += 2000);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  // A list without items shows the picture given, and a short list has it
  // under its rows; a grid's tiles leave it no place.
  const uint32_t accent = draw::scaled(palette(theme())).accent;
  ItemList<4> few;
  Page e;
  e.title = "Files";
  e.items = &few;
  r.invalidate();
  r.animate(e, now += 16);
  CHECK(r.render(e, frame, &changed) && !r.animating());
  const size_t bare = count_color(frame, accent);
  e.art = &art::kEmpty;
  r.animate(e, now += 16);
  CHECK(r.render(e, frame, &changed) && r.animating());
  CHECK(count_color(frame, accent) > bare + 100);
  CHECK(changed.y > 60 && changed.height <= 160 && changed.width <= 160);
  few.add("One");
  e.focus = 0;
  r.animate(e, now += 16);
  CHECK(r.render(e, frame, &changed) && r.animating());
  CHECK(changed.y + changed.height > 300);  // lower: under the row
  e.list = kListGrid;
  r.animate(e, now += 16);
  CHECK(r.render(e, frame, &changed) && !r.animating());
  // A Custom's pictures (draw::play) play by themselves: each begins when it
  // is placed and only its own part is drawn again.
  Placed placed = {&art::kCheck, NULL};
  Custom card = {&placed_card, NULL, &placed, 1};
  Page c;
  c.title = "Install";
  c.custom = &card;
  r.invalidate();
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && r.animating());
  CHECK(r.due_ms(now) > 0 && r.due_ms(now) <= 50);
  const uint32_t begun = frame.digest();
  const uint32_t key = r.motion_key();
  r.animate(c, now += 400);
  CHECK(r.motion_key() != key);
  CHECK(r.render(c, frame, &changed) && frame.digest() != begun);
  CHECK(!changed.empty() && changed.width <= 2u * art::kCheck.size &&
        changed.height <= 2u * art::kCheck.size);
  // Another one in its place begins anew; shown once, it comes to rest while
  // one beside it goes on.
  placed.first = &art::kSuccess;
  card.key = 2;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && r.animating());
  const uint32_t started = frame.digest();
  r.animate(c, now += 3000);
  CHECK(r.render(c, frame, &changed) && !r.animating() && frame.digest() != started);
  CHECK(frame.digest() == at_rest(c, 1440, 540));
  placed.second = &art::kLoading;
  card.key = 3;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && r.animating());
  r.animate(c, now += 100);
  CHECK(r.render(c, frame, &changed) && !changed.empty());
  CHECK(changed.width <= 2u * art::kLoading.size && changed.x >= 400);  // the second alone
  // Gone for a frame and back, it plays again.
  placed.first = placed.second = NULL;
  card.key = 4;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && !r.animating());
  placed.first = &art::kSuccess;
  card.key = 2;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && r.animating() && frame.digest() == started);
  // Without motion it shows the picture's rest frame.
  set_motion(false);
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && !r.animating() && frame.digest() == at_rest(c, 1440, 540));
}

// What moves by itself: on its way while animate() says so, drawn part by
// part, and at the end the very picture of a page that never moved.
// A Custom with a bar that fills by itself.
int level_card(void* context, const DrawContext& where) {
  return draw::live_bar(where, where.left, where.top, draw::px(300), *static_cast<const int*>(context));
}

// A dialog's picture plays and its cursor slides between its answers; the
// header's current tab slides; a bar has its percentage at its end.
void test_dialog_motion() {
  set_language(kEnglish);
  set_motion(true);
  TestFrame frame(1440, 540);
  PageRenderer r;
  Area changed;
  uint64_t now = 50000;
  Dialog d;
  d.title = "Failed";
  d.text = "It could not be read.";
  d.items[0] = "Retry";
  d.items[1] = "Quit";
  d.item_count = 2;
  d.art = &art::kFailure;
  Page p;
  p.title = "Test";
  r.animate(p, now);
  CHECK(r.render(p, frame, &changed));
  p.dialog = &d;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 400);  // risen: its picture plays on
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 100);
  CHECK(r.render(p, frame, &changed) && !changed.empty());
  CHECK(changed.width <= 2u * art::kFailure.size && changed.height <= 2u * art::kFailure.size);
  r.animate(p, now += 3000);  // played once
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  d.focus = 1;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating() && r.due_ms(now) <= 16);
  r.animate(p, now += 48);
  CHECK(r.render(p, frame, &changed) && !changed.empty() && changed.width < 1000);
  CHECK(frame.digest() != at_rest(p, 1440, 540));  // between the two answers
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  // Another dialog has its cursor in place at once, and the picture from its start.
  Dialog other = d;
  other.title = "Again";
  other.focus = 0;
  p.dialog = &other;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 3000);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  p.dialog = NULL;
  p.header.tabs[0] = "Icons";
  p.header.tabs[1] = "List";
  p.header.tab_count = 2;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed));
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating());
  p.header.tab = 1;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 48);
  CHECK(r.render(p, frame, &changed) && !changed.empty() && changed.y < 60 && changed.height < 80);
  CHECK(frame.digest() != at_rest(p, 1440, 540));  // the box between the tabs
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  // A bar's percentage counts with it, at the bar's right end.
  Page b;
  b.title = "Copy";
  b.progress = 40;
  r.animate(b, now += 16);
  CHECK(r.render(b, frame, &changed));
  b.progress = 60;
  r.animate(b, now += 16);
  r.animate(b, now += 100);
  CHECK(r.render(b, frame, &changed) && r.animating() && !changed.empty());
  CHECK(changed.height > 2u * static_cast<unsigned>(draw::kBarHeight));  // higher than the bar
  CHECK(changed.x + changed.width > 1440 - 80);
  // At work, a band of light runs along it now and then; between two runs
  // it is the picture of a bar at rest. Full, it rests.
  now = (now / 2600 + 2) * 2600 + 1500;
  r.animate(b, now);
  CHECK(r.render(b, frame, &changed) && r.animating() && frame.digest() == at_rest(b, 1440, 540));
  CHECK(r.due_ms(now) > 33 && r.due_ms(now) <= 1100);
  r.animate(b, now += 1100 + 500);
  CHECK(r.render(b, frame, &changed) && !changed.empty() && r.due_ms(now) <= 33);
  CHECK(frame.digest() != at_rest(b, 1440, 540) && changed.height <= 40);
  b.progress = 100;
  r.animate(b, now += 16);
  r.animate(b, now += 600);
  CHECK(r.render(b, frame, &changed) && !r.animating() && frame.digest() == at_rest(b, 1440, 540));
  // A Custom's own bar (draw::live_bar) does the same by itself.
  int level = 30;
  Custom card = {&level_card, NULL, &level, 1};
  Page c;
  c.title = "Card";
  c.custom = &card;
  now = (now / 2600 + 2) * 2600 + 1500;
  r.animate(c, now);
  CHECK(r.render(c, frame, &changed) && r.animating() && frame.digest() == at_rest(c, 1440, 540));
  level = 80;
  card.key = 2;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed) && r.due_ms(now) <= 16);
  r.animate(c, now += 16);  // it sets off for the value the last frame gave
  r.animate(c, now += 100);
  CHECK(r.render(c, frame, &changed) && !changed.empty() && changed.height <= 16);  // the bar alone
  CHECK(frame.digest() != at_rest(c, 1440, 540));  // on its way to 80
  now = (now / 2600 + 2) * 2600 + 1500;
  r.animate(c, now);
  CHECK(r.render(c, frame, &changed) && frame.digest() == at_rest(c, 1440, 540));
  level = 100;
  card.key = 3;
  r.animate(c, now += 16);
  CHECK(r.render(c, frame, &changed));
  r.animate(c, now += 16);
  r.animate(c, now += 600);
  CHECK(r.render(c, frame, &changed) && !r.animating() && frame.digest() == at_rest(c, 1440, 540));
  set_motion(false);
}

// A page comes in from the side its depth says, a held item's line fills, a
// countdown drains: each on its way while animate() says so, then at rest.
void test_page_motion() {
  set_language(kEnglish);
  set_motion(true);
  TestFrame frame(1440, 540);
  PageRenderer r;
  ItemList<4> menu;
  menu.add("One", kItemEntry, NULL);
  menu.add("Two", kItemEntry, NULL);
  Page top;
  top.title = "Top";
  top.items = &menu;
  Page deep = top;
  deep.title = "Deep";
  deep.depth = 1;
  Area changed;
  uint64_t now = 9000;
  r.animate(top, now);
  CHECK(r.render(top, frame, &changed) && !r.animating());
  // One deeper: on its way in from the right, drawn whole; then as if shown at once.
  r.animate(deep, now += 16);
  CHECK(r.animating() && r.due_ms(now) > 0 && r.due_ms(now) <= 33);  // a step every 33 ms
  CHECK(r.render(deep, frame, &changed) && changed.width == 1440);
  CHECK(frame.digest() != at_rest(deep, 1440, 540));
  r.animate(deep, now += 400);
  CHECK(r.render(deep, frame, &changed) && !r.animating());
  CHECK(frame.digest() == at_rest(deep, 1440, 540));
  // Back: from the left, another picture on the way than the way in.
  r.animate(top, now += 16);
  CHECK(r.animating() && r.render(top, frame, &changed));
  CHECK(frame.digest() != at_rest(top, 1440, 540));
  r.animate(top, now += 400);
  CHECK(r.render(top, frame, &changed) && frame.digest() == at_rest(top, 1440, 540));
  // On its way only what is under the title is drawn again, at each step
  // (33 ms) and not between two; every frame is the one drawn whole.
  {
    TestFrame part(1440, 540), all(1440, 540);
    PageRenderer partly, wholly;
    uint64_t t = 20000;
    partly.animate(top, t);
    wholly.animate(top, t);
    CHECK(partly.render(top, part, &changed) && wholly.render(top, all, &changed));
    unsigned drawn = 0, whole = 0;
    for (int back = 0; back < 2; ++back) {
      Page& to = back ? top : deep;
      for (unsigned step = 0; step < 16; ++step, t += 16) {
        partly.animate(to, t);
        wholly.animate(to, t);
        wholly.invalidate();
        CHECK(partly.render(to, part, &changed) && wholly.render(to, all, NULL));
        CHECK(part.digest() == all.digest());
        if (changed.empty()) continue;
        ++drawn;
        if (changed.height == 540) ++whole;
        CHECK(changed.width == 1440 && (step == 0 || changed.height < 540));
      }
      CHECK(!partly.animating() && part.digest() == at_rest(to, 1440, 540));
    }
    CHECK(drawn == 10 && whole == 2);  // each way: whole, three steps, at rest
  }
  // A page that sets off while another is still on its way (a second press,
  // pages shown one after the other without a wait) is drawn whole too: its
  // title and all, at the very same moment as well.
  {
    Page deeper = deep;
    deeper.title = "Deeper";
    deeper.depth = 2;
    for (unsigned gap = 0; gap <= 16; gap += 16) {
      TestFrame part(1440, 540), all(1440, 540);
      PageRenderer partly, wholly;
      uint64_t t = 30000;
      partly.animate(top, t);
      wholly.animate(top, t);
      CHECK(partly.render(top, part, &changed) && wholly.render(top, all, &changed));
      Page* way[] = {&deep, &deeper, &deep};
      for (unsigned i = 0; i < 3; ++i) {
        t += i ? gap : 16;
        partly.animate(*way[i], t);
        wholly.animate(*way[i], t);
        wholly.invalidate();
        CHECK(partly.render(*way[i], part, &changed) && wholly.render(*way[i], all, NULL));
        CHECK(part.digest() == all.digest() && changed.width == 1440 && changed.height == 540);
      }
    }
  }
  // The same depth, or animations off: at once.
  Page other = top;
  other.title = "Other";
  r.animate(other, now += 16);
  CHECK(!r.animating() && r.render(other, frame, &changed));
  set_motion(false);
  r.animate(deep, now += 16);
  CHECK(!r.animating() && r.render(deep, frame, &changed));
  CHECK(frame.digest() == at_rest(deep, 1440, 540));
  set_motion(true);
  // Held: a line fills along the cursor, its row alone drawn again.
  const uint32_t unheld = frame.digest();
  deep.hold_ms = 1000;
  r.animate(deep, now += 16);
  const uint32_t started = r.motion_key();
  CHECK(r.due_ms(now) > 0 && r.due_ms(now) <= 33);
  r.animate(deep, now += 500);
  CHECK(r.motion_key() != started && r.render(deep, frame, &changed) && !changed.empty());
  CHECK(changed.height <= static_cast<size_t>(2 * r.row_height()));
  const uint32_t half = frame.digest();
  CHECK(half != unheld);
  r.animate(deep, now += 600);
  CHECK(r.render(deep, frame, &changed) && frame.digest() != half);
  deep.hold_ms = 0;  // let go: gone
  r.animate(deep, now += 16);
  CHECK(r.render(deep, frame, &changed) && frame.digest() == unheld);
  // A countdown shows at once what it starts with, then glides down to the next.
  deep.countdown = 100;
  r.animate(deep, now += 16);
  CHECK(r.render(deep, frame, &changed) && frame.digest() == at_rest(deep, 1440, 540));
  deep.countdown = 50;
  r.animate(deep, now += 16);
  CHECK(r.animating() && r.due_ms(now) > 0 && r.due_ms(now) <= 50);
  r.animate(deep, now += 500);
  CHECK(r.render(deep, frame, &changed) && !changed.empty() && changed.height < 20);
  CHECK(frame.digest() != at_rest(deep, 1440, 540));
  r.animate(deep, now += 2000);
  CHECK(r.render(deep, frame, &changed) && !r.animating());
  CHECK(frame.digest() == at_rest(deep, 1440, 540));
  // A grid draws its applications only: no tile where there is none.
  ItemList<8> six;
  for (int i = 0; i < 6; ++i) six.add("App", kItemEntry, NULL);
  Page grid;
  grid.title = "Grid";
  grid.items = &six;
  grid.list = kListGrid;
  PageRenderer g;
  CHECK(g.render(grid, frame, NULL));
  const int row = find_y(g, 100, 540, Hit::kSlot, 5);  // the second row's one tile
  CHECK(row > 0 && g.hit(1300, row + 20).kind != Hit::kSlot);
  const unsigned char* beside = frame.pixels + (row + 20) * frame.stride + 1300 * 4;
  const unsigned char* margin = frame.pixels + (row + 20) * frame.stride + 4 * 4;
  CHECK(!memcmp(beside, margin, 3));  // the backdrop, right of it
  // A code: a cell under the accent's line for each character, none for the
  // space between its groups.
  const uint32_t line = draw::scaled(palette(theme())).accent;
  Page code;
  code.title = "Pair";
  PageRenderer k;
  CHECK(k.render(code, frame, NULL));
  const size_t bare = count_color(frame, line);
  code.code = "12";
  CHECK(k.render(code, frame, NULL));
  const size_t two = count_color(frame, line) - bare;
  code.code = "123 456";
  CHECK(k.render(code, frame, NULL));
  CHECK(two > 0 && count_color(frame, line) - bare == 3 * two);
  ++g_suites;
}

void test_motion() {
  test_bar_on_alpha();
  test_art();
  test_dialog_motion();
  set_language(kEnglish);
  set_motion(true);
  TestFrame frame(1440, 540);
  PageRenderer r;
  ItemList<8> menu;
  for (int i = 0; i < 6; ++i) {
    char name[16];
    snprintf(name, sizeof(name), "Row %d", i);
    menu.add(name, kItemEntry, "1");
  }
  Page p;
  p.title = "Test";
  p.items = &menu;
  Area changed;
  uint64_t now = 5000;
  r.animate(p, now);
  CHECK(r.render(p, frame, &changed) && !r.animating());
  CHECK(frame.digest() == at_rest(p, 1440, 540));  // a first page: nothing on its way
  const uint32_t still = r.motion_key();
  // The cursor slides a row down: a few rows drawn per frame, then at rest.
  p.focus = 1;
  r.animate(p, now += 16);
  CHECK(r.animating() && r.due_ms(now) > 0 && r.due_ms(now) <= 33 && r.motion_key() != still);
  CHECK(r.render(p, frame, &changed));
  CHECK(!changed.empty() && changed.y > 60 &&
        changed.height <= static_cast<size_t>(3 * r.row_height()));
  const uint32_t rested = at_rest(p, 1440, 540);
  CHECK(frame.digest() != rested);
  r.animate(p, now += 48);
  CHECK(r.render(p, frame, &changed) && !changed.empty());
  CHECK(changed.height <= static_cast<size_t>(3 * r.row_height()));
  // Turned on before it arrived: on from where it is, no trace left behind.
  p.focus = 2;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating());
  CHECK(frame.digest() == at_rest(p, 1440, 540));
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && changed.empty());
  // Far (the last row): it appears there instead, and ends the same.
  p.focus = 5;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  // A grid: from tile to tile.
  p.list = kListGrid;
  p.focus = 0;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && !r.animating());  // another page: at once
  p.focus = 1;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating() && frame.digest() != at_rest(p, 1440, 540));
  CHECK(changed.width < 1440 && changed.y > 60);
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  p.list = kListRows;
  p.focus = 0;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed));
  // A bar fills on: its strip only; back or new, at once. Here between two
  // runs of its sheen (test_dialog_motion), where it is a bar at rest.
  now = (now / 2600 + 1) * 2600 + 1200;
  p.progress = 10;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  p.progress = 60;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.due_ms(now) <= 16);
  CHECK(!changed.empty() && changed.height < 40 && frame.digest() != at_rest(p, 1440, 540));
  r.animate(p, now += 600);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  p.progress = 20;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  p.progress = -1;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed));
  // A dialog rises into place; its answers are where it ends up from the start.
  Dialog d;
  d.title = "Quit?";
  d.items[0] = "Yes";
  d.item_count = 1;
  p.dialog = &d;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  CHECK(frame.digest() != at_rest(p, 1440, 540));
  const int answer = find_y(r, 720, 540, Hit::kDialogItem, 0);
  CHECK(answer > 0);
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && !changed.empty() && changed.width < 1000);
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  CHECK(find_y(r, 720, 540, Hit::kDialogItem, 0) == answer);
  p.dialog = NULL;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));
  // A notice comes, stays, and fades after the page dropped it.
  p.toast = "Saved";
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  CHECK(!changed.empty() && changed.width < 700 && changed.y > 270);
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  const uint32_t with_notice = frame.digest();
  p.toast = NULL;
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && r.animating());
  r.animate(p, now += 48);
  CHECK(r.render(p, frame, &changed) && r.animating() && !changed.empty());
  CHECK(frame.digest() != with_notice && frame.digest() != at_rest(p, 1440, 540));  // fading
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  // A busy title's dots run: the title row only, a few times a second.
  p.busy = true;
  now = 8400;  // the first dot
  r.animate(p, now);
  CHECK(r.render(p, frame, &changed));
  CHECK(r.due_ms(now) > 33 && r.due_ms(now) <= 400);
  const uint32_t one_dot = frame.digest();
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && !changed.empty() && changed.y < 60 && changed.height < 80);
  CHECK(frame.digest() != one_dot);
  r.animate(p, now += 400);
  CHECK(r.render(p, frame, &changed) && frame.digest() == at_rest(p, 1440, 540));  // all three
  p.busy = false;
  // Off: everything where it ends up, at once.
  set_motion(false);
  p.focus = 3;
  p.toast = "Saved";
  r.animate(p, now += 16);
  CHECK(r.render(p, frame, &changed) && !r.animating() && frame.digest() == at_rest(p, 1440, 540));
  set_motion(true);
  // Every pixel opaque on a page of its own: the car reads the fourth byte.
  for (size_t i = 3; i < frame.stride * frame.height; i += 4) CHECK(frame.pixels[i] == 0xff);
  ++g_suites;
}

// Over a picture (kBackdropNone): only what floats over it is shown.
void test_floating() {
  TestFrame frame(1280, 480);
  PageRenderer r;
  Page p;
  p.backdrop = kBackdropNone;
  Area areas[3];
  CHECK(r.render(p, frame, NULL));
  CHECK(r.floating(areas) == 0);
  p.toast = "State saved";
  p.badge = "60 fps";
  CHECK(r.render(p, frame, NULL));
  CHECK(r.floating(areas) == 2);
  // The notice near the bottom, the badge at the top right: neither the whole frame.
  CHECK(areas[0].y > 240 && areas[0].width < 1280 && areas[0].height < 200);
  CHECK(areas[1].y < 100 && areas[1].x >= 640 && areas[1].height < 100);
  // Outside them, nothing: transparent.
  const unsigned char* middle = frame.pixels + 200 * frame.stride + 100 * 4;
  CHECK(middle[3] == 0);
  p.toast = NULL;
  CHECK(r.render(p, frame, NULL));
  CHECK(r.floating(areas) == 1);
  ++g_suites;
}

void test_sight() {
  TestFrame frame(800, 480);
  PageRenderer r;
  Many many(100000);
  Page p;
  p.title = "Many";
  p.items = &many;
  p.focus = 99999;
  CHECK(r.render(p, frame, NULL));
  CHECK(r.rows_in_sight() > 5 && r.rows_in_sight() < 20);
  CHECK(many.reads() < 100);  // only the rows in sight are read
  lv_obj_t* screen = r.surface().screen();
  CHECK(screen && lv_obj_get_child_count(screen) < 200);
  // Scrolled to the end: the last row is in sight, the first not.
  CHECK(find_y(r, 200, 480, Hit::kSlot, 99999) > 0);
  CHECK(find_y(r, 200, 480, Hit::kSlot, 0) < 0);
  ++g_suites;
}

void test_hits() {
  TestFrame frame(1280, 480);
  PageRenderer r;
  ItemList<4> menu;
  menu.add("A");
  menu.add("B");
  Page p;
  p.items = &menu;
  p.header.tabs[0] = "Icons";
  p.header.tabs[1] = "List";
  p.header.tab_count = 2;
  p.header.gear = true;
  CHECK(r.render(p, frame, NULL));
  // The rows under each other, a row apart; the gear in the title row; the other tab.
  const int row0 = find_y(r, 300, 480, Hit::kSlot, 0), row1 = find_y(r, 300, 480, Hit::kSlot, 1);
  CHECK(row0 > 60 && row1 == row0 + r.row_height());
  Hit hit = r.hit(1280 - 40, 30);
  CHECK(hit.kind == Hit::kSlot && hit.index == p.gear_slot());
  // The phone's link at the right end, no slot: the gear moves left of it.
  p.header.link = kLinkUsb;
  CHECK(r.render(p, frame, NULL));
  CHECK(r.hit(1280 - 40, 30).kind == Hit::kNone);
  bool gear = false;
  for (int x = 1280 - 40; x > 1000 && !gear; x -= 4) {
    hit = r.hit(x, 30);
    gear = hit.kind == Hit::kSlot && hit.index == p.gear_slot();
  }
  CHECK(gear);
  p.header.link = kLinkHidden;
  CHECK(r.render(p, frame, NULL));
  bool tab = false;
  for (int x = 900; x < 1240 && !tab; x += 4) {
    hit = r.hit(x, 30);
    tab = hit.kind == Hit::kTab && hit.index == 1;
  }
  CHECK(tab);
  // Under a dialog only its answers, and beside it.
  Dialog d;
  d.title = "?";
  d.items[0] = "Yes";
  d.item_count = 1;
  p.dialog = &d;
  CHECK(r.render(p, frame, NULL));
  hit = r.hit(5, 470);
  CHECK(hit.kind == Hit::kDialogOutside);
  bool answer = false;
  for (int y = 100; y < 400 && !answer; y += 2) {
    hit = r.hit(640, y);
    answer = hit.kind == Hit::kDialogItem && hit.index == 0;
  }
  CHECK(answer);
  ++g_suites;
}

void test_nav_inputs() {
  Nav nav;
  NavEvent e;
  // The knob, its tilts, push and BACK (a tap on release; held long: quit).
  nbt_controller_wire_state state;
  memset(&state, 0, sizeof(state));
  nbt::controller::Event ev = {0, 0, 2};
  nav.controller(state, ev, 0);
  CHECK(nav.next(0, &e) && e.key == kNavNext);
  CHECK(nav.next(0, &e) && e.key == kNavNext);
  CHECK(!nav.next(0, &e));
  ev.rotation = 0;
  ev.pressed = NBT_CONTROLLER_PUSH | NBT_CONTROLLER_TILT_LEFT;
  nav.controller(state, ev, 0);
  CHECK(nav.next(0, &e) && e.key == kNavLeft);
  CHECK(nav.next(0, &e) && e.key == kNavSelect);
  ev.pressed = NBT_CONTROLLER_BACK;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 100);
  CHECK(!nav.next(150, &e));
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 200);
  CHECK(nav.next(200, &e) && e.key == kNavBack);
  // A firm press still goes back, including after the intermediate hold time.
  const uint64_t back_durations[] = {400, 600, 1399, 1400};
  for (size_t i = 0; i < sizeof(back_durations) / sizeof(back_durations[0]); ++i) {
    nav.reset();
    ev.pressed = NBT_CONTROLLER_BACK;
    ev.released = 0;
    state.keys = NBT_CONTROLLER_BACK;
    nav.controller(state, ev, 1000);
    for (uint64_t elapsed = 50; elapsed < back_durations[i]; elapsed += 50) {
      CHECK(!nav.next(1000 + elapsed, &e));
    }
    ev.pressed = 0;
    ev.released = NBT_CONTROLLER_BACK;
    state.keys = 0;
    const uint64_t released = 1000 + back_durations[i];
    nav.controller(state, ev, released);
    CHECK(nav.next(released, &e) && e.key == (i == 3 ? kNavQuit : kNavBack));
    CHECK(!nav.next(released, &e));
  }
  nav.reset();
  ev.pressed = NBT_CONTROLLER_BACK;
  ev.released = 0;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 1000);
  CHECK(nav.due_ms() > 0);
  CHECK(!nav.next(1500, &e));
  CHECK(nav.next(2500, &e) && e.key == kNavQuit);
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 2550);
  CHECK(!nav.next(2550, &e));
  // The loop stood still after the press (a file scan, a request that
  // blocks): the release read 1500 ms later goes back, it does not quit.
  nav.reset();
  ev.pressed = NBT_CONTROLLER_BACK;
  ev.released = 0;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 5000);
  CHECK(!nav.next(5000, &e));
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 6500);
  CHECK(nav.next(6500, &e) && e.key == kNavBack);
  CHECK(!nav.next(6500, &e));
  // The same when it stood still later in the press, and when what it then
  // reads still has BACK down before the release (a turn of the knob).
  nav.reset();
  ev.pressed = NBT_CONTROLLER_BACK;
  ev.released = 0;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 5000);
  for (uint64_t at = 5050; at <= 5500; at += 50) CHECK(!nav.next(at, &e));
  ev.pressed = 0;
  ev.rotation = 1;
  nav.controller(state, ev, 7000);
  ev.rotation = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 7000);
  CHECK(nav.next(7000, &e) && e.key == kNavNext);
  CHECK(nav.next(7000, &e) && e.key == kNavBack);
  CHECK(!nav.next(7000, &e));
  // Held through a stall and still down after it: a long hold, it quits.
  nav.reset();
  ev.pressed = NBT_CONTROLLER_BACK;
  ev.released = 0;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 5000);
  CHECK(nav.next(6500, &e) && e.key == kNavQuit);
  // Watched all along (a look every 50 ms) and let go after 1500 ms: it
  // quit at the threshold, and the release adds nothing.
  nav.reset();
  nav.controller(state, ev, 5000);
  bool quit = false;
  for (uint64_t at = 5050; at <= 6450; at += 50) {
    if (nav.next(at, &e)) {
      CHECK(e.key == kNavQuit && at == 6400 && !quit);
      quit = true;
    }
  }
  CHECK(quit);
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 6500);
  CHECK(!nav.next(6500, &e));
  // A finger: a tap, a swipe to the right, a drag up two rows.
  nav.reset();
  nav.configure_touch(50, 20, 300, 1000);
  nbt::touch::Event t = {nbt::touch::Down, 100, 200};
  nav.touch(t, 0);
  t.phase = nbt::touch::Up;
  t.x = 105;
  nav.touch(t, 100);
  CHECK(nav.next(100, &e) && e.key == kNavTap && e.x == 100 && e.y == 200);
  t.phase = nbt::touch::Down;
  t.x = 100;
  nav.touch(t, 200);
  t.phase = nbt::touch::Up;
  nav.touch(t, 1400);
  CHECK(nav.next(1400, &e) && e.key == kNavHold);
  t.phase = nbt::touch::Down;
  nav.touch(t, 0);
  t.phase = nbt::touch::Move;
  t.x = 450;
  nav.touch(t, 50);
  CHECK(nav.next(50, &e) && e.key == kNavBack);
  t.phase = nbt::touch::Up;
  nav.touch(t, 60);
  CHECK(!nav.next(60, &e));
  t.phase = nbt::touch::Down;
  t.x = 100;
  t.y = 300;
  nav.touch(t, 0);
  t.phase = nbt::touch::Move;
  t.y = 195;
  nav.touch(t, 50);
  CHECK(nav.next(50, &e) && e.key == kNavNext);
  CHECK(nav.next(50, &e) && e.key == kNavNext);
  CHECK(!nav.next(50, &e));
  t.phase = nbt::touch::Up;
  nav.touch(t, 60);
  CHECK(!nav.next(60, &e));  // a drag is no tap
  // The desktop's keys.
  nav.host_key(nbt::app::kHostKeyReturn, true, 0);
  nav.host_key(nbt::app::kHostKeyReturn, false, 0);
  nav.host_key(nbt::app::kHostKeyEscape, true, 0);
  CHECK(nav.next(0, &e) && e.key == kNavSelect);
  CHECK(nav.next(0, &e) && e.key == kNavQuit);
  // A pad: south held at the start counts only once released.
  nbt_gamepad_wire_state pad;
  memset(&pad, 0, sizeof(pad));
  pad.connected = 1;
  pad.buttons = NBT_GAMEPAD_SOUTH;
  nav.gamepad(pad, 0);
  CHECK(!nav.next(0, &e));
  pad.buttons = 0;
  nav.gamepad(pad, 10);
  pad.buttons = NBT_GAMEPAD_SOUTH | NBT_GAMEPAD_DOWN;
  nav.gamepad(pad, 20);
  CHECK(nav.next(20, &e) && e.key == kNavDown);
  CHECK(nav.next(20, &e) && e.key == kNavSelect);
  CHECK(nav.due_ms() > 0);                         // the direction repeats
  CHECK(nav.next(600, &e) && e.key == kNavDown);  // after 400 ms
  ++g_suites;
}

// What a window's observer sees: each input as it came, the moves as before.
struct Seen : InputObserver {
  Seen() : touches(0), turns(0), pads(0), x(0) {}
  void on_touch(const nbt::touch::Event& event) {
    ++touches;
    x = event.x;
  }
  void on_controller(const nbt_controller_wire_state&, const nbt::controller::Event& event) {
    turns += event.rotation;
  }
  void on_gamepad(const nbt_gamepad_wire_state&) { ++pads; }
  int touches, turns, pads, x;
};

void test_drop() {
  // A game had the input: its moves go, a pad's held button counts once
  // released, and BACK held for its menu still quits when held long.
  Nav nav;
  NavEvent e;
  nbt_gamepad_wire_state pad;
  memset(&pad, 0, sizeof(pad));
  pad.connected = 1;
  nav.gamepad(pad, 0);
  pad.buttons = NBT_GAMEPAD_SOUTH;
  nav.gamepad(pad, 10);
  nbt_controller_wire_state state;
  memset(&state, 0, sizeof(state));
  nbt::controller::Event ev = {NBT_CONTROLLER_BACK, 0, 0};
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 100);
  nav.drop();
  CHECK(!nav.next(200, &e));
  pad.buttons = NBT_GAMEPAD_SOUTH;
  nav.gamepad(pad, 300);
  CHECK(!nav.next(300, &e));
  pad.buttons = 0;
  nav.gamepad(pad, 400);
  pad.buttons = NBT_GAMEPAD_SOUTH;
  nav.gamepad(pad, 500);
  CHECK(nav.next(500, &e) && e.key == kNavSelect);
  CHECK(nav.next(1600, &e) && e.key == kNavQuit);

  nav.reset();
  nav.controller(state, ev, 2000);
  nav.drop();  // the BACK press opened the pause menu
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 2900);
  CHECK(!nav.next(2900, &e));  // release leaves the menu open
  ev.pressed = NBT_CONTROLLER_BACK;
  ev.released = 0;
  state.keys = NBT_CONTROLLER_BACK;
  nav.controller(state, ev, 3000);
  ev.pressed = 0;
  ev.released = NBT_CONTROLLER_BACK;
  state.keys = 0;
  nav.controller(state, ev, 3900);
  CHECK(nav.next(3900, &e) && e.key == kNavBack);
  ++g_suites;
}

void test_back_link_lost() {
  // The manager's link to the controller goes while BACK is held: its keys
  // read as up. Nobody let go: it neither goes back nor quits.
  static const uint64_t kLost[] = {1200, 2410};  // held short, held long
  for (size_t i = 0; i < 2; ++i) {
    Nav nav;
    NavEvent e;
    nbt_controller_wire_state state;
    memset(&state, 0, sizeof(state));
    const nbt::controller::Event press = {NBT_CONTROLLER_BACK, 0, 0};
    const nbt::controller::Event release = {0, NBT_CONTROLLER_BACK, 0};
    state.connected = 1;
    state.keys = NBT_CONTROLLER_BACK;
    nav.controller(state, press, 1000);
    for (uint64_t now = 1000; now < kLost[i]; now += 90) CHECK(!nav.next(now, &e));
    state.connected = 0;
    state.keys = 0;
    nav.controller(state, release, kLost[i]);
    CHECK(!nav.next(kLost[i], &e));
    CHECK(!nav.next(9000, &e) && !nav.due_ms());
    // Back again: the next press counts, let go or held long.
    state.connected = 1;
    state.keys = NBT_CONTROLLER_BACK;
    nav.controller(state, press, 10000);
    state.keys = 0;
    nav.controller(state, release, 10100);
    CHECK(nav.next(10100, &e) && e.key == kNavBack);
    state.keys = NBT_CONTROLLER_BACK;
    nav.controller(state, press, 11000);
    CHECK(nav.next(12500, &e) && e.key == kNavQuit);
    state.keys = 0;
    nav.controller(state, release, 12600);
    CHECK(!nav.next(12600, &e));
  }
  ++g_suites;
}

void test_observer() {
  Window window;
  Seen seen;
  window.observe(&seen);
  nbt_controller_wire_state state;
  memset(&state, 0, sizeof(state));
  const nbt::controller::Event turn = {0, 0, 1};
  window.on_controller(state, turn);
  const nbt::touch::Event down = {nbt::touch::Down, 40, 50};
  window.on_touch(down);
  nbt_gamepad_wire_state pad;
  memset(&pad, 0, sizeof(pad));
  window.on_gamepad(pad);
  CHECK(seen.turns == 1 && seen.touches == 1 && seen.x == 40 && seen.pads == 1);
  NavEvent e;
  CHECK(window.next(0, &e) && e.key == kNavNext);
  window.observe(NULL);
  window.on_controller(state, turn);
  CHECK(seen.turns == 1 && window.next(0, &e) && e.key == kNavNext);
  ++g_suites;
}

/* Sends pad `pad`'s state on `fd`. */
void send_pad(int fd, unsigned pad, uint32_t sequence, uint32_t buttons) {
  nbt_gamepad_wire_state s;
  memset(&s, 0, sizeof(s));
  s.pad = static_cast<uint8_t>(pad);
  s.sequence = sequence;
  s.connected = 1;
  s.buttons = buttons;
  uint8_t bytes[NBT_GAMEPAD_WIRE_SIZE];
  CHECK(nbt_gamepad_wire_encode(&s, bytes, sizeof(bytes)) == NBT_GAMEPAD_WIRE_SIZE);
  CHECK(write(fd, bytes, sizeof(bytes)) == static_cast<ssize_t>(sizeof(bytes)));
}

struct MergedNav {
  nbt::gamepad::Pads* pads;
  Nav* nav;
  uint64_t now;
};

void merged_nav(void* context, const nbt_gamepad_wire_state&) {
  MergedNav* m = static_cast<MergedNav*>(context);
  m->nav->gamepad(m->pads->merged(), m->now);
}

void test_two_pads() {
  // Either pad moves the menus, as the window feeds them: one press each,
  // never a press and release from the other pad's states in between.
  int fds[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
  nbt::gamepad::Pads pads;
  Nav nav;
  NavEvent e;
  MergedNav m = {&pads, &nav, 0};
  send_pad(fds[0], 0, 1, 0);
  send_pad(fds[0], 1, 1, 0);
  pads.poll(fds[1], 0, &merged_nav, &m);
  CHECK(!nav.next(0, &e));
  m.now = 10;
  send_pad(fds[0], 0, 2, NBT_GAMEPAD_SOUTH);
  send_pad(fds[0], 1, 2, 0);
  send_pad(fds[0], 1, 3, 0);
  pads.poll(fds[1], 10, &merged_nav, &m);
  CHECK(nav.next(10, &e) && e.key == kNavSelect);
  CHECK(!nav.next(10, &e));
  m.now = 20;
  send_pad(fds[0], 1, 4, NBT_GAMEPAD_DOWN);  // the second pad moves too
  send_pad(fds[0], 0, 3, NBT_GAMEPAD_SOUTH);
  pads.poll(fds[1], 20, &merged_nav, &m);
  CHECK(nav.next(20, &e) && e.key == kNavDown);
  CHECK(!nav.next(20, &e));  // south still held on the first: no second select
  close(fds[0]);
  close(fds[1]);
  ++g_suites;
}

void test_focus() {
  ItemList<12> tiles;
  for (int i = 0; i < 7; ++i) tiles.add("T");
  Page p;
  p.items = &tiles;
  p.header.tab_count = 2;
  p.header.tabs[0] = "Icons";
  p.header.tabs[1] = "List";
  p.header.gear = true;
  // The knob: items, the tabs, the gear, round.
  p.focus = 6;
  CHECK(move_focus(p, kNavNext, 5) && p.focus == p.tabs_slot());
  CHECK(move_focus(p, kNavNext, 5) && p.focus == p.gear_slot());
  CHECK(move_focus(p, kNavNext, 5) && p.focus == 0);
  CHECK(move_focus(p, kNavPrev, 5) && p.focus == p.gear_slot());
  CHECK(move_focus(p, kNavLeft, 5) && p.focus == p.tabs_slot());
  CHECK(move_focus(p, kNavRight, 5) && p.focus == p.gear_slot());
  // A grid of 7: five columns.
  p.list = kListGrid;
  CHECK(grid_columns(7) == 5);
  p.focus = 1;
  CHECK(move_focus(p, kNavDown, 2) && p.focus == 6);
  CHECK(move_focus(p, kNavUp, 2) && p.focus == 1);
  CHECK(move_focus(p, kNavUp, 2) && p.focus == p.tabs_slot());
  CHECK(move_focus(p, kNavDown, 2) && p.focus == 0);
  CHECK(!move_focus(p, kNavLeft, 2));
  p.focus = 4;
  CHECK(!move_focus(p, kNavRight, 2));  // the row's end
  CHECK(move_focus(p, kNavDown, 2) && p.focus == 6);  // the shorter last row's last tile
  // A list: a page at a time.
  Many many(50);
  Page l;
  l.items = &many;
  CHECK(move_focus(l, kNavPageDown, 8) && l.focus == 7);
  CHECK(move_focus(l, kNavPageUp, 8) && l.focus == 0);
  CHECK(move_focus(l, kNavPrev, 8) && l.focus == 49);
  CHECK(!move_focus(l, kNavLeft, 8));
  // A dialog takes the moves.
  Dialog d;
  d.item_count = 2;
  l.dialog = &d;
  CHECK(move_focus(l, kNavNext, 8) && d.focus == 1 && l.focus == 49);
  CHECK(!move_focus(l, kNavNext, 8));
  ++g_suites;
}

void test_actions() {
  TestFrame frame(1280, 480);
  PageRenderer r;
  ItemList<4> menu;
  menu.add("A");
  menu.add("B");
  Page p;
  p.items = &menu;
  p.header.tabs[0] = "Icons";
  p.header.tabs[1] = "List";
  p.header.tab_count = 2;
  CHECK(r.render(p, frame, NULL));
  NavEvent e = {kNavSelect, 0, 0};
  Action a = handle(p, e, r);
  CHECK(a.kind == Action::kChoose && a.index == 0);
  e.key = kNavNext;
  a = handle(p, e, r);
  CHECK(a.kind == Action::kNone && p.focus == 1);
  e.key = kNavLeft;
  CHECK(handle(p, e, r).kind == Action::kOther);
  p.focus = p.tabs_slot();
  e.key = kNavSelect;
  a = handle(p, e, r);
  CHECK(a.kind == Action::kTab && a.index == 1);
  e.key = kNavBack;
  CHECK(handle(p, e, r).kind == Action::kBack);
  // A tap on a row: the focus there, chosen.
  p.focus = 0;
  CHECK(r.render(p, frame, NULL));
  e.key = kNavTap;
  e.x = 300;
  e.y = find_y(r, 300, 480, Hit::kSlot, 1) + 4;
  a = handle(p, e, r);
  CHECK(a.kind == Action::kChoose && a.index == 1 && p.focus == 1);
  // A dialog: its answer, or BACK dismisses it.
  Dialog d;
  d.items[0] = "Yes";
  d.items[1] = "No";
  d.item_count = 2;
  p.dialog = &d;
  CHECK(r.render(p, frame, NULL));
  e.key = kNavNext;
  CHECK(handle(p, e, r).kind == Action::kNone && d.focus == 1);
  e.key = kNavSelect;
  a = handle(p, e, r);
  CHECK(a.kind == Action::kAnswer && a.index == 1);
  e.key = kNavBack;
  CHECK(handle(p, e, r).kind == Action::kDismiss);
  e.key = kNavTap;
  e.x = 2;
  e.y = 2;
  CHECK(handle(p, e, r).kind == Action::kDismiss);
  ++g_suites;
}

void test_qr() {
  QrCode qr;
  CHECK(qr.encode("HELLO"));
  CHECK(qr.size() == 21);  // version 1
  const uint32_t key = qr.key();
  CHECK(qr.encode("HELLO") && qr.key() == key);
  CHECK(qr.encode("HELLo") && qr.key() != key);
  char long_text[300];
  memset(long_text, 'a', sizeof(long_text) - 1);
  long_text[sizeof(long_text) - 1] = 0;
  CHECK(!qr.encode(long_text));
  CHECK(qr.encode("nbtmanager://pair?wifi=NBT-4F2A&code=482913"));
  TestFrame frame(400, 400);
  const size_t side = qr.size() + 2 * kQrQuiet;
  CHECK(qr.render(frame, 0, 0, 400 / side));
  CHECK(!qr.render(frame, 10, 0, 400 / side + 1));
  // The finder's corner is dark, the quiet zone light.
  const size_t scale = 400 / side;
  CHECK(frame.pixels[(kQrQuiet * scale) * frame.stride + kQrQuiet * scale * 4] == 0);
  CHECK(frame.pixels[0] == 0xff);
  // On a Page, the QR card stays strictly below the header rule.
  TestFrame wide(1440, 540);
  Page page;
  page.title = "Pair a phone";
  page.qr = &qr;
  PageRenderer r;
  CHECK(r.render(page, wide, NULL));
  const int32_t header_bottom = draw::px(10) + lv_font_get_line_height(fonts(language(), draw::density()).title) + draw::px(2);
  const uint32_t accent = palette(kThemeBmw).accent;
  bool accent_in_header = false;
  for (int32_t y = 0; y < header_bottom; ++y) {
    for (int32_t x = 900; x < 1440; ++x) {
      uint32_t p = 0;
      memcpy(&p, wide.pixels + static_cast<size_t>(y) * wide.stride + static_cast<size_t>(x) * 4, 4);
      if ((p & 0xffffffu) == accent) accent_in_header = true;
    }
  }
  CHECK(!accent_in_header);
  // Busy dots draw immediately after a short title, not at the far right edge.
  Page busy_page;
  busy_page.title = "Go";
  busy_page.busy = true;
  CHECK(r.render(busy_page, wide, NULL));
  const uint32_t muted = palette(kThemeBmw).muted;
  bool dot_near_title = false, dot_far_right = false;
  for (int32_t y = 0; y < header_bottom; ++y) {
    for (int32_t x = 80; x < 1440; ++x) {
      uint32_t p = 0;
      memcpy(&p, wide.pixels + static_cast<size_t>(y) * wide.stride + static_cast<size_t>(x) * 4, 4);
      if ((p & 0xffffffu) == muted) {
        if (x < 300) dot_near_title = true;
        if (x > 1200) dot_far_right = true;
      }
    }
  }
  CHECK(dot_near_title && !dot_far_right);
  // Density 2 at 800x480; 1 below.
  CHECK(draw::density_for(800, 480) == 2 && draw::density_for(720, 270) == 1 &&
        draw::density_for(640, 240) == 1);
  // kItemNav draws a chevron on both focused and unfocused nav rows; plain rows do not.
  ItemList<4> nav_items;
  nav_items.add("Submenu", kItemEntry, NULL, kItemNav);
  nav_items.add("Submenu 2", kItemEntry, NULL, kItemNav);
  nav_items.add("Plain", kItemEntry, NULL, 0);
  Page nav_page;
  nav_page.title = "Settings";
  nav_page.items = &nav_items;
  PageRenderer nr;
  CHECK(nr.render(nav_page, wide, NULL));
  const int r0 = find_y(nr, 200, 540, Hit::kSlot, 0);
  const int r1 = find_y(nr, 200, 540, Hit::kSlot, 1);
  const int r2 = find_y(nr, 200, 540, Hit::kSlot, 2);
  CHECK(r0 > 0 && r1 > r0 && r2 > r1);
  auto has_right_ink = [&](int y0, uint32_t col) {
    for (int y = y0; y < y0 + nr.row_height(); ++y) {
      for (int x = 1360; x < 1420; ++x) {
        uint32_t p = 0;
        memcpy(&p, wide.pixels + static_cast<size_t>(y) * wide.stride + static_cast<size_t>(x) * 4, 4);
        if ((p & 0xffffffu) == col) return true;
      }
    }
    return false;
  };
  CHECK(has_right_ink(r0, palette(kThemeBmw).foreground));
  CHECK(has_right_ink(r1, palette(kThemeBmw).muted));
  CHECK(!has_right_ink(r2, palette(kThemeBmw).muted) &&
        !has_right_ink(r2, palette(kThemeBmw).foreground));
  // Small-count grid (1 tile) caps width and height instead of filling the canvas.
  ItemList<2> one;
  one.add("Only", kItemEntry, NULL);
  Page small_grid;
  small_grid.title = "Apps";
  small_grid.items = &one;
  small_grid.list = kListGrid;
  CHECK(nr.render(small_grid, wide, NULL));
  CHECK(nr.hit(10, 260).kind != Hit::kSlot && nr.hit(1430, 260).kind != Hit::kSlot);
  CHECK(nr.hit(720, 260).kind == Hit::kSlot && nr.hit(720, 260).index == 0);
  // kItemPicked in grid glides smoothly instead of jumping instantaneously.
  set_motion(true);
  ItemList<4> pair;
  pair.add("First", kItemEntry, NULL, kItemPicked);
  pair.add("Second", kItemEntry, NULL);
  Page picked_page;
  picked_page.title = "Move";
  picked_page.items = &pair;
  picked_page.list = kListGrid;
  PageRenderer mr;
  mr.animate(picked_page, 1000);
  CHECK(mr.render(picked_page, wide, NULL));
  pair.clear();
  pair.add("First", kItemEntry, NULL);
  pair.add("Second", kItemEntry, NULL, kItemPicked);
  picked_page.focus = 1;
  mr.animate(picked_page, 1016);
  CHECK(mr.animating() && mr.render(picked_page, wide, NULL));
  set_motion(false);
  ++g_suites;
}

/* A long list for the phone: 30 numbered rows. */
struct Thirty : Items {
  mutable char text[16];
  size_t count() const { return 30; }
  void get(size_t index, Item& item) const {
    snprintf(text, sizeof(text), "Game %u", static_cast<unsigned>(index + 1));
    item.text = text;
  }
};

/* The page on the phone (nbt/ui/phone.hpp): its widgets, a dialog alone,
 * the phone's taps as Actions. */
void test_phone() {
  char dir[] = "/tmp/nbt-ui-phone-XXXXXX", page_path[96], events_path[96], got[4097];
  CHECK(mkdtemp(dir) != NULL);
  snprintf(page_path, sizeof(page_path), "%s/page", dir);
  snprintf(events_path, sizeof(events_path), "%s/events", dir);
  const int fd = open(page_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0 && dup2(fd, 11) == 11 && close(fd) == 0);
  setenv("NBT_COMPANION_FD", "11", 1);
  setenv("NBT_COMPANION_EVENTS", events_path, 1);
  nbt::app::Companion c;
  CHECK(c.init());
  PhonePage phone(c);
  set_language(kEnglish);

  ItemList<3> menu;
  menu.add("Play");
  menu.add("Volume", kItemEntry, "80%");
  menu.add("");
  Page p;
  p.title = "Arcade";
  p.busy = true;
  p.add_line("Two\nlines");
  p.items = &menu;
  p.header.gear = true;
  p.header.tabs[0] = "Games";
  p.header.tabs[1] = "Saves";
  p.header.tab_count = 2;
  p.header.tab = 1;
  p.hint = "Push to choose";
  CHECK(phone.show(p, true));
  memset(got, 0, sizeof(got));
  CHECK(pread(11, got, sizeof(got) - 1, 0) > 0);
  CHECK(!strcmp(got,
                "1\ntitle\tArcade\xe2\x80\xa6\ntext\tTwo lines\nbutton\ti0\tPlay\n"
                "button\ti1\tVolume \xc2\xb7 80%\nchoice\ttab\tSaves\tSaves\tGames,Saves\n"
                "button\tgear\tSettings\nbutton\tback\tBack\n"));

  // The phone's taps: item, tab, gear, back; an unknown id or index is kNone.
  const int ev = open(events_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  const char lines[] = "1\ti1\t\n2\ttab\tGames\n3\tgear\t\n4\tback\t\n5\ti9\t\n6\tnope\t\n";
  CHECK(ev >= 0 && write(ev, lines, strlen(lines)) == static_cast<ssize_t>(strlen(lines)) &&
        close(ev) == 0);
  Action a;
  CHECK(phone.next(p, &a) && a.kind == Action::kChoose && a.index == 1 && p.focus == 1);
  CHECK(phone.next(p, &a) && a.kind == Action::kTab && a.index == 0);
  CHECK(phone.next(p, &a) && a.kind == Action::kGear);
  CHECK(phone.next(p, &a) && a.kind == Action::kBack);
  CHECK(phone.next(p, &a) && a.kind == Action::kNone);
  CHECK(phone.next(p, &a) && a.kind == Action::kNone);
  CHECK(!phone.next(p, &a));

  // A dialog alone: its texts and answers; an answer moves its focus.
  Dialog d;
  d.title = "Quit?";
  d.text = "Unsaved progress";
  d.items[0] = "Yes";
  d.items[1] = "No";
  d.item_count = 2;
  p.dialog = &d;
  CHECK(phone.show(p));
  memset(got, 0, sizeof(got));
  CHECK(pread(11, got, sizeof(got) - 1, 0) > 0);
  CHECK(!strcmp(got, "2\ntitle\tQuit?\ntext\tUnsaved progress\nbutton\ta0\tYes\nbutton\ta1\tNo\n"));
  const char answer[] = "7\ta1\t\n";
  const int ev2 = open(events_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(ev2 >= 0 && write(ev2, answer, strlen(answer)) == static_cast<ssize_t>(strlen(answer)) &&
        close(ev2) == 0);
  CHECK(phone.next(p, &a) && a.kind == Action::kAnswer && a.index == 1 && d.focus == 1);

  // Beyond kPhoneButtons: a list, paged by the phone; a row's key chooses it.
  Thirty thirty;
  Page l;
  l.title = "Games";
  l.items = &thirty;
  CHECK(phone.show(l));
  memset(got, 0, sizeof(got));
  CHECK(pread(11, got, sizeof(got) - 1, 0) > 0 && strstr(got, "list\titems\tList\t30\t0\t0\tGame 1\t"));
  const char more[] = "8\titems\t@20\n9\titems\t25\n";
  const int ev3 = open(events_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(ev3 >= 0 && write(ev3, more, strlen(more)) == static_cast<ssize_t>(strlen(more)) &&
        close(ev3) == 0);
  CHECK(phone.next(l, &a) && a.kind == Action::kNone);
  CHECK(phone.show(l));
  memset(got, 0, sizeof(got));
  CHECK(pread(11, got, sizeof(got) - 1, 0) > 0 && strstr(got, "\t30\t20\t20\tGame 21\t") &&
        strstr(got, "\t29\tGame 30\n"));
  CHECK(phone.next(l, &a) && a.kind == Action::kChoose && a.index == 25 && l.focus == 25);

  close(11);
  unlink(page_path);
  unlink(events_path);
  rmdir(dir);
  unsetenv("NBT_COMPANION_FD");
  unsetenv("NBT_COMPANION_EVENTS");
  ++g_suites;
}

}  // namespace

/* An application's own screen on a Surface (live gauges) between pages:
 * shown through the window, then the page drawn whole again. */
void test_window_surface() {
  set_language(kEnglish);
  unsetenv("NBT_LAUNCH");
  setenv("NBT_LAUNCH", "check", 1);  // no window: the frame only
  nbt::app::Lifecycle lifecycle;
  CHECK(lifecycle.init(0, NULL) == 0);
  Window window;
  const WindowConfig config = {"test", 640, 240, false, NULL, 0};
  CHECK(window.open(lifecycle, config));
  CHECK(!window.has_window() && window.width() == 640 && window.height() == 240);
  Page p;
  p.title = "Page";
  CHECK(!window.show(p, 0));  // drawn, not shown: no window
  const uint32_t page = window.frame().digest();
  Surface own;
  bool rebound = false;
  CHECK(own.bind(window.frame(), false, &rebound) && rebound);
  lv_obj_t* screen = own.screen();
  lv_obj_set_style_bg_color(screen, lv_color_hex(0x204080), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  lv_obj_invalidate(screen);
  CHECK(!window.show(own));
  const uint32_t mine = window.frame().digest();
  CHECK(mine != page);
  const Area* areas = NULL;
  CHECK(own.areas(&areas) == 1 && areas[0].width == 640 && areas[0].height == 240);
  // Nothing invalidated: nothing drawn, the pixels stay.
  CHECK(!window.show(own) && window.frame().digest() == mine);
  CHECK(own.areas(&areas) == 0);
  // Two values far apart: two small areas, not the frame they span.
  lv_obj_t* left = lv_obj_create(screen);
  lv_obj_t* right = lv_obj_create(screen);
  lv_obj_set_pos(left, 10, 10);
  lv_obj_set_pos(right, 560, 180);
  lv_obj_set_size(left, 40, 30);
  lv_obj_set_size(right, 40, 30);
  CHECK(!window.show(own));
  CHECK(own.areas(&areas) == 2 && areas[0].width * areas[0].height + areas[1].width * areas[1].height < 640 * 40);
  lv_obj_delete(left);
  lv_obj_delete(right);
  CHECK(!window.show(own) && window.frame().digest() == mine);
  // The page again: all of it, though it did not change.
  CHECK(!window.show(p, 0));
  CHECK(window.frame().digest() == page);
  own.release();
  window.close();
  unsetenv("NBT_LAUNCH");
  ++g_suites;
}

namespace {
/* A picture drawn by the CPU (the original NBT): placed as present_pixels()
 * places it, scaled to the nearest pixel, turned, clipped, in a canvas of
 * part of the window, with a page's pixels blended over it. */
struct TestCanvas : Canvas {
  TestCanvas(int w, int h, nbt::app::PixelLayout l = nbt::app::kPixelsXrgb8888, int at_x = 0,
             int at_y = 0) {
    width = w;
    height = h;
    layout = l;
    const size_t bpp = l == nbt::app::kPixelsRgb565 ? 2 : 4;
    stride = (static_cast<size_t>(w) * bpp + 3) & ~static_cast<size_t>(3);
    pixels = static_cast<unsigned char*>(calloc(stride, static_cast<size_t>(h)));
    x = at_x;
    y = at_y;
  }
  ~TestCanvas() { free(pixels); }
  uint32_t at(int i, int j) const { return reinterpret_cast<const uint32_t*>(pixels + j * stride)[i]; }
  uint16_t at16(int i, int j) const { return reinterpret_cast<const uint16_t*>(pixels + j * stride)[i]; }
};

bool same(const Area& a, size_t x, size_t y, size_t w, size_t h) {
  return a.x == x && a.y == y && a.width == w && a.height == h;
}

void test_picture() {
  int x, y, w, h;
  CHECK(whole_place(800, 480, 256, 224, &x, &y, &w, &h) && x == 144 && y == 16 && w == 512 && h == 448);
  CHECK(whole_place(800, 480, 400, 240, &x, &y, &w, &h) && x == 0 && y == 0 && w == 800 && h == 480);
  CHECK(!whole_place(800, 480, 801, 10, &x, &y, &w, &h) && !whole_place(800, 480, 0, 10, &x, &y, &w, &h));

  // The part of the window shown: centred, more than half of it one way.
  const Area game = {80, 0, 640, 480}, corner = {700, 10, 90, 30}, small = {300, 200, 100, 50};
  CHECK(same(centred(800, 480, game), 80, 0, 640, 480));
  Area both = game;
  both.add(corner);
  CHECK(same(centred(800, 480, both), 10, 0, 780, 480));  // the corner's margin both sides
  CHECK(same(centred(800, 480, small), 0, 0, 800, 480));  // half or less: the display would scale it
  const Area wide = {100, 200, 500, 10};
  CHECK(same(centred(800, 480, wide), 100, 200, 600, 80));
  CHECK(same(centred(800, 480, Area()), 0, 0, 800, 480));

  // 2 x 3, every pixel its own: s[row][col] = 0x10 * row + col.
  const uint32_t src[3 * 3] = {0x00, 0x01, 0xbad, 0x10, 0x11, 0xbad, 0x20, 0x21, 0xbad};  // pitch 3
  Picture placed;
  Picture p = picture(src, 2, 3, 12);
  CHECK(place(p, 6, 6, &placed) && placed.x == 1 && placed.y == 0 && placed.w == 4 && placed.h == 6);  // twice
  {
    TestCanvas f(6, 6);
    memset(f.pixels, 0x77, f.stride * 6);
    int32_t offsets[6 + 6];
    draw_picture(placed, f, offsets);
    CHECK(f.at(0, 0) == 0 && f.at(5, 5) == 0);  // black around
    CHECK(f.at(1, 0) == 0 && f.at(3, 1) == 1 && f.at(1, 5) == 0x20);
    CHECK(f.at(4, 5) == 0x21 && f.at(2, 2) == 0x10 && f.at(4, 3) == 0x11);
    // A canvas of part of the window: the same pixels, at its place.
    TestCanvas part(4, 6, nbt::app::kPixelsXrgb8888, 1, 0);
    int32_t poff[4 + 6];
    draw_picture(placed, part, poff);
    CHECK(part.at(0, 0) == 0 && part.at(2, 1) == 1 && part.at(3, 5) == 0x21 && part.at(1, 2) == 0x10);
  }
  // Turned a quarter (counter-clockwise): 3 x 2, row 0 on the left.
  // turned[y][x] = s[x][1 - y]; r2: s[2 - y][1 - x]; r3: s[2 - x][y].
  TestCanvas t(3, 2);
  int32_t toff[3 + 2];
  for (unsigned r = 1; r < 4; ++r) {
    p.rotation = r;
    if (r == 2) {
      TestCanvas u(2, 3);
      int32_t uoff[2 + 3];
      CHECK(place(p, 2, 3, &placed));
      draw_picture(placed, u, uoff);
      for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 2; ++i) CHECK(u.at(i, j) == 0x10u * (2 - j) + (1 - i));
      }
      continue;
    }
    CHECK(place(p, 3, 2, &placed) && placed.w == 3 && placed.h == 2);
    draw_picture(placed, t, toff);
    for (int j = 0; j < 2; ++j) {
      for (int i = 0; i < 3; ++i) {
        const uint32_t want = r == 1 ? 0x10u * i + (1 - j) : 0x10u * (2 - i) + j;
        CHECK(t.at(i, j) == want);
      }
    }
  }
  // Scaled down to the nearest (centres): 4 to 2 takes 1 and 3.
  const uint32_t line[4] = {0, 1, 2, 3};
  p = picture(line, 4, 1, 16);
  p.w = 2;
  p.h = 1;
  TestCanvas d(2, 1);
  int32_t doff[2 + 1];
  CHECK(place(p, 2, 1, &placed));
  draw_picture(placed, d, doff);
  CHECK(d.at(0, 0) == 1 && d.at(1, 0) == 3);
  // Unscaled: rows copied; clipped half outside on the left; then all outside.
  p.w = 4;
  p.x = -2;
  CHECK(place(p, 2, 1, &placed));
  draw_picture(placed, d, doff);
  CHECK(d.at(0, 0) == 2 && d.at(1, 0) == 3);
  p.w = 2;
  p.x = -1;
  CHECK(place(p, 2, 1, &placed));
  draw_picture(placed, d, doff);
  CHECK(d.at(0, 0) == 3 && d.at(1, 0) == 0);
  p.x = 2;
  CHECK(!place(p, 2, 1, &placed));
  CHECK(!place(picture(NULL, 4, 1, 16), 2, 1, &placed) && !place(picture(line, 4, 1, 8), 2, 1, &placed));
  // RGB565 stays 16-bit, twice across.
  const uint16_t c565[2] = {0xf800, 0x07ff};
  p = picture(c565, 2, 1, 4, nbt::app::kPixelsRgb565);
  p.w = 4;
  p.h = 1;
  TestCanvas c16(4, 1, nbt::app::kPixelsRgb565);
  int32_t coff[4 + 1];
  CHECK(place(p, 4, 1, &placed));
  draw_picture(placed, c16, coff);
  CHECK(c16.at16(0, 0) == 0xf800 && c16.at16(1, 0) == 0xf800);
  CHECK(c16.at16(2, 0) == 0x07ff && c16.at16(3, 0) == 0x07ff);

  // A page over it: opaque copied, clear skipped, half mixed (rounded).
  TestFrame over(3, 1);
  TestCanvas under(3, 1);
  uint32_t* o = reinterpret_cast<uint32_t*>(over.pixels);
  uint32_t* u = reinterpret_cast<uint32_t*>(under.pixels);
  o[0] = 0xff123456u;
  o[1] = 0x00ffffffu;
  o[2] = 0x80ff0000u;
  for (int i = 0; i < 3; ++i) u[i] = 0xff0000ffu;
  const Area all = {0, 0, 3, 1};
  blend(over, all, under);
  CHECK(u[0] == 0xff123456u && u[1] == 0xff0000ffu && u[2] == 0xff80007fu);
  u[0] = 0xff0000ffu;
  const Area right = {1, 0, 5, 1};  // only its part inside
  blend(over, right, under);
  CHECK(u[0] == 0xff0000ffu);
  // Onto a canvas at x 1: the window's pixel 2 is its pixel 1.
  TestCanvas shifted(2, 1, nbt::app::kPixelsXrgb8888, 1, 0);
  uint32_t* v = reinterpret_cast<uint32_t*>(shifted.pixels);
  v[0] = v[1] = 0xff0000ffu;
  blend(over, all, shifted);
  CHECK(v[0] == 0xff0000ffu && v[1] == 0xff80007fu);
  // Onto 16-bit pixels: blue under, half red over, packed back.
  TestCanvas half(3, 1, nbt::app::kPixelsRgb565);
  uint16_t* hp = reinterpret_cast<uint16_t*>(half.pixels);
  for (int i = 0; i < 3; ++i) hp[i] = 0x001f;
  blend(over, all, half);
  CHECK(hp[0] == ((0x12 >> 3) << 11 | (0x34 >> 2) << 5 | 0x56 >> 3) && hp[1] == 0x001f);
  CHECK(hp[2] == ((0x80 >> 3) << 11 | (0x7f >> 3)));
  // The mix, every component and alpha, as the plain formula has it.
  bool exact = true;
  for (uint32_t a = 1; a < 255 && exact; a += 3) {
    for (uint32_t c = 0; c < 256 && exact; c += 5) {
      o[0] = a << 24 | c << 16 | (255 - c) << 8 | (c ^ 0x5a);
      u[0] = 0xff000000u | (255 - c) << 16 | c << 8 | (c * 7 & 255);
      const uint32_t before = u[0];
      blend(over, all, under);
      for (int shift = 0; shift < 24; shift += 8) {
        const uint32_t tt = ((o[0] >> shift) & 255) * a + ((before >> shift) & 255) * (255 - a) + 128;
        exact = exact && ((u[0] >> shift) & 255) == ((tt + (tt >> 8)) >> 8);
      }
    }
  }
  CHECK(exact);
  ++g_suites;
}

}  // namespace

/* Window::wait lasts what it was asked, and a stop request ends it: no
 * signal brings it in a module or guest, so the wait looks for it. */
void* stop_soon(void* lifecycle) {
  usleep(60000);
  static_cast<nbt::app::Lifecycle*>(lifecycle)->request_stop();
  return NULL;
}

uint64_t wall_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000u + static_cast<uint64_t>(t.tv_nsec) / 1000000u;
}

void test_window_wait() {
  setenv("NBT_LAUNCH", "check", 1);
  nbt::app::Lifecycle lifecycle;
  CHECK(lifecycle.init(0, NULL) == 0);
  Window window;
  const WindowConfig config = {"test", 640, 240, false, NULL, 0};
  CHECK(window.open(lifecycle, config));
  uint64_t start = wall_ms();
  window.wait(180);  // across several looks
  uint64_t took = wall_ms() - start;
  CHECK(took >= 175 && took < 400);
  CHECK(!lifecycle.show_requested() && !lifecycle.stopping());
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, &stop_soon, &lifecycle) == 0);
  start = wall_ms();
  window.wait(1000);
  took = wall_ms() - start;
  pthread_join(thread, NULL);
  CHECK(lifecycle.stopping() && took >= 55 && took < 300);
  start = wall_ms();
  window.wait(1000);  // stopping: no wait at all
  CHECK(wall_ms() - start < 50);
  window.close();
  unsetenv("NBT_LAUNCH");
  ++g_suites;
}

int main() {
  test_text();
  test_theme();
  test_sport_grid_geometry();
  test_redraw();
  test_motion();
  test_page_motion();
  test_floating();
  test_sight();
  test_hits();
  test_nav_inputs();
  test_drop();
  test_back_link_lost();
  test_observer();
  test_two_pads();
  test_focus();
  test_actions();
  test_qr();
  test_phone();
  test_window_surface();
  test_picture();
  test_window_wait();  // last: it asks the application to stop
  printf("ALL %d UI TEST SUITES PASSED\n", g_suites);
  return 0;
}

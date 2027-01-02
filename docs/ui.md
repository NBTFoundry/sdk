<!-- SPDX-License-Identifier: MPL-2.0 -->
# UI kit — `nbt/ui/`

NBT Manager's look for every application: pages of lists, tiles, dialogs and
waits, in the brand theme and language the manager shows, on LVGL 9. Namespace
`nbt::ui`. [`examples/lvgl`](https://github.com/NBTFoundry/examples) is a
complete application; [`tests/ui_app.cpp`](../tests/ui_app.cpp) shows every
page.

| Library | Contents | Licence |
| --- | --- | --- |
| `libnbt-ui` | the kit (`ui/*.cpp`) | MPL-2.0 |
| `libnbt-ui-text` | the texts' core (`ui/text.cpp`), no LVGL | MPL-2.0 |
| `libnbt-ui-fonts` | its fonts, every language (`ui/fonts/`) | OFL-1.1 |
| `libnbt-lvgl` | LVGL 9 (`third_party/lvgl`, `ui/lvgl/lv_conf.h`) | MIT |

```make
CXXFLAGS += $(NBT_SDK_INC) $(NBT_SDK_UI_INC)
build/app-host: $(APP_OBJS) $(NBT_SDK_UI_HOST_LIBS)    # _ASAN_, _QNX_ likewise
	$(CXX) $^ $(NBT_SDK_HOST_LDLIBS) -o $@
```

Modules and guests get them in `NBT_SDK_MOD_DEPS`. NBT Manager (QNX SDP):
`NBT_SDK_UI_SDP_LIBS`, `NBT_SDK_UI_SDP_INC`.

## Window

`Window` (`window.hpp`) is the whole screen: the window on the manager's
surface, the language and theme from the lifecycle, every input as moves,
and each page drawn only where it changed.

```cpp
nbt::ui::Window window;
nbt::ui::WindowConfig config = {"My app", 0, 0, false, NULL, 0};
if (!window.open(lifecycle, config)) return 1;
lifecycle.send_ready();
while (!lifecycle.stopping()) {
  const uint64_t now = nbt::app::monotonic_ms();
  window.poll(now);
  for (nbt::ui::NavEvent e; window.next(now, &e);) {
    const nbt::ui::Action a = window.handle(page, e);
    if (a.kind == nbt::ui::Action::kQuit) lifecycle.request_stop();
    ...
  }
  lifecycle.tick(now, status, NULL);
  window.show(page, now);
  window.wait(250);
}
```

- `show()` draws, uploads the changed rectangle and swaps; an unchanged page
  costs a digest. `wait()` sleeps on the input fds for the time given, less
  when the page moves by itself; input, a stop or a show request end it (in
  a module or guest: input within 10 ms, the requests within 50 ms).
- `over_picture`: pages over the application's own GL picture
  (`draw_over()`, then the application swaps). `keep_gl_state(true)` when
  its GL code counts on state staying as it set it (a GL 1 shim's): the
  page's drawing puts it back. A loop that draws only when something
  changed (no picture of its own moving) also draws when
  `renderer().due_ms(now)` comes round, or a move shows its first frame
  and stops there (the libretro host before SDK 0.21.1).
- `show(surface)`: a screen of the application's own LVGL objects instead
  of a page ("Drawing"); the next `show(page)` draws its page whole.
- The NBT (`video().cpu_only()`): no GL. `show()` hands whole
  frames to `present_pixels()`; `draw_over()` returns false. An application
  with a picture of its own drawn by the CPU calls
  `present_over(picture, page, now)` instead of drawing, `draw_over()` and
  swapping: the page goes over the picture as `draw_over()` would put it.
  A `ui::Picture` (`picture.hpp`) is XRGB8888 or RGB565, placed in a
  rectangle of the window (each pixel the nearest of the picture's) or, w 0,
  where `present_pixels()` puts it; turned by quarter turns. Nothing over
  it and placed as `present_pixels()` places it: handed over as it is.
  Otherwise only the centred part of the window with something in it is
  drawn, in the picture's layout (a 4:3 game on the 1280x480 panel: 640x480,
  16-bit for RGB565); the display fills the rest with black.
- A health check (no window) draws off screen and logs the first frame's
  digest.

## Pages

A `Page` (`page.hpp`) is what one screen shows, refilled from the
application's state each frame:

| Field | Shows |
| --- | --- |
| `title`, `status`, `busy` | the title row |
| `lines`, `aside`, `code`, `hint` | text; large digits, each in a cell of its own, a space between two groups (a pairing code); a muted bottom line |
| `progress`, `step_label`/`step_progress`, `spinner` | bars, a wait |
| `picture` | a still image over a wait's lines (an application's icon while it starts) |
| `countdown` | a thin bar under the lines that drains: 0-100 of the time left before the page closes |
| `hold_ms`, `hold_warn` | the focused item is held and acts once held that long: a line fills along its cursor (`hold_warn`: tinted as a stop action) |
| `depth` | how deep in the menus the page is: it slides in from the right when deeper than the one before, from the left when less deep |
| `art` | a moving picture ("Pictures") |
| `items`, `focus`, `list` | rows (`kListRows`) or tiles (`kListGrid`): `kItemNav` shows a disclosure chevron, `kItemOk` colours a value green, a row's `value` sits at its right end, a grid caps small counts and shows icons in lists too; only the rows in sight are made |
| `header` | tabs and a gear after the items, as focus slots; right of them `link`, how a phone reaches the car (`kLinkNone`, `kLinkWifi`, `kLinkUsb` in healthy green; `kLinkHidden` by default) |
| `dialog` | a question, message or wait over the dimmed page; its `art` a picture left of the text, its `progress` a bar |
| `toast`, `badge` | a notice, a frame rate |
| `custom`, `qr` | the application's own drawing; a QR code (`qr.hpp`) in a frame at the right |
| `backdrop` | `kBackdropPage`, or over the application's picture: `kBackdropDim`, `kBackdropNone` |

`Items` is any list (`count()`, `get()`); `ItemList<N>` keeps a short one.
`PageRenderer` (`renderer.hpp`) draws a Page into a `Frame` and reports the
changed `Area`; `Window` uses it.

## Input

`Nav` (`nav.hpp`) turns the iDrive controller, the touch screen, gamepads
and the desktop keyboard into `NavEvent` moves; `handle()` applies them to
the page and returns an `Action`. `Window` gives it every pad as one
(`gamepad::Pads::merged()`: either pad moves the menus); an `InputObserver`
gets each pad's own states, `state.pad` telling which (a second pad only for
a package declaring bridge 1.23):

| Action | From |
| --- | --- |
| `kChoose` / `kHold` | push or tap / a long touch on item `index` |
| `kAnswer` / `kDismiss` | a dialog's answer / BACK or a tap beside it |
| `kTab`, `kGear` | the header |
| `kBack`, `kOption`, `kQuit` | BACK, OPTION, a long BACK hold |
| `kOther` | a move the page has no use for (`event`) |

Focus order with the knob: items, tabs, gear, round again. Pads: south
select, east back, north option, shoulders page up and down.

An application that must know where an input came from (a test of the
controller or the touch screen, a game's controls) gives `Window::observe()`
an `InputObserver`: it sees each controller, touch, pad and desktop window
event as it came, before the moves. A game drops the moves while it plays and
calls `nav().drop()` as its menu opens: a button still held counts once
released, BACK held long still quits.

## Look

`theme.hpp`: BMW, MINI, Supra and optional Sport, as NBT Manager.
Sport has a restrained dark surface, a single accent on the header rule,
a centred focus mark and distinct warning ink. Tiles have wider spacing
and more contrast against the background. Applications supply their own
packaged icons; missing icons use the same generic fallback as other themes.
Sport is selected manually only; Automatic continues to follow the make. The manager resolves its
Theme setting (or the car's make, "auto") and passes `NBT_THEME`;
`Lifecycle::theme()` reads it and `Window` shows it, so every application
looks like the manager. `palette()` gives a theme's colours and shapes.
With the manager's Animations setting off it passes `NBT_MOTION=off`:
`Lifecycle::motion()` is false and `Window` keeps its pages still.

## Motion

What a page does by itself (`motion.hpp`, `ui/motion.cpp`), with no state in
the application: it still fills its `Page` each frame and `Window` does the
rest.

| Moves | How |
| --- | --- |
| The cursor | slides to the next row or tile in sight (140 ms); a jump further off fades in |
| `progress`, `step_progress`, a dialog's | fills towards the value; a new bar or a lower value is shown at once. While below 100 a band of light runs along the filled part every 2.6 s |
| A dialog | rises as the page dims in one step (160 ms); it answers touches at its place from the first frame |
| A dialog's answers | the cursor slides from one to the next |
| The header's tabs | the current tab's box slides to the tab chosen |
| `toast` | comes up, then fades once the application clears it |
| `busy` | one to three dots right after the title, in turn |
| A focused tile's long name | scrolls to and fro |
| A picture (`spinner`, `art`) | plays its frames: round and round, or once |
| A page of another `depth` | what is under the title comes in from the side (about 130 ms, a step every 33 ms): from the right when deeper, from the left when less deep; pages of one depth change at once, as a page with a QR code does |
| `hold_ms` | a line fills along the focused item's cursor over that time, from the frame it is set; gone when cleared |
| `countdown` | drains to each new value over a second, so a value set once a second glides; a new or higher one shows at once |

- Each draws its own small region: the rows the cursor crosses, a bar, the
  title row.
- At rest a page is the very picture of one that never moved: a health check
  and the gallery run with `set_motion(false)`, the same digests at any time.
- A bar shows quarter marks, a lit head and, for `progress` and a dialog's,
  its percentage at the right end. In a `Custom`: `draw::live_bar(where, x,
  y, width, progress, parts)` is the same bar as a widget (it fills and
  shines by itself, `parts` marks; at most four), `draw::countdown_bar()` the same for a draining countdown, `draw::progress_bar()` the
  still one and `draw::percent()` its figure.
- A caller without `Window` (NBT Manager): `PageRenderer::animate(page, now)`
  before `render()`, then `due_ms(now)` says when to draw again (0: it
  rests) and `motion_key()` whether anything moved.

## Pictures

`art.hpp`: small animations, drawn in the theme's foreground and accent, so
they follow the theme.

| `art::` | Shows | Units |
| --- | --- | --- |
| `kLoading` | a wait (what `spinner` shows) | 64 |
| `kSuccess`, `kFailure` | done, failed: once, then still | 48 |
| `kEmpty` | nothing here: an open box | 80 |
| `kPairing` | a phone reaching the car | 80 |
| `kDownload`, `kUnpack`, `kInstall`, `kCheck` | an install's steps | 40 |

- On a page: `page.art`. With `spinner` it takes the mark's place, centred
  under the lines (a success). Else it sits where the list would be
  (`kEmpty` for a list without items) or in the room under a few rows; not
  with a grid's tiles or a `custom`.
- In a dialog: `dialog.art`, left of its title and text (`kFailure` for an
  error); it plays from when the dialog comes.
- In a `Custom`, as a widget: `draw::play(where, art, x, y)`. It begins when
  it is placed and plays by itself: `animate()` and `due_ms()` cover it and
  only its own part is drawn again. At most four in a Custom, told apart by
  their order; the Custom's `key` changes when another picture takes a place.
- On a `Surface`, by hand: `draw::picture(colors, parent, x, y, art,
  draw::art_frame(art, ms))`. At most four pictures on a screen in all.
- Each is a Lottie file, `ui/art/<name>.json`, on a 96 x 96 canvas: white is
  shown in the foreground, pure red in the accent, opacity as drawn. The head
  unit plays no Lottie: `make ui-art` draws every frame ahead, at density 1
  and 2, into `ui/art_<name>.cpp` (two masks a frame, run-length coded; about
  400 KB for the nine, and an application links only those it names).
- Another one: the file, a line in `ui/art/art.json` (side in units, `loop`,
  the `rest` frame shown when nothing moves), its name in `art.hpp`, then
  `make ui-art` (`ui/art/README.md`).

## Drawing

`draw.hpp` holds the pieces pages are made of (boxes, labels, bars, accented cards, fallback icons, chevrons, the
cursor, rules, the backdrop, a spinner, a dialog) for a `Custom` or a screen
of the application's own, opaque or transparent. Sizes are at density 1; `px()` scales them (2 on panels from 800×480 upward).

A screen that changes every frame (live gauges) keeps its own LVGL objects
instead of a `Custom`, which is built again whenever its key changes: a
`Surface` (`surface.hpp`) bound to `window.frame()`, its objects made once
and changed in place, then `window.show(surface)` draws only what changed
and shows those areas one by one (`Surface::areas()`), not the frame they
span. `bind()` sets `rebound` when the frame was made anew (a desktop window
resized): its objects are gone, build them again.

```cpp
nbt::ui::Surface own;
bool rebound = false;
if (!own.bind(window.frame(), false, &rebound)) return 1;
if (rebound) build(own.screen());  // the palette, the fonts, draw::*
update(own.screen(), values);      // set texts, angles, colours
window.show(own);
```

## Texts

`text.hpp`, `tools/ui_text.py`: catalogs in the manager's languages, one
`key = text` per line in `<code>.txt`, generated into an enum and `tr(id)`.
A catalog has en, fr, de, it, es, zh and ja; cs, pl, pt (Portugal's), ru, ko
and zh-TW are optional (since 0.27.0): without its file a language shows the
application's English, the kit's own words translated. `--all` makes a missing
one an error. `textf()` fills a text's `{1}` and `{2}`. `#@ max N` limits a
block's length. `Window::open` sets the manager's language. The kit's own words
(`kit_text.hpp`: OK, Cancel, Loading..., FPS, gamepad connected or
unplugged) are in `ui/text` (`make ui-text`). An application that draws
nothing (its phone page only) links `NBT_SDK_TEXT_*_LIBS` instead of the
kit: its own catalogs without LVGL; it calls
`set_language(language_from_code(lifecycle.language()))` itself.
The status line stays out: NBT Manager shows 24 printable ASCII characters
there (numbers, a short English word).

## Fonts

Montserrat Medium (Latin, Russian) and Noto Sans CJK (Chinese, Japanese,
Korean) in 14, 18 and 24 px, doubled on the panel. The kit's set covers its own words and
the libretro host's (`retro/text`, `make retro-text`). An
application with texts of its own generates its Chinese, Japanese and Korean
characters, on the kit's Latin fonts:

```sh
python3 $(NBT_SDK_DIR)/tools/make_ui_fonts.py --kit-latin \
    --cjk /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
    --catalog text --prefix myapp_fonts --out src/fonts
```

and passes `myapp_fonts` as `WindowConfig::fonts`. Regenerate after
changing a Chinese, Japanese or Korean text: a missing character draws nothing.
Large figures at the application's own sizes (a gauge's reading): add
`--numbers 64,80` for `myapp_fonts_numbers_64` and `_80` (digits, signs,
capitals; LVGL's Montserrat in the SDK, no font file needed), declared by the
application (`extern "C" const lv_font_t myapp_fonts_numbers_80;`).
`make_ui_fonts.py --check --catalog text --out src/fonts` (in `make test`)
fails until then. The kit's own: `make ui-fonts MONTSERRAT=...`.

A program with its own Latin fonts too (NBT Manager) generates its whole set
with `--montserrat` and `--kit-set`: the set, which holds the kit's
characters, is also named `nbt_ui_fonts` and is linked instead of
`libnbt-ui-fonts`, so the kit's fonts are not carried twice.

## On the phone

`PhonePage` (`phone.hpp`) shows the same Page in the phone app (capability
`companion`): texts, bars, items as buttons (a paged list beyond 8), tabs,
the gear, or a dialog alone; `next()` returns the phone's taps as the same
Actions. Hints, the badge, custom drawing and the QR code stay on the car.

## Speed

- NEON blending in every head unit build.
- An unchanged page is not built; a changed one redraws only its changed
  parts (a focus move: two rows), uploaded as one rectangle.
- Only the rows in sight exist, however long the list.
- No frame is shown when nothing changed; the loop sleeps on input.

## Testing

- `make test` runs `ui-test` (texts, redraw regions, hits, every input,
  focus, the phone page) and the gallery: every page in each theme and
  language, written as PPM files and digests (`build/ui-gallery --out DIR`).
- `make vm-ui`: the test application as a module and a guest in the QNX
  6.5 VM; their digests must equal the desktop's.
- `make perf` (also in `make test`): `ui-perf`, each move's frames, pixels
  redrawn and time per test page and theme, with budgets
  (`tests/ui_perf.cpp`), then the libretro host's menu drawn until the
  cursor arrives. Before a release, run it at the last release's tag and
  here on the same machine: time per move is compared by hand.

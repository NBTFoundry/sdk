---
name: port-ui
description: Give an application ported to the NBT App SDK its screens - menus, lists, settings, loading and progress waits, errors, questions, notices, its phone page - in NBT Manager's look, themes and languages with the SDK's UI kit (nbt::ui, LVGL 9). Use when an app shows anything besides its own picture.
---
<!-- SPDX-License-Identifier: MPL-2.0 -->
# Screens with the UI kit

API and build: `sdk/docs/ui.md`. Reference app: NBTFoundry/examples `lvgl`.
Every page in every theme: `sdk/build/ui-gallery --out DIR`.

Conventions:

- **The manager's look, never a hand-drawn menu.** Lists, tiles, dialogs,
  waits and notices are `nbt::ui::Page`s shown by `nbt::ui::Window` (or
  `draw_over()` over the app's own GL picture). The theme (BMW, MINI, Supra)
  and language come from the manager: never a setting of the app's own.
- **A live screen of its own** (gauges: values every frame) keeps its LVGL
  objects on a `Surface` bound to `window.frame()`, in the palette's colours
  and the kit's fonts (`--numbers` for large figures), shown with
  `window.show(surface)` (docs/ui.md "Drawing"; nf-gauges).
- **Every wait shows.** Anything over ~300 ms (loading a game, a scan, a
  network call) is a page with `spinner`, or `progress` when the app knows
  how far it is; with a step, `step_label`. The heartbeat keeps ticking.
- **Pictures** come from the kit (`nbt/ui/art.hpp`, docs/ui.md "Pictures"):
  `page.art = &art::kEmpty` for a list with nothing in it, `kSuccess` or
  `kFailure` with `spinner` for an end, the wait's mark by itself; in a
  `Custom`, `draw::play(where, art, x, y)` places one that plays by itself
  and `draw::live_bar()` a bar that fills by itself; `dialog.art =
  &art::kFailure` puts one in an error's dialog.
  They take the theme's colours: never ship an application's own copies of
  them.
- **Errors are dialogs**: what went wrong in the driver's words, Retry when
  retrying can help, else OK; one that stops the app says so, then quits.
- **Texts in the manager's languages** (en, fr, de, it, es, zh, ja; for our
  own applications also cs, pl, pt, ru, ko, zh-TW, `--all`): the kit's words
  (`kit::word(kit::K_OK)`, Loading, Retry, Settings, Quit...) first, the
  app's own in a catalog `text/<code>.txt` (`tools/ui_text.py`). Short:
  `#@ max` for a phone text (120). No text in code, except the status line:
  the manager takes 24 printable ASCII characters there (numbers, a short
  English word).
- **Fonts:** the app's catalog adds Chinese, Japanese or Korean characters, so it
  generates them on the kit's Latin fonts (`tools/make_ui_fonts.py
  --kit-latin`, prefix `<app>_fonts`, passed as `WindowConfig::fonts`; the
  Noto file's SHA-256 in `glyphs.json`), and `make test` runs `--check`.
- **Controls** come from the kit (`Nav`): knob, push, BACK, touch, pads,
  keyboard. Handle `Action`s, not keys (port-controls for game play).
- **The phone** shows the same page with `PhonePage` when the app declares
  `companion` (port-package).

Steps:

1. List the app's screens: menus, settings, waits, errors, questions.
2. Catalog `text/` with every text in every language; generate it in the
   Makefile (`ui_text.py ... --check` in `make test`), then the fonts
   (`make_ui_fonts.py --check` in `make test`). The reference:
   NBTFoundry/examples `lvgl`.
3. Build with `$(NBT_SDK_UI_INC)` and `$(NBT_SDK_UI_*_LIBS)` (modules and
   guests: in `NBT_SDK_MOD_DEPS`); `--app-license` of the module check
   unchanged, the kit's licences come from the SDK (port-licence).
4. One function per screen fills a `Page` from the app's state; the loop:
   `poll`, `next`/`handle`, `tick`, `show`, `wait` (docs/ui.md "Window").
5. Health check (`NBT_LAUNCH=check`): draw each screen off screen and log its
   digest; the VM run (port-module) must log the desktop's digests.
6. README: a screenshot per screen from the gallery-style dump, not from a
   phone camera.

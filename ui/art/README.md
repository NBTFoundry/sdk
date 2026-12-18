<!-- SPDX-License-Identifier: MPL-2.0 -->
# The UI kit's pictures

Lottie files, one per animation, and `art.json`, which lists them. The head
unit does not play them: `tools/make_ui_art.py` (`make ui-art`) draws every
frame ahead into `ui/art_<name>.cpp`; do not edit those. See
[docs/ui.md](../../docs/ui.md), "Pictures".

## Drawing one

- Canvas 96 x 96, any frame rate (12 to 20 is enough), a second or two.
- Two colours only: white `(1, 1, 1)` is shown in the theme's foreground,
  pure red `(1, 0, 0)` in its accent. Opacity is kept.
- Square ends and corners, strokes of 6 to 9: the themes are square.
- Shapes, strokes, fills, trim paths and transforms. No images, text,
  effects or expressions.
- A loop must end as it begins: its last frame is the one before the first.

## Adding it

1. `ui/art/<name>.json` and `<name>.json.license`.
2. A line in `art.json`: `size` (its side in density 1 pixels: frames are
   drawn at that and twice that), `loop`, `rest` (the frame of a page that
   does not move: a health check, the gallery).
3. `extern const Art k<Name>;` in `include/nbt/ui/art.hpp`.
4. `make ui-art` (Python with `rlottie-python` 1.3.8 and `numpy`), then
   `make test`: `ui-art-check` fails when a generated file is not made from
   its source as it is.

These files are our own drawings, under the MPL-2.0 like the kit.

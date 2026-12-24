#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Generates a font set for the SDK's GUI kit (nbt/ui/fonts.hpp, docs/ui.md
"Fonts") in LVGL's own font format (fmt_txt, as lv_font_conv writes it):
glyphs drawn by FreeType (Pillow), advances, metrics and kerning from the
font files (fontTools).

    python3 tools/make_ui_fonts.py --montserrat Montserrat-Medium.ttf \\
        --cjk /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \\
        --catalog text --prefix myapp_fonts --out src/fonts

Writes <prefix>_<face>_<size>.c, <prefix>.c (the nbt_ui_font_set named
<prefix>, for nbt::ui::use_fonts), glyphs.json (the characters and the
source files' SHA-256) and the two fonts' licences into --out. The kit's own set is ui/fonts/ (prefix
nbt_ui_fonts, `make ui-fonts` in the SDK).

An application's set needs only its Chinese, Japanese and Korean characters: with
--kit-latin it takes the kit's Latin fonts and large digits (libnbt-ui-fonts)
and needs no Montserrat file.

    python3 tools/make_ui_fonts.py --kit-latin \\
        --cjk /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \\
        --catalog text --prefix myapp_fonts --out src/fonts
    python3 tools/make_ui_fonts.py --check --catalog text --out src/fonts

--check (a test; no font files needed) fails when a text uses a character
the set in --out lacks.

Large figures at an application's own sizes (a gauge's reading, a clock):
--numbers 64,80 adds <prefix>_numbers_<size> for each size, Montserrat
Medium's digits, signs (+ - . , : / % and the degree sign) and capital
letters, falling back to the set's 48 px Latin font for anything else.
They are drawn from --montserrat, else from LVGL's copy of Montserrat Medium
in the SDK (third_party/lvgl), so --kit-latin needs no font file for them.

Montserrat-Medium.ttf 9.000: https://github.com/JulietaUla/Montserrat
(fonts/ttf), the face of LVGL's built-in fonts. NotoSansCJK-Regular.ttc
2.004: https://github.com/notofonts/noto-cjk (Sans/OTC) or a distribution's
fonts-noto-cjk. Both are under the SIL Open Font License: the generated
files are too (LICENSES/OFL-1.1.txt).

Three sizes, as pages use them (14 px lines, 18 px items, 24 px titles), and
twice that (28, 36, 48) for a car's panel, where pages are drawn at density
2; 4 bits per pixel, uncompressed.
- <prefix>_latin_<size>: Montserrat Medium for Latin-1, Latin Extended-A,
  Russian and common punctuation (the European languages, accented names), with its kerning, and --latin-symbols.
- <prefix>_sc_, _jp_, _kr_ and _tc_<size>: only the characters the zh, ja,
  ko and zh-TW catalogs use (the kit's ui/text, then each --catalog)
  and --chars files, from Noto Sans CJK SC, JP, KR and TC. Their fallback is the Latin
  font of the same size, and they take its line height and baseline, so every
  language lays out alike.
- <prefix>_code_96: digits for the large code at density 2 (density 1
  draws LVGL's built-in 48 px Montserrat).
- <prefix>.c: the set; with --kit-set it is also nbt_ui_fonts, the kit's
  own set, which it then replaces: the application links it instead of
  libnbt-ui-fonts (it holds the kit's texts' characters, so pages built by
  the kit draw with it too; NBT Manager's set).
- <prefix>_numbers_<size> (--numbers): large figures at the application's
  sizes, not part of the set: the application names them itself
  (extern const lv_font_t <prefix>_numbers_80).
Regenerate after changing a Chinese, Japanese or Korean text: a character missing
from the fonts is drawn as nothing.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import sys

# fontTools and Pillow are imported where fonts are drawn: --check needs neither.

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ui_text  # noqa: E402

SDK = Path(__file__).resolve().parent.parent
KIT_TEXT = SDK / "ui" / "text"
SIZES = (14, 18, 24, 28, 36, 48)
CODE_SIZE, CODE_CHARS = 96, " 0123456789"
NUMBER_CHARS = " %+,-./0123456789:ABCDEFGHIJKLMNOPQRSTUVWXYZ\u00b0"
LVGL_MONTSERRAT = SDK / "third_party" / "lvgl" / "scripts" / "generators" / "built_in_font" / "Montserrat-Medium.ttf"
LATIN_RANGES = [(0x20, 0x7E), (0xA0, 0x17F), (0x2013, 0x2014), (0x2018, 0x201E),
                (0x2022, 0x2022), (0x2026, 0x2026), (0x20AC, 0x20AC),
                (0x0401, 0x0401), (0x0410, 0x044F), (0x0451, 0x0451)]  # Russian
FACES = {"sc": ("Noto Sans CJK SC", "zh"), "jp": ("Noto Sans CJK JP", "ja"),
         "kr": ("Noto Sans CJK KR", "ko"), "tc": ("Noto Sans CJK TC", "zh-TW")}


def in_latin(char):
    return any(low <= ord(char) <= high for low, high in LATIN_RANGES)


def needed(catalogs, extra):
    """The characters each CJK font needs (`extra` goes to all); checks the
    languages of the Latin font stay in it."""
    chars = {code: set(extra) for _, code in FACES.values()}
    for folder, texts in catalogs:
        for code, entries in texts.items():
            outside = {c for c in "".join(entries.values()) if not in_latin(c)}
            if code in chars:
                chars[code] |= outside
            elif outside:
                raise SystemExit(f"make_ui_fonts: {folder}/{code}.txt uses "
                                 f"{''.join(sorted(outside))!r}, outside the Latin ranges")
    return {face: "".join(sorted(c for c in chars[code] if not in_latin(c)))
            for face, (_, code) in FACES.items()}


class Source:
    """One face: its tables (fontTools) and its outlines at a size (Pillow)."""

    def __init__(self, path, family=None):
        from fontTools.ttLib import TTCollection, TTFont
        self.path = str(path)
        if family is None:
            self.index, self.font = 0, TTFont(self.path, lazy=True)
        else:
            fonts = TTCollection(self.path, lazy=True).fonts
            names = [f["name"].getDebugName(1) for f in fonts]
            if family not in names:
                raise SystemExit(f"make_ui_fonts: {path} has no {family}")
            self.index = names.index(family)
            self.font = fonts[self.index]
        self.cmap = self.font.getBestCmap()
        self.upem = self.font["head"].unitsPerEm
        self.revision = round(self.font["head"].fontRevision, 3)

    def at(self, size):
        from PIL import ImageFont
        return ImageFont.truetype(self.path, size=size, index=self.index,
                                  layout_engine=ImageFont.Layout.BASIC)

    def advance(self, char, size):
        return self.font["hmtx"][self.cmap[ord(char)]][0] * size / self.upem


def render(source, image_font, char, size):
    """(adv_w in 1/16 px, box_w, box_h, ofs_x, ofs_y, 4-bit pixels) of `char`."""
    from PIL import Image, ImageDraw
    x0, y0, x1, y1 = image_font.getbbox(char, anchor="ls")
    adv = round(source.advance(char, size) * 16)
    if x1 <= x0 or y1 <= y0:
        return adv, 0, 0, 0, 0, []
    image = Image.new("L", (x1 - x0, y1 - y0), 0)
    ImageDraw.Draw(image).text((-x0, -y0), char, font=image_font, fill=255, anchor="ls")
    box = image.getbbox()
    if not box:
        return adv, 0, 0, 0, 0, []
    image = image.crop(box)
    w, h = image.size
    left, top = x0 + box[0], y0 + box[1]  # top: y of the first row, baseline at 0, down positive
    pixels = [(v * 15 + 127) // 255 for v in image.tobytes()]
    return adv, w, h, left, -(top + h), pixels


def kerning(source, chars, size):
    """{(left, right): px} from the face's GPOS kern lookups, for `chars`."""
    if "GPOS" not in source.font:
        return {}
    gpos = source.font["GPOS"].table
    lookups = sorted({i for record in gpos.FeatureList.FeatureRecord if record.FeatureTag == "kern"
                      for i in record.Feature.LookupListIndex})
    names = {c: source.cmap[ord(c)] for c in chars if ord(c) in source.cmap}
    tables = []
    for index in lookups:
        lookup = gpos.LookupList.Lookup[index]
        subtables = []
        for table in lookup.SubTable:
            table = table.ExtSubTable if lookup.LookupType == 9 else table
            if getattr(table, "LookupType", 2) != 2:
                continue
            covered = set(table.Coverage.glyphs)
            if table.Format == 1:
                pairs = {}
                for first, pair_set in zip(table.Coverage.glyphs, table.PairSet):
                    pairs[first] = {r.SecondGlyph: getattr(r.Value1, "XAdvance", 0) or 0
                                    for r in pair_set.PairValueRecord}
                subtables.append((1, covered, pairs))
            elif table.Format == 2:
                values = [[getattr(c2.Value1, "XAdvance", 0) or 0 for c2 in c1.Class2Record]
                          for c1 in table.Class1Record]
                subtables.append((2, covered, (table.ClassDef1.classDefs, table.ClassDef2.classDefs, values)))
        tables.append(subtables)
    result = {}
    for left, lname in names.items():
        for right, rname in names.items():
            total = 0
            for subtables in tables:
                for kind, covered, data in subtables:
                    if lname not in covered:
                        continue
                    if kind == 1:
                        if rname in data[lname]:
                            total += data[lname][rname]
                            break
                        continue
                    first, second, values = data
                    total += values[first.get(lname, 0)][second.get(rname, 0)]
                    break
            if total:
                result[(left, right)] = total * size / source.upem
    return result


def classes(glyph_count, kerns):
    """LVGL kern classes: (left mapping, right mapping, values, left count, right count, scale)."""
    peak = max((abs(v) for v in kerns.values()), default=0)
    scale = max(16, math.ceil(peak * 256 / 127))
    values = {pair: round(px * 256 / scale) for pair, px in kerns.items()}
    values = {pair: v for pair, v in values.items() if v}
    ids = range(1, glyph_count + 1)
    rows = {g: tuple(values.get((g, r), 0) for r in ids) for g in ids}
    cols = {g: tuple(values.get((l, g), 0) for l in ids) for g in ids}
    left_ids, right_ids = {}, {}
    left = [0] + [0 if not any(rows[g]) else left_ids.setdefault(rows[g], len(left_ids) + 1) for g in ids]
    right = [0] + [0 if not any(cols[g]) else right_ids.setdefault(cols[g], len(right_ids) + 1) for g in ids]
    if len(left_ids) > 255 or len(right_ids) > 255:
        raise SystemExit("make_ui_fonts: too many kerning classes")
    # Glyphs of one class kern alike, so any one of them gives the class's values.
    reps_l, reps_r = {}, {}
    for g in ids:
        reps_l.setdefault(left[g], g)
        reps_r.setdefault(right[g], g)
    matrix = [values.get((reps_l[lc], reps_r[rc]), 0)
              for lc in range(1, len(left_ids) + 1) for rc in range(1, len(right_ids) + 1)]
    return left, right, matrix, len(left_ids), len(right_ids), scale


def c_array(kind, name, values, per_line=16):
    lines = [f"static const {kind} {name}[] = {{"]
    for i in range(0, len(values), per_line):
        lines.append("    " + ", ".join(str(v) for v in values[i:i + per_line]) + ",")
    lines.append("};")
    return "\n".join(lines)


def write_font(out, name, size, glyphs, metrics, kerns, fallback, about):
    """`glyphs`: [(codepoint, adv, w, h, ofs_x, ofs_y, pixels)] sorted by code point."""
    bitmap, dscs = [], ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0}"]
    for cp, adv, w, h, ox, oy, pixels in glyphs:
        if not (0 <= adv < 4096 and w < 256 and h < 256 and -128 <= ox < 128 and -128 <= oy < 128):
            raise SystemExit(f"make_ui_fonts: U+{cp:04X} does not fit LVGL's glyph descriptor")
        index = len(bitmap)
        packed = pixels + [0] * (len(pixels) % 2)
        bitmap += [f"0x{a << 4 | b:02x}" for a, b in zip(packed[::2], packed[1::2])]
        dscs.append(f"    {{.bitmap_index = {index}, .adv_w = {adv}, .box_w = {w}, .box_h = {h}, "
                    f".ofs_x = {ox}, .ofs_y = {oy}}} /* U+{cp:04X} */")
    if len(bitmap) >= 1 << 20:
        raise SystemExit(f"make_ui_fonts: {name} is larger than 1 MiB")
    # Sparse cmaps: each spans fewer than 65536 code points.
    cmaps, lists, start = [], [], 0
    codes = [g[0] for g in glyphs]
    while start < len(codes):
        end = start
        while end + 1 < len(codes) and codes[end + 1] - codes[start] < 65536:
            end += 1
        n = len(lists)
        lists.append(c_array("uint16_t", f"unicode_list_{n}", [c - codes[start] for c in codes[start:end + 1]]))
        cmaps.append(f"    {{.range_start = {codes[start]}, .range_length = {codes[end] - codes[start] + 1}, "
                     f".glyph_id_start = {start + 1}, .unicode_list = unicode_list_{n}, "
                     f".glyph_id_ofs_list = NULL, .list_length = {end - start + 1}, "
                     f".type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}}")
        start = end + 1
    parts = [
        f"/* SPDX-License-Identifier: OFL-1.1\n * Generated by tools/make_ui_fonts.py: do not edit.\n"
        f" * {name}: {about}, {size} px, 4 bpp. */",
        "#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include \"lvgl.h\"\n#else\n#include \"lvgl/lvgl.h\"\n#endif",
        c_array("LV_ATTRIBUTE_LARGE_CONST uint8_t", "glyph_bitmap", bitmap or ["0"]),
        "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {\n" + ",\n".join(dscs) + "\n};",
        "\n".join(lists),
        "static const lv_font_fmt_txt_cmap_t cmaps[] = {\n" + ",\n".join(cmaps) + "\n};",
    ]
    kern_fields = ".kern_dsc = NULL, .kern_scale = 0, .kern_classes = 0,"
    if kerns:
        left, right, matrix, lcount, rcount, scale = classes(len(glyphs), kerns)
        parts += [c_array("uint8_t", "kern_left_class_mapping", left),
                  c_array("uint8_t", "kern_right_class_mapping", right),
                  c_array("int8_t", "kern_class_values", matrix),
                  "static const lv_font_fmt_txt_kern_classes_t kern_classes = {\n"
                  "    .class_pair_values = kern_class_values,\n"
                  "    .left_class_mapping = kern_left_class_mapping,\n"
                  "    .right_class_mapping = kern_right_class_mapping,\n"
                  f"    .left_class_cnt = {lcount},\n    .right_class_cnt = {rcount},\n}};"]
        kern_fields = f".kern_dsc = &kern_classes, .kern_scale = {scale}, .kern_classes = 1,"
    parts.append("static const lv_font_fmt_txt_dsc_t font_dsc = {\n"
                 "    .glyph_bitmap = glyph_bitmap, .glyph_dsc = glyph_dsc, .cmaps = cmaps,\n"
                 f"    {kern_fields}\n"
                 f"    .cmap_num = {len(cmaps)}, .bpp = 4, .bitmap_format = 0, .stride = 0,\n}};")
    if fallback:
        parts.append(f"extern const lv_font_t {fallback};")
    parts.append(
        f"const lv_font_t {name} = {{\n"
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n"
        "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n"
        f"    .line_height = {metrics['line_height']},\n    .base_line = {metrics['base_line']},\n"
        f"    .cap_height = {metrics['cap_height']},\n    .x_height = {metrics['x_height']},\n"
        "    .subpx = LV_FONT_SUBPX_NONE,\n"
        f"    .underline_position = {metrics['underline_position']},\n"
        f"    .underline_thickness = {metrics['underline_thickness']},\n"
        "    .static_bitmap = 1,\n    .dsc = &font_dsc,\n"
        f"    .fallback = {'&' + fallback if fallback else 'NULL'},\n    .user_data = NULL,\n}};")
    (out / f"{name}.c").write_text("\n\n".join(p for p in parts if p) + "\n", encoding="utf-8")


def line_metrics(source, glyphs, size):
    """The line for `glyphs` (what the screen's own texts draw), with the Latin
    face's cap height, x-height and underline. A rarer glyph of the Latin font
    (a phone named "Åsa") may reach a pixel beyond it; LVGL's built-in fonts
    are measured the same way, over ASCII."""
    top = max((g[5] + g[3] for g in glyphs if g[3]), default=size)
    bottom = min((g[5] for g in glyphs if g[3]), default=0)
    os2, post = source.font["OS/2"], source.font["post"]
    return {"line_height": top - bottom, "base_line": -bottom,
            "cap_height": round(os2.sCapHeight * size / source.upem),
            "x_height": round(os2.sxHeight * size / source.upem),
            "underline_position": round(post.underlinePosition * size / source.upem),
            "underline_thickness": max(1, round(post.underlineThickness * size / source.upem))}


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def number_sizes(text):
    """--numbers: sizes in pixels, comma-separated."""
    try:
        sizes = sorted({int(part) for part in text.split(",") if part.strip()})
    except ValueError:
        raise argparse.ArgumentTypeError(f"{text!r}: sizes in pixels, comma-separated")
    if not sizes or any(not 8 <= size <= 200 for size in sizes):
        raise argparse.ArgumentTypeError(f"{text!r}: sizes from 8 to 200 pixels")
    return sizes


def write_numbers(out, prefix, sizes, montserrat, latin_prefix):
    """<prefix>_numbers_<size>: large figures, falling back to the Latin 48 px
    font of `latin_prefix`. Returns the manifest's entry and its source's."""
    path = Path(montserrat) if montserrat else LVGL_MONTSERRAT
    if not path.is_file():
        raise SystemExit(f"make_ui_fonts: no Montserrat Medium at {path} (the SDK's LVGL submodule)")
    source = Source(path)
    chars = [c for c in NUMBER_CHARS if ord(c) in source.cmap]
    for size in sizes:
        drawn = source.at(size)
        glyphs = sorted((ord(c),) + render(source, drawn, c, size) for c in chars)
        kerns = kerning(source, chars, size)
        index = {g[0]: i + 1 for i, g in enumerate(glyphs)}
        kerns = {(index[ord(a)], index[ord(b)]): v for (a, b), v in kerns.items()}
        write_font(out, f"{prefix}_numbers_{size}", size, glyphs, line_metrics(source, glyphs, size), kerns,
                   f"{latin_prefix}_latin_48", "Montserrat Medium, large figures")
    entry = {"sizes": sizes, "characters": "".join(chars),
             "source": "sdk:third_party/lvgl" if not montserrat else path.name}
    return entry, (path.name, {"sha256": sha256(path), "revision": source.revision})


def set_source(prefix, about, latin_prefix=None, kit_set=False):
    """The set's C source; `latin_prefix`: the set whose Latin fonts and
    large digits it takes (the kit's); `kit_set`: also named as the kit's own
    set, which it replaces (--kit-set)."""
    latin_prefix = latin_prefix or prefix
    owner = {"latin": latin_prefix, **{face: prefix for face in FACES}}
    rows = []
    for face in owner:
        rows.append("        {" + ", ".join(f"&{owner[face]}_{face}_{size}" for size in SIZES) + "},")
    body = ["    {", *rows, "    },", f"    {{&lv_font_montserrat_48, &{latin_prefix}_code_{CODE_SIZE}}},", "};"]
    replacing = ["", f"/* The kit's own set too (--kit-set): {prefix} replaces libnbt-ui-fonts. */",
                 f"const nbt_ui_font_set {KIT_PREFIX} = {{", *body] if kit_set else []
    declarations = "\n".join(f"extern const lv_font_t {owner[face]}_{face}_{size};"
                             for face in owner for size in SIZES)
    return "\n".join([
        f"/* SPDX-License-Identifier: OFL-1.1\n * Generated by tools/make_ui_fonts.py: do not edit.\n"
        f" * {prefix}: {about}. */",
        '#include "nbt/ui/font_set.h"',
        "",
        declarations,
        f"extern const lv_font_t {latin_prefix}_code_{CODE_SIZE};",
        "",
        f"const nbt_ui_font_set {prefix} = {{",
        *body,
        *replacing,
        "",
    ])


KIT_PREFIX = "nbt_ui_fonts"
METRICS = ("line_height", "base_line", "cap_height", "x_height", "underline_position",
           "underline_thickness")


def kit_metrics(size):
    """The line of the kit's Latin font of `size`, which an application's
    CJK fonts share with --kit-latin."""
    source = (SDK / "ui" / "fonts" / f"{KIT_PREFIX}_latin_{size}.c").read_text(encoding="utf-8")
    values = {}
    for field in METRICS:
        match = re.search(rf"\.{field} = (-?\d+),", source)
        if not match:
            raise SystemExit(f"make_ui_fonts: no {field} in the kit's {KIT_PREFIX}_latin_{size}.c")
        values[field] = int(match.group(1))
    return values


def check(out, needs):
    """0 when the set in `out` has every character `needs` names."""
    try:
        manifest = json.loads((out / "glyphs.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SystemExit(f"make_ui_fonts: no set in {out}: {error}")
    if isinstance(manifest.get("latin"), dict):
        ranges = manifest["latin"]["ranges"]
        if any([low, high] not in ranges for low, high in LATIN_RANGES):
            print(f"make_ui_fonts: {out}: the Latin fonts lack the ranges added since: regenerate the set",
                  file=sys.stderr)
            return 1
    missing = {face: "".join(c for c in needs[face] if c not in manifest.get(face, "")) for face in FACES}
    missing = {face: chars for face, chars in missing.items() if chars}
    if missing:
        for face, chars in missing.items():
            print(f"make_ui_fonts: {out}: {FACES[face][0]} lacks {chars!r}", file=sys.stderr)
        print("make_ui_fonts: regenerate the set (its glyphs.json names the command's inputs)",
              file=sys.stderr)
        return 1
    print(f"make_ui_fonts: {out} has every character of the texts")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--montserrat", type=Path,
                        help="Montserrat-Medium.ttf (with --kit-latin: only for --numbers)")
    parser.add_argument("--cjk", type=Path, help="NotoSansCJK-Regular.ttc")
    parser.add_argument("--kit-latin", action="store_true",
                        help="only the CJK fonts: the Latin ones and the digits are the kit's")
    parser.add_argument("--check", action="store_true",
                        help="only check that the set in --out has the texts' characters")
    parser.add_argument("--catalog", type=Path, action="append", default=[],
                        help="an application's text catalog (tools/ui_text.py); repeatable")
    parser.add_argument("--chars", type=Path, action="append", default=[],
                        help="a UTF-8 file whose characters the CJK fonts also need; repeatable")
    parser.add_argument("--no-kit-texts", action="store_true",
                        help="without the kit's own texts (ui/text)")
    parser.add_argument("--latin-symbols", default="",
                        help="characters drawn from Noto Sans CJK JP in the Latin font (language names)")
    parser.add_argument("--numbers", type=number_sizes, default=[],
                        help="sizes of large figures, comma-separated (64,80): <prefix>_numbers_<size>")
    parser.add_argument("--prefix", help="C name of the set and its fonts' prefix")
    parser.add_argument("--kit-set", action="store_true",
                        help="also name the set nbt_ui_fonts: linked instead of libnbt-ui-fonts")
    parser.add_argument("--out", type=Path, required=True, help="the folder to write into")
    args = parser.parse_args()
    folders = ([] if args.no_kit_texts else [KIT_TEXT]) + args.catalog
    try:
        catalogs = [(folder, ui_text.load(folder)[0]) for folder in folders]
    except ui_text.CatalogError as error:
        raise SystemExit(f"make_ui_fonts: {error}")
    extra = "".join(path.read_text(encoding="utf-8") for path in args.chars)
    extra = "".join(c for c in extra if not c.isspace())
    needs = needed(catalogs, extra)
    if args.check:
        return check(args.out, needs)
    if not args.prefix or not args.cjk or not (args.montserrat or args.kit_latin):
        parser.error("--prefix, --cjk and --montserrat (or --kit-latin) are needed")
    if args.kit_set and (args.kit_latin or args.no_kit_texts or args.prefix == KIT_PREFIX):
        parser.error("--kit-set needs the set's own Latin fonts, the kit's texts and a prefix of its own")
    if args.kit_latin:
        if args.latin_symbols:
            parser.error("--latin-symbols needs Latin fonts of the set's own")
        return write_kit_latin(args, folders, needs)
    latin = Source(args.montserrat)
    faces = {face: Source(args.cjk, family) for face, (family, _) in FACES.items()}
    latin_chars = [chr(c) for low, high in LATIN_RANGES for c in range(low, high + 1) if c in latin.cmap]
    # What the screen's own texts draw with the Latin font: the line is measured over it, in the
    # languages there from the start, so that a new one moves no layout (its ą or Č reaches a pixel
    # or two beyond the line; LVGL's labels draw it).
    shown = {chr(c) for c in range(0x20, 0x7F)} | {c for _, texts in catalogs for code, entries in texts.items()
                                                   if code not in ui_text.OPTIONAL
                                                   for v in entries.values() for c in v if in_latin(c)}
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    symbols = args.latin_symbols
    for size in SIZES:
        drawn = latin.at(size)
        glyphs = [(ord(c),) + render(latin, drawn, c, size) for c in latin_chars]
        jp = faces["jp"].at(size)
        glyphs += [(ord(c),) + render(faces["jp"], jp, c, size) for c in symbols]
        glyphs.sort()
        cjk = {face: [(ord(c),) + render(source, source.at(size), c, size) for c in sorted(needs[face])]
               for face, source in faces.items()}
        measured = [g for g in glyphs if chr(g[0]) in shown or chr(g[0]) in symbols]
        metrics = line_metrics(latin, measured + cjk["sc"] + cjk["jp"], size)
        kerns = kerning(latin, latin_chars, size)
        index = {g[0]: i + 1 for i, g in enumerate(glyphs)}
        kerns = {(index[ord(a)], index[ord(b)]): v for (a, b), v in kerns.items()}
        about = "Montserrat Medium (Latin)" + (", Noto Sans CJK JP (symbols)" if symbols else "")
        write_font(out, f"{args.prefix}_latin_{size}", size, glyphs, metrics, kerns, None, about)
        for face in faces:
            write_font(out, f"{args.prefix}_{face}_{size}", size, cjk[face], metrics, {},
                       f"{args.prefix}_latin_{size}",
                       f"{FACES[face][0]}, the characters of the {FACES[face][1]} texts")
    drawn = latin.at(CODE_SIZE)
    code = [(ord(c),) + render(latin, drawn, c, CODE_SIZE) for c in CODE_CHARS]
    write_font(out, f"{args.prefix}_code_{CODE_SIZE}", CODE_SIZE, code, line_metrics(latin, code, CODE_SIZE),
               {}, None, "Montserrat Medium, digits for a large code")
    (out / f"{args.prefix}.c").write_text(
        set_source(args.prefix, "the fonts of one application", kit_set=args.kit_set), encoding="utf-8")
    numbers = (write_numbers(out, args.prefix, args.numbers, args.montserrat, args.prefix)
               if args.numbers else None)
    manifest = {
        "generator": "tools/make_ui_fonts.py",
        "prefix": args.prefix,
        "catalogs": [Path(f).as_posix() if f != KIT_TEXT else "sdk:ui/text" for f in folders],
        "sizes": list(SIZES),
        "code": {"size": CODE_SIZE, "characters": CODE_CHARS},
        "latin": {"ranges": [[a, b] for a, b in LATIN_RANGES], "symbols": symbols},
        **needs,
        "sources": {
            "Montserrat-Medium.ttf": {"sha256": sha256(args.montserrat), "revision": latin.revision},
            args.cjk.name: {"sha256": sha256(args.cjk),
                            "revision": {face: s.revision for face, s in faces.items()}},
        },
    }
    add_numbers(manifest, numbers)
    write_manifest(out, manifest)
    print(f"make_ui_fonts: {sum(map(len, needs.values()))} CJK characters; "
          f"{len(SIZES) * (1 + len(FACES)) + 1 + len(args.numbers)} fonts and the set {args.prefix} in {out}")
    return 0


def add_numbers(manifest, numbers):
    if numbers:
        entry, (name, source) = numbers
        manifest["numbers"] = entry
        manifest["sources"].setdefault(name, source)


def write_manifest(out, manifest):
    (out / "glyphs.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
    (out / "glyphs.json.license").write_text("SPDX-License-Identifier: OFL-1.1\n", encoding="utf-8")
    # The fonts' licences go with them (OFL-1.1: each copy carries the notices).
    for name in ("OFL-Montserrat.txt", "OFL-NotoSansCJK.txt"):
        source = SDK / "ui" / "fonts" / name
        if (out / name).resolve() != source.resolve():
            (out / name).write_bytes(source.read_bytes())


def write_kit_latin(args, folders, needs):
    """The CJK fonts alone, on the kit's Latin line, falling
    back to its Latin fonts."""
    if args.prefix == KIT_PREFIX:
        raise SystemExit(f"make_ui_fonts: --kit-latin needs a prefix other than {KIT_PREFIX}")
    faces = {face: Source(args.cjk, family) for face, (family, _) in FACES.items()}
    out = args.out
    out.mkdir(parents=True, exist_ok=True)
    for size in SIZES:
        metrics = kit_metrics(size)
        for face, source in faces.items():
            drawn = source.at(size)
            glyphs = [(ord(c),) + render(source, drawn, c, size) for c in sorted(needs[face])]
            write_font(out, f"{args.prefix}_{face}_{size}", size, glyphs, metrics, {},
                       f"{KIT_PREFIX}_latin_{size}",
                       f"{FACES[face][0]}, the characters of the {FACES[face][1]} texts")
    (out / f"{args.prefix}.c").write_text(
        set_source(args.prefix, "the CJK fonts of one application, the kit's Latin ones",
                   KIT_PREFIX), encoding="utf-8")
    numbers = (write_numbers(out, args.prefix, args.numbers, args.montserrat, KIT_PREFIX)
               if args.numbers else None)
    manifest = {
        "generator": "tools/make_ui_fonts.py --kit-latin",
        "prefix": args.prefix,
        "catalogs": [Path(f).as_posix() if f != KIT_TEXT else "sdk:ui/text" for f in folders],
        "sizes": list(SIZES),
        "latin": f"sdk:ui/fonts ({KIT_PREFIX})",
        **needs,
        "sources": {args.cjk.name: {"sha256": sha256(args.cjk),
                                    "revision": {face: s.revision for face, s in faces.items()}}},
    }
    add_numbers(manifest, numbers)
    write_manifest(out, manifest)
    print(f"make_ui_fonts: {sum(map(len, needs.values()))} CJK characters; "
          f"{len(SIZES) * len(FACES) + len(args.numbers)} fonts and the set {args.prefix} (the kit's Latin) in {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

# SPDX-License-Identifier: MPL-2.0
"""tools/make_ui_fonts.py: the coverage check an application's tests run, an
application's set on the kit's Latin fonts (--kit-latin) and its large
figures (--numbers)."""

import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/make_ui_fonts.py"
NOTO = Path(os.environ.get("NOTO_CJK", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"))
LANGS = ("en", "fr", "de", "it", "es", "zh", "ja", "cs", "pl", "pt", "ru", "ko", "zh-TW")


def catalog(folder, texts):
    folder.mkdir()
    for code in LANGS:
        (folder / f"{code}.txt").write_text(f"hello = {texts.get(code, 'Hello')}\n", encoding="utf-8")
    return folder


def run(*args):
    return subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True)


class CheckTest(unittest.TestCase):
    def test_the_kits_set_covers_its_texts(self):
        """The kit's and the libretro host's (retro/text): no emulator needs fonts of its own."""
        result = run("--check", "--catalog", ROOT / "retro/text", "--out", ROOT / "ui/fonts")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_a_character_the_set_lacks_fails_and_is_named(self):
        with tempfile.TemporaryDirectory() as tmp:
            texts = catalog(Path(tmp) / "text", {"zh": "你好", "ja": "設定"})
            result = run("--check", "--catalog", texts, "--out", ROOT / "ui/fonts")
            self.assertEqual(result.returncode, 1)
            self.assertIn("Noto Sans CJK SC lacks '你好'", result.stderr)
            self.assertNotIn("JP lacks", result.stderr)  # 設定 is one of the kit's

    def test_a_kit_set_needs_latin_fonts_of_its_own(self):
        result = run("--kit-latin", "--kit-set", "--cjk", NOTO, "--prefix", "demo_fonts", "--out", "unused")
        self.assertEqual(result.returncode, 2)
        self.assertIn("--kit-set needs", result.stderr)

    def test_a_kit_set_is_also_the_kits_own(self):
        spec = importlib.util.spec_from_file_location("make_ui_fonts", TOOL)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        source = tool.set_source("demo_fonts", "a test", kit_set=True)
        self.assertIn("const nbt_ui_font_set demo_fonts = {", source)
        self.assertIn("const nbt_ui_font_set nbt_ui_fonts = {", source)
        ours, kits = source.split("const nbt_ui_font_set demo_fonts = ")[1].split("const nbt_ui_font_set nbt_ui_fonts = ")
        self.assertEqual(ours[:ours.rindex("};") + 2], kits.strip())
        self.assertNotIn("nbt_ui_fonts", tool.set_source("demo_fonts", "a test"))

    def test_a_latin_text_outside_the_ranges_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            texts = catalog(Path(tmp) / "text", {"fr": "Γειά"})
            result = run("--check", "--catalog", texts, "--out", ROOT / "ui/fonts")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("outside the Latin ranges", result.stderr)


@unittest.skipUnless(NOTO.exists(), f"{NOTO} missing")
@unittest.skipUnless(importlib.util.find_spec("fontTools") and importlib.util.find_spec("PIL"),
                     "fontTools or Pillow missing")
class KitLatinTest(unittest.TestCase):
    def test_only_cjk_fonts_on_the_kits_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "fonts"
            texts = catalog(Path(tmp) / "text", {"zh": "你好", "ja": "こんにちは", "ko": "안녕", "zh-TW": "設定", "ru": "Привет", "cs": "Řidič"})
            result = run("--kit-latin", "--cjk", NOTO, "--catalog", texts, "--prefix", "demo_fonts",
                         "--out", out)
            self.assertEqual(result.returncode, 0, result.stderr)
            names = sorted(p.name for p in out.glob("*.c"))
            self.assertEqual(len(names), 25)  # 4 faces x 6 sizes, and the set
            self.assertFalse([n for n in names if "latin" in n or "code" in n], names)
            source = (out / "demo_fonts.c").read_text()
            self.assertIn("&nbt_ui_fonts_latin_14,", source)
            self.assertIn("&nbt_ui_fonts_code_96}", source)
            self.assertEqual(run("--check", "--catalog", texts, "--out", out).returncode, 0)

    def test_large_figures_at_the_applications_sizes(self):
        """From LVGL's Montserrat Medium: no font file besides Noto."""
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "fonts"
            texts = catalog(Path(tmp) / "text", {})
            result = run("--kit-latin", "--cjk", NOTO, "--catalog", texts, "--numbers", "80,64",
                         "--prefix", "demo_fonts", "--out", out)
            self.assertEqual(result.returncode, 0, result.stderr)
            for size in (64, 80):
                source = (out / f"demo_fonts_numbers_{size}.c").read_text()
                self.assertIn(f"const lv_font_t demo_fonts_numbers_{size} = {{", source)
                self.assertIn(".fallback = &nbt_ui_fonts_latin_48,", source)
                for char in "0", "9", ".", "%", "\u00b0", "D":
                    self.assertIn(f"/* U+{ord(char):04X} */", source)
                self.assertNotIn("/* U+0061 */", source)  # no lower case
            self.assertNotIn("numbers", (out / "demo_fonts.c").read_text())  # not in the set
            manifest = json.loads((out / "glyphs.json").read_text())
            self.assertEqual(manifest["numbers"]["sizes"], [64, 80])
            self.assertEqual(manifest["numbers"]["source"], "sdk:third_party/lvgl")
            self.assertIn("Montserrat-Medium.ttf", manifest["sources"])
            self.assertEqual(run("--check", "--catalog", texts, "--out", out).returncode, 0)

    def test_numbers_need_sizes(self):
        result = run("--kit-latin", "--cjk", NOTO, "--numbers", "big", "--prefix", "demo_fonts",
                     "--out", "unused")
        self.assertEqual(result.returncode, 2)
        self.assertIn("sizes in pixels", result.stderr)

    def test_the_kits_own_texts_give_the_kits_own_fonts(self):
        """Same glyphs, same line: only the names differ."""
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            result = run("--kit-latin", "--cjk", NOTO, "--catalog", ROOT / "retro/text", "--prefix", "demo_fonts",
                         "--out", out)
            self.assertEqual(result.returncode, 0, result.stderr)
            for name in ("sc_14", "jp_48", "kr_24", "tc_36"):
                ours = (out / f"demo_fonts_{name}.c").read_text().replace("demo_fonts_", "nbt_ui_fonts_")
                self.assertEqual(ours, (ROOT / f"ui/fonts/nbt_ui_fonts_{name}.c").read_text(), name)


if __name__ == "__main__":
    unittest.main()

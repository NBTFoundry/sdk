# SPDX-License-Identifier: MPL-2.0
"""tools/make_ui_fonts.py: the coverage check an application's tests run, and
an application's set on the kit's Latin fonts (--kit-latin)."""

import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/make_ui_fonts.py"
NOTO = Path(os.environ.get("NOTO_CJK", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"))
LANGS = ("en", "fr", "de", "it", "es", "zh", "ja")


def catalog(folder, texts):
    folder.mkdir()
    for code in LANGS:
        (folder / f"{code}.txt").write_text(f"hello = {texts.get(code, 'Hello')}\n", encoding="utf-8")
    return folder


def run(*args):
    return subprocess.run([sys.executable, str(TOOL), *map(str, args)], capture_output=True, text=True)


class CheckTest(unittest.TestCase):
    def test_the_kits_set_covers_its_texts(self):
        result = run("--check", "--out", ROOT / "ui/fonts")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_a_character_the_set_lacks_fails_and_is_named(self):
        with tempfile.TemporaryDirectory() as tmp:
            texts = catalog(Path(tmp) / "text", {"zh": "你好", "ja": "設定"})
            result = run("--check", "--catalog", texts, "--out", ROOT / "ui/fonts")
            self.assertEqual(result.returncode, 1)
            self.assertIn("Noto Sans CJK SC lacks '你好'", result.stderr)
            self.assertNotIn("JP lacks", result.stderr)  # 設定 is one of the kit's

    def test_a_latin_text_outside_the_ranges_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            texts = catalog(Path(tmp) / "text", {"fr": "Привет"})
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
            texts = catalog(Path(tmp) / "text", {"zh": "你好", "ja": "こんにちは"})
            result = run("--kit-latin", "--cjk", NOTO, "--catalog", texts, "--prefix", "demo_fonts",
                         "--out", out)
            self.assertEqual(result.returncode, 0, result.stderr)
            names = sorted(p.name for p in out.glob("*.c"))
            self.assertEqual(len(names), 13)  # 2 faces x 6 sizes, and the set
            self.assertFalse([n for n in names if "latin" in n or "code" in n], names)
            source = (out / "demo_fonts.c").read_text()
            self.assertIn("&nbt_ui_fonts_latin_14,", source)
            self.assertIn("&nbt_ui_fonts_code_96}", source)
            self.assertEqual(run("--check", "--catalog", texts, "--out", out).returncode, 0)

    def test_the_kits_own_texts_give_the_kits_own_fonts(self):
        """Same glyphs, same line: only the names differ."""
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            result = run("--kit-latin", "--cjk", NOTO, "--prefix", "demo_fonts", "--out", out)
            self.assertEqual(result.returncode, 0, result.stderr)
            for name in ("sc_14", "jp_48"):
                ours = (out / f"demo_fonts_{name}.c").read_text().replace("demo_fonts_", "nbt_ui_fonts_")
                self.assertEqual(ours, (ROOT / f"ui/fonts/nbt_ui_fonts_{name}.c").read_text(), name)


if __name__ == "__main__":
    unittest.main()

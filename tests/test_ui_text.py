# SPDX-License-Identifier: MPL-2.0
"""tools/ui_text.py on catalogs with and without the optional languages."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import ui_text  # noqa: E402

FIRST = [code for code in ui_text.LANGUAGES if code not in ui_text.OPTIONAL]


class UiTextTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        (self.dir / "text").mkdir()
        for code in FIRST:
            self.write(code, f"hello = hello {code}\n")

    def write(self, code, text):
        (self.dir / "text" / f"{code}.txt").write_text(text, encoding="utf-8")

    def run_tool(self, *extra):
        return subprocess.run([sys.executable, str(ROOT / "tools/ui_text.py"), "--catalog", str(self.dir / "text"),
                               "--header", str(self.dir / "t.hpp"), "--source", str(self.dir / "t.cpp"),
                               "--namespace", "probe", *extra], capture_output=True, text=True)

    def test_seven_languages_still_build(self):
        # A catalog from before 0.27.0: the later languages show English.
        self.assertEqual(self.run_tool().returncode, 0)
        source = (self.dir / "t.cpp").read_text(encoding="ascii")
        for code in FIRST:
            self.assertIn(f'"hello {code}"', source)
        self.assertEqual(source.count('""'), len(ui_text.OPTIONAL))
        self.assertEqual(self.run_tool("--check").returncode, 0)

    def test_all_needs_every_language(self):
        result = self.run_tool("--all")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cs.txt", result.stdout + result.stderr)
        for code in ui_text.OPTIONAL:
            self.write(code, f"hello = hello {code}\n")
        self.assertEqual(self.run_tool("--all").returncode, 0)
        self.assertIn('"hello zh-TW"', (self.dir / "t.cpp").read_text(encoding="ascii"))

    def test_an_optional_file_is_checked_like_the_others(self):
        self.write("ru", "other = нет\n")
        self.assertNotEqual(self.run_tool().returncode, 0)

    def test_a_first_language_is_never_optional(self):
        (self.dir / "text" / "ja.txt").unlink()
        self.assertNotEqual(self.run_tool().returncode, 0)


if __name__ == "__main__":
    unittest.main()

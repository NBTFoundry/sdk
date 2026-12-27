# SPDX-License-Identifier: MPL-2.0
"""Exercise the offline writer through its file interface."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from struct import pack, pack_into


TOOL = Path(__file__).resolve().parents[1] / "tools/nvuc.py"


class NvucTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "input.shd"
        self.output = self.root / "output.shd"
        self.directory = self.root / "sections"
        self.manifest = self.directory / "shader.json"
        # A synthetic vertex container. Its data offsets use a different order
        # from its section table and an empty section carries metadata words.
        self.fixture = (
            pack("<4s7I", b"NVuc", 1, 0x60003, 0x500006, 0x20001, 0, 160, 0)
            + pack("<8I", 1, 4, 144, 0, 0, 0, 0, 0)
            + pack("<8I", 0x23, 0, 0, 0, 5, 0, 0, 0)
            + pack("<8I", 0x2B, 3, 128, 0, 1, 0, 0, 0)
            + b"abc" + bytes(13) + b"\x01\x02\x03\x04" + bytes(12)
        )
        self.source.write_bytes(self.fixture)

    def tool(self, *args, check=True):
        return subprocess.run([sys.executable, "-B", TOOL, *args], check=check,
                              text=True, capture_output=True)

    def test_round_trip_preserves_table_order_words_and_padding(self):
        self.tool("unpack", self.source, self.directory)
        spec = json.loads(self.manifest.read_text())
        self.assertEqual(spec["stage"], "vertex")
        self.assertEqual(spec["payload_order"], [0x2B, 1])
        self.assertEqual(spec["sections"][1]["words"], [0, 5, 0, 0, 0])
        self.assertNotIn("file", spec["sections"][1])
        self.tool("pack", self.manifest, self.output)
        self.assertEqual(self.output.read_bytes(), self.fixture)

    def test_new_fragment_and_same_size_instruction_replacement(self):
        self.directory.mkdir()
        code = self.directory / "code.bin"
        code.write_bytes(bytes.fromhex("010000f0810700e0"))
        self.manifest.write_text(json.dumps({
            "stage": "fragment",
            "sections": [{"type": 1, "file": "code.bin"}],
        }))
        self.tool("pack", self.manifest, self.output)
        expected = (pack("<4s7I", b"NVuc", 1, 0x60001, 0x500006, 0x20002, 0, 80, 0)
                    + pack("<8I", 1, 8, 64, 0, 0, 0, 0, 0)
                    + code.read_bytes() + bytes(8))
        self.assertEqual(self.output.read_bytes(), expected)

        extracted = self.root / "extracted"
        self.tool("unpack", self.output, extracted)
        replacement = b"\x01\x80\x00\x10\x03\x00\x80\x3f"
        (extracted / "section-01.bin").write_bytes(replacement)
        modified = self.root / "modified.shd"
        self.tool("pack", extracted / "shader.json", modified)
        self.assertEqual(modified.read_bytes(), expected[:64] + replacement + expected[72:])

    def test_unpacked_layout_rejects_resized_section(self):
        self.tool("unpack", self.source, self.directory)
        (self.directory / "section-01.bin").write_bytes(bytes(8))
        result = self.tool("pack", self.manifest, self.output, check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("changed size", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_bad_offsets_and_nonzero_padding(self):
        for offset, value in ((40, 128), (132, 7)):
            with self.subTest(offset=offset):
                blob = bytearray(self.fixture)
                pack_into("<I", blob, offset, value)
                self.source.write_bytes(blob)
                result = self.tool("unpack", self.source, self.directory, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("invalid offset, length or padding", result.stderr)
                self.assertFalse(self.directory.exists())

    def test_pack_refuses_to_overwrite_a_file(self):
        self.tool("unpack", self.source, self.directory)
        self.output.write_bytes(b"existing data")
        result = self.tool("pack", self.manifest, self.output, check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_bytes(), b"existing data")


if __name__ == "__main__":
    unittest.main()

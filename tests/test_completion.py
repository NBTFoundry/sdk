# SPDX-License-Identifier: MPL-2.0
"""Exercise completion syscall failures without changing the host clock."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class CompletionTest(unittest.TestCase):
    def test_deadlines_and_errors(self):
        with tempfile.TemporaryDirectory(prefix="nbt-completion-") as temp:
            binary = Path(temp) / "completion-test"
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "c++")), "-std=c++11",
                "-Wall", "-Wextra", "-fno-exceptions", "-fno-rtti", "-pthread",
                "-I" + str(ROOT / "include"), str(ROOT / "tests/completion_test.cpp"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([binary], check=True, timeout=5)

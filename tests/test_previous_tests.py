# SPDX-License-Identifier: MPL-2.0
"""tools/previous_tests.py on a small repository: a test edited to hide what broke still fails."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / "tools" / "previous_tests.py"


class PreviousTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "sibling").mkdir()
        (self.root / "sibling/there").touch()
        self.repo = self.root / "app"
        (self.repo / "tests").mkdir(parents=True)
        self.git("init", "-q", "-b", "main")
        self.write("Makefile", "test:\n\ttest -e ../sibling/there\n\tsh tests/check.sh\n")
        self.write("answer", "yes\n")
        self.write("tests/check.sh", 'test "$(cat answer)" = yes\n')
        self.commit()
        self.git("tag", "v0.9.0")
        self.write("other", "")
        self.commit()
        self.git("tag", "-a", "-m", "release", "v0.10.0")

    def git(self, *args):
        env = dict(os.environ, GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_SYSTEM="/dev/null")
        subprocess.run(["git", "-C", self.repo, "-c", "user.name=t", "-c", "user.email=t@example.org", *args],
                       check=True, capture_output=True, env=env)

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "change")

    def write(self, name, text):
        (self.repo / name).parent.mkdir(exist_ok=True)
        (self.repo / name).write_text(text)

    def run_tool(self, *args, repo=None):
        # Under `make test`: that make's flags and variables are not this one's.
        env = {name: value for name, value in os.environ.items() if not name.startswith(("MAKE", "MFLAGS"))}
        done = subprocess.run([sys.executable, TOOL, "--base", self.root, *args], cwd=repo or self.repo, env=env,
                              capture_output=True, text=True, check=False)
        return done.returncode, done.stdout + done.stderr

    def break_it(self):
        self.write("answer", "no\n")
        self.write("tests/check.sh", 'test "$(cat answer)" = no\n')
        self.commit()

    def test_a_test_edited_with_the_code_does_not_hide_the_regression(self):
        self.break_it()
        subprocess.run(["make", "-C", self.repo, "test"], check=True, capture_output=True)
        status, output = self.run_tool()
        self.assertEqual(status, 1, output)
        self.assertIn("app against the tests of v0.10.0; 1 changed since: tests/check.sh", output)
        self.assertIn("a regression", output)

    def test_one_named_test_of_a_c_file_brings_the_new_file_and_of_a_python_file_does_not(self):
        self.break_it()
        self.git("mv", "tests/check.sh", "tests/check.c")
        self.write("Makefile", "test:\n\tsh tests/check.c\n")
        self.write("release/changed-tests.txt", "v0.10.0 tests/check.c::test_answer: the answer is no now\n")
        self.commit()
        # v0.10.0 had no tests/check.c: one more release, which has it with the old answer.
        self.write("answer", "yes\n")
        self.write("tests/check.c", 'test "$(cat answer)" = yes\n')
        self.write("tests/check.py", "old\n")
        self.write("Makefile", "test:\n\tsh tests/check.c\n\tgrep -q old tests/check.py\n")
        self.commit()
        self.git("tag", "v0.11.0")
        self.write("answer", "no\n")
        self.write("tests/check.c", 'test "$(cat answer)" = no\n')
        self.write("tests/check.py", "new\n")
        self.write("release/changed-tests.txt", "v0.11.0 tests/check.c::test_answer: the answer is no now\n"
                   "v0.11.0 tests/check.py::Checks.test_answer: left out by the test runner\n")
        self.commit()
        status, output = self.run_tool()
        self.assertEqual(status, 0, output)
        self.assertIn("MEANT TO CHANGE tests/check.c::test_answer", output)

    def test_a_meant_change_is_named_for_that_release_only(self):
        self.break_it()
        self.write("release/changed-tests.txt", "# what changed\nv0.10.0 tests/check.sh: the answer is no now\n")
        self.commit()
        status, output = self.run_tool()
        self.assertEqual(status, 0, output)
        self.assertIn("MEANT TO CHANGE tests/check.sh: the answer is no now", output)
        self.write("release/changed-tests.txt", "v0.9.0 tests/check.sh: the answer is no now\n")
        self.commit()
        self.assertEqual(self.run_tool()[0], 1)

    def test_the_release_being_made_is_compared_with_the_one_before(self):
        self.break_it()
        self.git("tag", "v0.11.0")
        status, output = self.run_tool()
        self.assertEqual(status, 1, output)
        self.assertIn("tests of v0.10.0", output)

    def test_a_shallow_clone_fetches_the_last_release(self):
        self.break_it()
        subprocess.run(["git", "clone", "-q", "--depth", "1", "--no-tags", self.repo.as_uri(), self.root / "clone"],
                       check=True, capture_output=True)
        status, output = self.run_tool("--fetch", repo=self.root / "clone")
        self.assertEqual(status, 1, output)
        self.assertIn("clone against the tests of v0.10.0; 1 changed since", output)

    def test_a_repository_without_make(self):
        self.assertEqual(self.run_tool("--run", "sh tests/check.sh")[0], 0)
        self.break_it()
        self.assertEqual(self.run_tool("--run", "sh tests/check.sh")[0], 1)

    def test_a_full_clone_keeps_its_history(self):
        self.break_it()
        subprocess.run(["git", "clone", "-q", self.repo.as_uri(), self.root / "clone"], check=True, capture_output=True)
        self.assertEqual(self.run_tool("--fetch", repo=self.root / "clone")[0], 1)
        count = subprocess.run(["git", "-C", self.root / "clone", "rev-list", "--count", "HEAD"], check=True,
                               capture_output=True, text=True).stdout.strip()
        self.assertEqual(count, "3")

    def test_a_repository_without_a_release_passes(self):
        self.git("tag", "-d", "v0.9.0", "v0.10.0")
        self.assertEqual(self.run_tool()[0], 0)


if __name__ == "__main__":
    unittest.main()

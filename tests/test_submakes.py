# SPDX-License-Identifier: MPL-2.0
"""nbt-sdk.mk's sub-makes: an application's make -j runs its nbt-sdk-* targets
at once, each an SDK make into the same build folder. Two that are not ordered
must build no file in common: both writing one object or library breaks the
build now and then (PCSX's make test, 2026-12-09)."""

import itertools
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MK = ROOT / "nbt-sdk.mk"


# Files replaced whole, which two sub-makes may both write: the GL stream
# (tools/gen_gl_stream.py) and the build stamps (nbt-stamp.mk).
def replaced_whole(path):
    return path.startswith("gl-stream/") or path.endswith(".stamp")


def submakes():
    """{target: (SDK goals, targets it waits for)} from nbt-sdk.mk, with the
    application's check-static-init, which runs the SDK's."""
    text = MK.read_text()
    found = {}
    for name, prereqs, goals in re.findall(
            r"^(nbt-sdk-[\w-]+):([^\n=]*)\n\t\+@\$\(NBT_SDK_MAKE\) ([^\n]+)$", text, re.M):
        found[name] = (goals.split(), set(prereqs.replace("|", " ").split()))
    waits = re.search(r"^check-static-init:([^\n=]*)$", text, re.M)
    found["check-static-init"] = (["check-static-init"],
                                  set(waits.group(1).replace("|", " ").split()) if waits else set())
    return found


def before(found, name):
    """Every target that finishes before name starts."""
    seen, todo = set(), list(found[name][1])
    while todo:
        target = todo.pop()
        if target in found and target not in seen:
            seen.add(target)
            todo.extend(found[target][1])
    return seen


def built(goals, build_dir, cpu):
    """The files the SDK's make would build for goals into an empty build_dir,
    for QNX_CPU cpu (NBT Evo's armle-v7 or the original NBT's x86)."""
    env = dict(os.environ, LC_ALL="C")
    run = subprocess.run(["make", "-n", "-d", "-C", str(ROOT), "BUILD_DIR=" + build_dir,
                          "QNX_CPU=" + cpu, *goals],
                         capture_output=True, text=True, env=env)
    if run.returncode:
        raise RuntimeError(run.stdout[-2000:] + run.stderr[-2000:])
    files = set()
    for path in re.findall(r"Must remake target '([^']+)'", run.stdout):
        if path.startswith(build_dir + "/"):
            relative = path[len(build_dir) + 1:]
            if not replaced_whole(relative):
                files.add(relative)
    return files


class SubmakeTest(unittest.TestCase):
    def test_unordered_submakes_build_no_file_in_common(self):
        found = submakes()
        self.assertIn("nbt-sdk-host", found)
        self.assertIn("nbt-sdk-host", before(found, "check-static-init"))
        files = {}
        for cpu in ("armle-v7", "x86"):
            with tempfile.TemporaryDirectory(prefix="nbt-submakes-") as temp:
                try:
                    files[cpu] = {name: built(goals, temp, cpu) for name, (goals, _) in found.items()}
                except RuntimeError as error:
                    if "No NBT toolchain" in str(error):
                        self.skipTest("no NBT toolchain: make toolchain")
                    raise
        # A sub-make may have nothing to build for one unit (OpenH264 is the
        # original NBT's only), never for both.
        for name in found:
            self.assertTrue(files["armle-v7"][name] or files["x86"][name], "make -n %s builds nothing" % name)
        for cpu, by_name in files.items():
            for a, b in itertools.combinations(sorted(found), 2):
                if a in before(found, b) or b in before(found, a):
                    continue
                common = sorted(by_name[a] & by_name[b])
                self.assertFalse(common, "%s and %s both build %s (%s)" % (a, b, ", ".join(common[:5]), cpu))

if __name__ == "__main__":
    unittest.main()

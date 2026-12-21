# SPDX-License-Identifier: MPL-2.0
"""Drawing by the CPU, as on the original NBT, on the desktop under Xvfb
(NBT_VIDEO_CPU, NBT_VIDEO_CPU_LOG): the kit's pages, the kit and the frontend
overlay over a picture (tests/cpu_app.cpp) and the libretro host's game
(tests/fake_core.c, a still game) must give the frames of tests/cpu_frames.txt,
those the QNX 6.5 VM gives (make vm-cpu)."""

import os
import re
import select
import shutil
import subprocess
import tempfile
import time
import unittest

HERE = os.path.dirname(__file__)
BUILD_DIR = os.environ.get("NBT_SDK_BUILD_DIR", os.path.join(HERE, "..", "build"))
FRAME = re.compile(rb"video: cpu frame \d+ (\d+x\d+) sum ([0-9a-f]{8})")


def expected():
    out = {}
    with open(os.path.join(HERE, "cpu_frames.txt")) as f:
        for line in f:
            line = line.split("#", 1)[0].split()
            if len(line) == 3:
                out[line[0]] = (line[1], line[2])
    return out


def xvfb():
    r, w = os.pipe()
    proc = subprocess.Popen(
        ["Xvfb", "-displayfd", str(w), "-screen", "0", "1024x768x24", "-nolisten", "tcp"],
        pass_fds=(w,), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.close(w)
    number = b""
    while not number.endswith(b"\n"):
        ready, _, _ = select.select([r], [], [], 10)
        chunk = os.read(r, 1) if ready else b""
        if not chunk:
            break
        number += chunk
    os.close(r)
    return proc, ":" + number.decode().strip()


@unittest.skipUnless(shutil.which("Xvfb"), "needs Xvfb")
class CpuFramesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.want = expected()
        cls.server, cls.display = xvfb()

    @classmethod
    def tearDownClass(cls):
        cls.server.terminate()
        cls.server.wait()

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="nbt-cpu-")
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def frames(self, name, args, size, total):
        """Runs the program until its frame has the sum; returns its last."""
        env = {k: v for k, v in os.environ.items() if not k.startswith("NBT_")}
        env.update({"DISPLAY": self.display, "NBT_VIDEO_CPU": "800x480", "NBT_VIDEO_CPU_LOG": "1",
                    "NBT_MOTION": "off", "NBT_DATA_DIR": self.tmp, "NBT_FILES_DIR": self.tmp})
        proc = subprocess.Popen([os.path.join(BUILD_DIR, name), *args], env=env,
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        last, buf, deadline = None, b"", time.monotonic() + 10
        try:
            while last != (size, total) and time.monotonic() < deadline:
                ready, _, _ = select.select([proc.stderr], [], [], 0.5)
                chunk = os.read(proc.stderr.fileno(), 4096) if ready else b""
                if ready and not chunk:
                    break
                buf += chunk
                for m in FRAME.finditer(buf):
                    last = (m.group(1).decode(), m.group(2).decode())
                buf = buf[buf.rfind(b"\n") + 1:]
        finally:
            proc.terminate()
            proc.wait(10)
            proc.stderr.close()
        return last

    def check(self, screen, name, args):
        size, total = self.want[screen]
        self.assertEqual(self.frames(name, args, size, total), (size, total), screen)

    def test_an_emulator_frame_with_a_notice_and_the_frame_rate(self):
        self.check("over", "cpu-app", ["--screen", "over"])

    def test_a_turned_frame_under_a_dimmed_menu(self):
        self.check("dim", "cpu-app", ["--screen", "dim"])

    def test_the_frontend_overlay_in_the_application_picture(self):
        self.check("overlay", "cpu-app", ["--screen", "overlay"])

    def test_a_page_of_the_kit(self):
        self.check("page", "cpu-app", ["--screen", "page"])

    def test_the_application_lvgl_objects(self):
        self.check("surface", "cpu-app", ["--screen", "surface"])

    def test_the_libretro_host_game(self):
        with open(os.path.join(self.tmp, "Still.fake"), "wb") as f:
            f.write(b"STILL GAME")
        self.check("retro", "nbt-retro-fake", ["--game", "Still.fake"])


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""A frame the runner's fake video dumped (NBT_RUNNER_FAKE_VIDEO_DUMP, runner/fake_gl.c)
from a log, as a PPM picture: fake_video_dump.py LOG OUT.ppm"""
import re
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    size, rows = None, []
    with open(sys.argv[1], errors="replace") as f:
        for line in f:
            m = re.search(r"fake-video: dump (\d+) (\d+)x(\d+)\s*$", line)
            if m:
                size, rows = (int(m.group(2)), int(m.group(3))), []
                continue
            m = re.search(r"fake-video: dump ([0-9a-f]+)\s*$", line)
            if m and size:
                rows.append(bytes.fromhex(m.group(1)))
    if not size or not rows:
        sys.exit("no dumped frame in " + sys.argv[1])
    w, h = size
    with open(sys.argv[2], "wb") as out:
        out.write(b"P6\n%d %d\n255\n" % (w, len(rows)))
        for row in rows:
            out.write(row[:3 * w].ljust(3 * w, b"\0"))


if __name__ == "__main__":
    main()

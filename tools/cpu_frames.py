#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Check the frames drawn by the CPU (the original NBT) against
tests/cpu_frames.txt: each line "<screen> <W>x<H> <sum>".

  cpu_frames.py <expected> <vm-log>   (make vm-cpu)

The VM runs each screen of the file in order, as a module then as a guest;
each run ends with nbt-runner's fake video line "fake-video: closed: N frames
from the CPU, last WxH sum X", whose last frame must be the expected one."""

import re
import sys


def expected(path):
    """{screen: "WxH sum"} from the file, in its order."""
    out = {}
    with open(path) as f:
        for line in f:
            line = line.split("#", 1)[0].split()
            if len(line) == 3:
                out[line[0]] = "%s sum %s" % (line[1], line[2])
    return out


def closed(log):
    """The "WxH sum X" of each run, in the log's order."""
    line = re.compile(r"fake-video: closed: \d+ frames from the CPU, last (\d+x\d+ sum [0-9a-f]{8})")
    return [m.group(1) for m in line.finditer(log)]


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    want = expected(argv[1])
    with open(argv[2], errors="replace") as f:
        seen = closed(f.read())
    runs = [(screen, form) for screen in want for form in ("module", "guest")]
    failed = 0
    for i, (screen, form) in enumerate(runs):
        got = seen[i] if i < len(seen) else None
        ok = got == want[screen]
        failed += not ok
        print("%s %s %s: %s" % ("ok  " if ok else "FAIL", screen, form, got or "no frame"))
    if len(seen) != len(runs):
        print("FAIL %d runs closed a window, %d expected" % (len(seen), len(runs)))
    if failed or len(seen) != len(runs):
        sys.exit("cpu-frames: the frames differ from %s" % argv[1])
    print("cpu-frames: %d frames as %s" % (len(seen), argv[1]))

if __name__ == "__main__":
    main(sys.argv)

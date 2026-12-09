#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The UI kit's page digests from a QNX 6.5 VM log (make vm-ui) against the
desktop's: each run, in the order they ran (a page seen again starts the
next), must have them all, equal.

  ui_digests.py DESKTOP_DIGESTS VM_LOG RUN...
"""
import re
import sys


def pages(lines):
    found = {}
    for line in lines:
        m = re.search(r"ui page (\S+) ([0-9a-f]{8})", line)
        if m:
            found[m.group(1)] = m.group(2)
    return found


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    with open(sys.argv[1]) as f:
        desktop = pages(f)
    with open(sys.argv[2], errors="replace") as f:
        log = f.read().splitlines()
    names = sys.argv[3:]
    runs = [{}]
    for line in log:
        m = re.search(r"ui page (\S+) ([0-9a-f]{8})", line)
        if not m:
            continue
        if m.group(1) in runs[-1]:
            runs.append({})
        runs[-1][m.group(1)] = m.group(2)
    status = 0
    for i, run in enumerate(names):
        vm = runs[i] if i < len(runs) else {}
        missing = sorted(set(desktop) - set(vm))
        differ = sorted(p for p in desktop if p in vm and vm[p] != desktop[p])
        for p in differ:
            print("%s: %s %s, desktop %s" % (run, p, vm[p], desktop[p]))
        if missing:
            print("%s: %d page(s) missing, first %s" % (run, len(missing), missing[0]))
        if missing or differ:
            status = 1
        else:
            print("%s: %d pages, the desktop's digests" % (run, len(vm)))
    sys.exit(status)


if __name__ == "__main__":
    main()

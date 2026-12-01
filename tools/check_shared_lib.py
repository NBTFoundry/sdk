#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Check a shared library built for the head unit's QNX 6.5 loader (dlopen):

- an ELF shared object (ET_DYN) without text relocations;
- no .init_array, .ctors or DT_INIT_ARRAY: nothing runs when it loads;
- it exports at least one symbol, and only names starting with a prefix
  given with --exports (a version script keeps the rest local).

Usage: check_shared_lib.py --readelf PATH --nm PATH --exports PREFIX [--exports PREFIX]... library
"""
import argparse
import re
import subprocess
import sys


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--readelf", required=True)
    parser.add_argument("--nm", required=True)
    parser.add_argument("--exports", action="append", required=True)
    parser.add_argument("library")
    args = parser.parse_args()
    errors = []
    header = run(args.readelf, "-W", "-h", args.library)
    if not re.search(r"Type:\s+DYN", header):
        errors.append("not a shared object")
    sections = run(args.readelf, "-W", "-S", args.library)
    for name in (".init_array", ".ctors"):
        if re.search(r"\s%s\s" % re.escape(name), sections):
            errors.append("has %s: code would run when it loads" % name)
    dynamic = run(args.readelf, "-W", "-d", args.library)
    for tag in ("TEXTREL", "INIT_ARRAY"):
        if re.search(r"\(%s\)" % tag, dynamic):
            errors.append("has DT_%s" % tag)
    exported = [line.split()[-1] for line in run(args.nm, "-D", "--defined-only", args.library).splitlines()
                if line.strip()]
    if not exported:
        errors.append("exports nothing")
    for name in exported:
        if not name.startswith(tuple(args.exports)):
            errors.append("exports %s" % name)
    if errors:
        for error in errors:
            print("%s: %s" % (args.library, error), file=sys.stderr)
        return 1
    print("OK: %s exports %d symbols (%s), nothing runs at load" % (args.library, len(exported),
                                                                     ", ".join(args.exports)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

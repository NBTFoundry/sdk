#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The last release's tests against this code: what worked must still work.

    python3 ../sdk/tools/previous_tests.py [--tag vX.Y.Z] [--fetch] [--base DIR] [--run COMMAND | make arguments...]

CI runs it on every push and before every release is signed (.github/actions/previous-tests);
run it in a repository before landing. A change can edit the test that would have caught
what it breaks; the last release's copy of that test still knows. The repository is mirrored
into a temporary folder (links, its siblings too, so ../sdk resolves) with the tests/ of the
last release (the highest v* tag that is not this commit's own), and `make test` runs there with a build folder of its own.

A failure is a regression, unless the change was meant: then the file is named in
release/changed-tests.txt, one line each, good for that one release only:

    v0.56.0 tests/test_display_probe.py: the probe no longer shows an unposted window

Those files run in their new version. The lines are printed at the end: they belong in the
release proposal, since each is something the last release did and this one does not.
"""
import argparse
import io
import os
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

LINE = re.compile(r"(v\S+)\s+(tests/\S+):\s+(\S.*)")


def git(repo, *args, binary=False):
    done = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, check=False)
    if done.returncode:
        sys.exit(f"previous_tests: git {' '.join(args)}: {done.stderr.decode().strip()}")
    return done.stdout if binary else done.stdout.decode().strip()


VERSION = re.compile(r"v(\d+)\.(\d+)\.(\d+)")


def last_release(repo, fetch):
    """The highest vX.Y.Z tag that is not this commit's own; `fetch`: asked of origin (a shallow clone)."""
    # Changes on top of a release's commit are compared with that release.
    changed = git(repo, "status", "--porcelain", "--untracked-files=no")
    head = "" if changed else git(repo, "rev-parse", "HEAD")
    if fetch:
        lines = [line.split() for line in git(repo, "ls-remote", "--tags", "origin").splitlines()]
        at = {ref.removeprefix("refs/tags/"): commit for commit, ref in lines}
        # An annotated tag's commit is its ^{} line.
        found = {name: at.get(name + "^{}", commit) for name, commit in at.items()}
    else:
        found = {name: git(repo, "rev-parse", name + "^{commit}") for name in git(repo, "tag", "-l", "v*").split()}
    found = [name for name, commit in found.items() if VERSION.fullmatch(name) and commit != head]
    if not found:
        return None
    tag = max(found, key=lambda name: [int(part) for part in VERSION.fullmatch(name).groups()])
    if fetch:
        # Only a shallow clone stays one: --depth would cut a full one's history.
        depth = ["--depth", "1"] if git(repo, "rev-parse", "--is-shallow-repository") == "true" else []
        git(repo, "fetch", "--quiet", *depth, "origin", f"+refs/tags/{tag}:refs/tags/{tag}")
    return tag


def meant(repo, tag):
    """{file: reason} of release/changed-tests.txt for `tag`."""
    path = repo / "release" / "changed-tests.txt"
    found = {}
    for number, line in enumerate(path.read_text().splitlines() if path.exists() else [], 1):
        if not line.strip() or line.startswith("#"):
            continue
        match = LINE.fullmatch(line.strip())
        if not match:
            sys.exit(f"{path}:{number}: not '<tag> tests/<file>: <reason>'")
        if match[1] == tag:
            found[match[2]] = match[3]
    return found


def mirror(repo, tag, allowed, root):
    """`repo` linked into `root`, tests/ as at `tag`; the changed files it brought back."""
    for sibling in repo.parent.iterdir():
        if sibling.name != repo.name and not sibling.name.startswith("."):
            (root / sibling.name).symlink_to(sibling.resolve())
    copy = root / repo.name
    copy.mkdir()
    for entry in repo.iterdir():
        if entry.name not in ("tests", "build"):
            (copy / entry.name).symlink_to(entry.resolve() if entry.is_symlink() else entry)
    with tarfile.open(fileobj=io.BytesIO(git(repo, "archive", tag, "tests", binary=True))) as old:
        old.extractall(copy, filter="data")
    # The new version of what a release meant to change, and the sources the
    # Makefile builds by name that the last release did not have.
    # A line that names one test of a C or C++ file (tests/<file>::<test>) brings
    # the file's new version: its tests cannot be left out one by one, and the
    # repository's own gate checks that the file's other tests are unchanged. A
    # Python test named so is left out by the repository's test runner.
    whole = {key.split("::")[0] for key in allowed if "::" in key and not key.split("::")[0].endswith(".py")}
    for name in git(repo, "ls-files", "-co", "--exclude-standard", "tests").splitlines():
        target = copy / name
        if (repo / name).is_file() and (name in allowed or name in whole
                                        or (not target.exists() and not name.endswith(".py"))):
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(repo / name, target)
    changed = git(repo, "diff", "--name-only", "--diff-filter=MD", tag, "--", "tests").splitlines()
    return copy, [name for name in changed if name not in allowed]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tag", help="the release to compare with (default: the last release)")
    parser.add_argument("--fetch", action="store_true", help="ask origin for the last release's tag")
    parser.add_argument("--base", help="where the temporary folder goes (default: TMPDIR)")
    parser.add_argument("--run", help="the test command, for a repository without make (yarn test)")
    parser.add_argument("make", nargs="*", default=[], help="make's arguments (default: test)")
    args, extra = parser.parse_known_args()
    repo = Path(git(Path.cwd(), "rev-parse", "--show-toplevel"))
    tag = args.tag or last_release(repo, args.fetch)
    if not tag:
        print("previous_tests: no release yet, nothing to compare with")
        return 0
    allowed = meant(repo, tag)
    root = Path(tempfile.mkdtemp(prefix="previous-tests-", dir=args.base))
    try:
        copy, old = mirror(repo, tag, allowed, root)
        print(f"previous_tests: {repo.name} against the tests of {tag}; "
              f"{len(old)} changed since: {', '.join(old) or 'none'}", flush=True)
        env = dict(os.environ, NBT_PREVIOUS_TESTS=tag)
        command = shlex.split(args.run) if args.run else ["make", *(args.make + extra or ["test"])]
        status = subprocess.run(command, cwd=copy, env=env, check=False).returncode
    finally:
        shutil.rmtree(root, ignore_errors=True)
    for name, reason in sorted(allowed.items()):
        print(f"previous_tests: MEANT TO CHANGE {name}: {reason}")
    print(f"previous_tests: {'OK, what ' + tag + ' did still works' if not status else 'FAILED: a regression, or name the file and the reason in release/changed-tests.txt'}")
    return 1 if status else 0


if __name__ == "__main__":
    sys.exit(main())

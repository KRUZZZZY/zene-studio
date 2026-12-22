#!/usr/bin/env python3
"""Red control for the RowTableViewTest Qt 5/Qt 6 delegate port.

Cluster ci-a70284ef7d26941c-port.  The regression is CTest's Train51Portability, which runs
tests/train-51-portability-check.py against the worktree.  A red run therefore cannot come
from rewriting the worktree in place without dirtying it, and it must not come from
reverse-applying a patch: that only works while the patch happens to be applied.

This control materialises the pre-port revision of tests/src/gui/RowTableViewTest.cpp
(bb6b77b17a^, the commit before the rowDelegate helper) into a scratch source root, copies
the other four files the checker reads from the current HEAD commit, and runs the HEAD
checker there.  Nothing in the worktree changes.

Exit 1: the checker rejected the pre-port source, which is the defect the port fixes.
Exit 2: the checker passed the pre-port source, so the regression test proves nothing.
Exit 3: setup error (git, a source file, or the checker is missing).

Scratch goes to $TMPDIR when set; never assume /tmp is disk.
"""

# Copyright (c) 2026 Zene Studio contributors
#
# This file is part of LMMS - https://lmms.io
#
# This program is free software; you can redistribute it and/or modify it under the terms
# of the GNU General Public License as published by the Free Software Foundation; either
# version 2 of the License, or (at your option) any later version.

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

CHECKER = "tests/train-51-portability-check.py"
FIX_COMMIT = "bb6b77b17a"
# The five sources train-51-portability-check.py reads from its --source-root.
SOURCES = (
    "tests/src/gui/RowTableViewTest.cpp",
    "tests/src/core/MidiOutTimingTest.cpp",
    "tests/src/plugins/SfzDistoBuffersTest.cpp",
    "tests/src/gui/TouchLayoutTest.cpp",
    "tests/src/gui/MixerSendsOnFadersTest.cpp",
)


def blobs(worktree, spec):
    """{path: text} for `git show <rev>:<path>` over SOURCES at one revision."""
    out = {}
    for name in SOURCES:
        result = subprocess.run(["git", "-C", str(worktree), "show", f"{spec}:{name}"],
                                capture_output=True, text=True, check=False)
        if result.returncode:
            raise SystemExit(f"setup error: git show {spec}:{name} failed: {result.stderr.strip()}")
        out[name] = result.stdout
    return out


def materialise(root, files):
    for name, text in files.items():
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--worktree", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--prefix-rev", default=f"{FIX_COMMIT}^")
    args = parser.parse_args()
    worktree = args.worktree.resolve()
    checker = worktree / CHECKER
    if not checker.exists():
        raise SystemExit(f"setup error: {checker} is missing")

    head = blobs(worktree, "HEAD")
    old = blobs(worktree, args.prefix_rev)
    head["tests/src/gui/RowTableViewTest.cpp"] = old["tests/src/gui/RowTableViewTest.cpp"]

    with tempfile.TemporaryDirectory(prefix="row-delegate-prefix-",
                                     dir=os.environ.get("TMPDIR")) as scratch:
        root = Path(scratch)
        materialise(root, head)
        result = subprocess.run([sys.executable, str(checker), "--source-root", str(root)],
                                capture_output=True, text=True, check=False)
    if result.returncode:
        print(f"RED as expected: {CHECKER} rejected {args.prefix_rev}'s RowTableViewTest.cpp "
              f"(checker exit {result.returncode})")
        print(result.stderr.strip())
        return 1
    print(f"control did not reproduce the defect: {CHECKER} accepted {args.prefix_rev}'s "
          "RowTableViewTest.cpp", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())

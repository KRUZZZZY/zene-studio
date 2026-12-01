#!/usr/bin/env python3
"""An unchanged `.mmpz` comes back from the writer byte-for-byte.

`tools/mmpz-git/gitattributes.sample` promises "the result is byte-identical for
unedited files": git stores the project's XML (the clean filter, `dump`) and the
smudge filter (`compress`) rebuilds the container on checkout.  That promise held
only for files written by the SAME zlib the tool links.  Measured on this tree
(CachyOS, zlib 1.3.1.zlib-ng):

    $ python3 tools/mmpz-git/mmpz_git.py compress data/projects/demos/DnB.mmpz > out
    $ cmp out data/projects/demos/DnB.mmpz
    ... differ: byte 15

The tool decompressed the container and re-deflated the payload with the local
zlib, and zlib-ng emits a different - equally valid - stream at the same level.
So the writer rewrote 38 of 38 shipped demos it was told to leave alone, and
`verify` answered `FAIL` with a non-zero exit for every one of them: a valid
container the DAW itself reads and writes reported as broken.

What this test pins:

  * a v1 container goes through `compress` unchanged (every shipped fixture, a
    stream built at a different level, the `-o` form and the stdin form);
  * the level-1 fixture is the platform-independent half: a level-6 writer can
    never reproduce it, so this case is RED on a stock-zlib machine too, where a
    shipped fixture would happen to round-trip;
  * `verify` judges a file by "is the payload intact and is it re-emitted
    unchanged", and still says FAIL - with an exit code - for a container whose
    header lies about its payload, and still refuses a v2 container by name;
  * CONTROLS: plain XML is still framed into a container (a guard that copied
    every input through would fail here), and the frame is the level-6 zlib
    header Qt's qCompress writes, 0x78 0x9c.

Usage:
  python3 mmpz-containers-preserved.py <path to mmpz_git.py>
Exit code 0 only when every case passed.
"""

import glob
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

TOOL = ""
SCRATCH = ""


def qcompress(xml, level=6):
    """Qt's qCompress frame: 4-byte big-endian length, then a zlib stream."""
    return struct.pack(">I", len(xml)) + zlib.compress(xml, level)


def read(path):
    with open(path, "rb") as fh:
        return fh.read()


def write(path, data):
    with open(path, "wb") as fh:
        fh.write(data)


def tool(args, stdin=b""):
    """Run the CLI under test. No shell, no coreutils: `cmp` is absent on macOS."""
    return subprocess.run([sys.executable, TOOL] + list(args),
                          input=stdin, capture_output=True)


def check(cases, name, passed, detail=""):
    cases.append((name, bool(passed), detail))


def differing(process, expected):
    """Where a writer's output first parts from the input, for the FAIL line."""
    if process.returncode != 0:
        return "exit %d, stderr %r" % (process.returncode, process.stderr[-200:])
    got = process.stdout
    for i, (a, b) in enumerate(zip(got, expected)):
        if a != b:
            return "first difference at byte %d of %d" % (i, len(expected))
    return "%d bytes vs %d" % (len(got), len(expected))


def repository_root():
    """The checkout the tool lives in: <root>/tools/mmpz-git/mmpz_git.py."""
    return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(TOOL))))


def document():
    """A payload big enough that level 1 and level 6 cannot agree on it."""
    lines = ['<?xml version="1.0"?>', '<multimedia-project version="31" type="song">']
    for i in range(400):
        lines.append('\t<track type="instrument" name="track %d"><el note="%d" vol="100"/></track>'
                     % (i, i * 7 % 128))
    lines.append("</multimedia-project>")
    return ("\n".join(lines) + "\n").encode()


def fixture_cases(cases):
    containers = sorted(glob.glob(os.path.join(repository_root(), "data", "projects",
                                               "**", "*.mmpz"), recursive=True))
    check(cases, "fixtures: the shipped demos are present", len(containers) >= 20,
          "%d .mmpz under data/projects" % len(containers))

    bad, checked = [], 0
    for path in containers:
        raw = read(path)
        out = tool(["compress", path])
        checked += 1
        if out.returncode != 0 or out.stdout != raw:
            bad.append("%s (%s)" % (os.path.relpath(path, repository_root()),
                                    differing(out, raw)))
    check(cases, "compress preserves every shipped container",
          checked and not bad, bad[0] if bad else "%d file(s) byte-identical" % checked)


def level_one_cases(cases):
    """The platform-independent case: no level-6 writer reproduces this stream."""
    doc = document()
    level_one = qcompress(doc, 1)
    level_six = qcompress(doc, 6)
    check(cases, "fixture: level 1 and the default level really differ",
          level_one != level_six and zlib.decompress(level_one[4:]) == doc,
          "%d vs %d bytes" % (len(level_one), len(level_six)))

    path = os.path.join(SCRATCH, "level-one.mmpz")
    write(path, level_one)
    out = tool(["compress", path])
    check(cases, "compress preserves a stream another level wrote",
          out.returncode == 0 and out.stdout == level_one, differing(out, level_one))

    target = os.path.join(SCRATCH, "level-one-out.mmpz")
    out = tool(["compress", path, "-o", target])
    wrote = read(target) if os.path.exists(target) else b""
    check(cases, "compress -o preserves the same stream",
          out.returncode == 0 and wrote == level_one and out.stdout == b"",
          "exit %d, %d bytes written" % (out.returncode, len(wrote)))

    out = tool(["compress", "-"], stdin=level_one)
    check(cases, "compress preserves the stdin form",
          out.returncode == 0 and out.stdout == level_one, differing(out, level_one))


def framing_control_cases(cases):
    """The control that keeps the cases above from passing on a copy-everything bug."""
    doc = document()
    path = os.path.join(SCRATCH, "plain.mmp")
    write(path, doc)
    out = tool(["compress", path])
    framed = out.stdout
    check(cases, "CONTROL: plain XML is still framed into a container",
          out.returncode == 0 and len(framed) > 4
          and struct.unpack(">I", framed[:4])[0] == len(doc)
          and zlib.decompress(framed[4:]) == doc,
          "exit %d, %d bytes" % (out.returncode, len(framed)))
    check(cases, "CONTROL: the frame is the level-6 zlib header Qt writes",
          framed[4:6] == b"\x78\x9c", "header %r" % framed[4:6])


def verify_cases(cases):
    containers = sorted(glob.glob(os.path.join(repository_root(), "data", "projects",
                                               "**", "*.mmpz"), recursive=True))
    if not containers:
        check(cases, "verify: a fixture to verify", False, "no .mmpz found")
        return
    fixture = containers[0]
    raw = read(fixture)
    out = tool(["verify", fixture])
    check(cases, "verify accepts a valid demo written by another zlib",
          out.returncode == 0 and b"OK" in out.stdout and b"FAIL" not in out.stdout,
          "exit %d, stdout %r" % (out.returncode, out.stdout[:120]))

    # A header that lies about its payload is real corruption and must still fail.
    corrupt = os.path.join(SCRATCH, "corrupt.mmpz")
    write(corrupt, struct.pack(">I", len(zlib.decompress(raw[4:])) + 1) + raw[4:])
    out = tool(["verify", corrupt])
    check(cases, "verify refuses a header that lies about its payload",
          out.returncode != 0 and b"FAIL" in out.stdout
          and b"Traceback" not in out.stderr,
          "exit %d, stderr %r" % (out.returncode, out.stderr[-160:]))

    v2 = os.path.join(SCRATCH, "v2.mmpz")
    write(v2, b"PK\x03\x04" + b"\x00" * 64)
    out = tool(["verify", v2])
    check(cases, "CONTROL: a v2 container is still refused by name",
          out.returncode != 0 and b"V2" in out.stdout, "exit %d" % out.returncode)


def report(cases):
    failed = 0
    for name, passed, detail in cases:
        print("%-58s %s  (%s)" % (name, "PASS" if passed else "FAIL", detail))
        failed += 0 if passed else 1
    print()
    print("mmpz containers preserved: %d case(s), %d failed" % (len(cases), failed))
    return 1 if failed else 0


def main(argv):
    global TOOL, SCRATCH
    if len(argv) != 2:
        print("usage: %s <mmpz_git.py>" % argv[0], file=sys.stderr)
        return 2
    TOOL = argv[1]
    if not os.path.exists(TOOL):
        print("error: no tool at %s" % TOOL, file=sys.stderr)
        return 2
    SCRATCH = tempfile.mkdtemp(prefix="mmpz-preserved.")
    try:
        cases = []
        fixture_cases(cases)
        level_one_cases(cases)
        framing_control_cases(cases)
        verify_cases(cases)
        return report(cases)
    finally:
        shutil.rmtree(SCRATCH, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))

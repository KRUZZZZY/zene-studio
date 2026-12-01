#!/usr/bin/env python3
"""The clean-to-smudge round trip keeps an unedited `.mmpz` byte-for-byte.

`tools/mmpz-git/gitattributes.sample` installs `filter.mmpz.clean = mmpz-git dump`
and `filter.mmpz.smudge = mmpz-git compress`, and promises "the result is
byte-identical for unedited files".  That promise is about the PAIR: the clean
filter stores the project's XML in git, and the smudge filter rebuilds the
container from that XML on checkout.  A smudge filter that re-deflates cannot keep
it — the deflate stream a file carries is a property of the zlib that wrote it,
not of its payload:

    zlib 1.3.1 here is zlib-ng (`/usr/include/zlib.h`), and for one project's XML
    it emits 37530 bytes where the stock zlib that wrote the shipped demo emitted
    37150, at the same level 6.  A level-1 container is reproduced by no level-6
    writer at all.

Measured before the fix, on this tree: `compress(dump(f))` returned different
bytes for 38 of 38 shipped demos, and a 71-byte level-1 container came back as 72
bytes.  After the fix the clean form carries the frame it cannot reproduce
(`mmpz_git.frame_trailer`) and smudge re-emits it while the document is unchanged.

What this test pins, all through the CLI and the pair above:

  * every shipped container round-trips byte-for-byte (dump -> compress);
  * a level-1 container does too — the platform-independent half, because no
    level-6 writer reproduces that stream, so this case is RED on a stock-zlib
    machine as well;
  * an EDITED document is recompressed and never restores the old frame, and no
    carrier text survives into the project payload (a restored stale frame would
    silently revert an edit at checkout);
  * a container this build's zlib does reproduce carries nothing, so a
    same-machine workflow stores exactly the bytes it stored before;
  * `verify` reports the same pair it ran, exits non-zero for a container whose
    header lies about its payload, and still refuses a v2 container by name;
  * `compress` refuses that lying header too, with a non-zero exit and empty
    stdout — it used to pass it through unchanged;
  * CONTROLS: plain XML is still framed (a guard that copied every input through
    would fail here), and the frame is the level-6 zlib header Qt writes, 0x78 0x9c.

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


def first_difference(got, expected):
    for i, (a, b) in enumerate(zip(got, expected)):
        if a != b:
            return "first difference at byte %d of %d" % (i, len(expected))
    return "%d bytes vs %d" % (len(got), len(expected))


def round_trip(path):
    """The pair git runs: clean (dump) then smudge (compress)."""
    cleaned = tool(["dump", path])
    if cleaned.returncode != 0:
        return cleaned, b""
    return cleaned, tool(["compress", "-"], stdin=cleaned.stdout)


def repository_root():
    """The checkout the tool lives in: <root>/tools/mmpz-git/mmpz_git.py."""
    return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(TOOL))))


def containers():
    return sorted(glob.glob(os.path.join(repository_root(), "data", "projects",
                                         "**", "*.mmpz"), recursive=True))


def document():
    """A payload big enough that level 1 and level 6 cannot agree on it."""
    lines = ['<?xml version="1.0"?>', '<multimedia-project version="31" type="song">']
    for i in range(400):
        lines.append('\t<track type="instrument" name="track %d"><el note="%d" vol="100"/></track>'
                     % (i, i * 7 % 128))
    lines.append("</multimedia-project>")
    return ("\n".join(lines) + "\n").encode()


def fixture_cases(cases):
    files = containers()
    check(cases, "fixtures: the shipped demos are present", len(files) >= 20,
          "%d .mmpz under data/projects" % len(files))

    bad, checked = [], 0
    for path in files:
        raw = read(path)
        cleaned, back = round_trip(path)
        checked += 1
        if cleaned.returncode != 0 or back.returncode != 0 or back.stdout != raw:
            bad.append("%s (%s)" % (os.path.relpath(path, repository_root()),
                                    first_difference(back.stdout, raw)))
    check(cases, "dump -> compress returns every shipped container unchanged",
          checked and not bad, bad[0] if bad else "%d file(s) byte-identical" % checked)


def level_one_cases(cases):
    """The platform-independent case: no level-6 writer reproduces this stream."""
    doc = document()
    level_one = qcompress(doc, 1)
    check(cases, "fixture: level 1 and the default level really differ",
          level_one != qcompress(doc, 6) and zlib.decompress(level_one[4:]) == doc,
          "%d vs %d bytes" % (len(level_one), len(qcompress(doc, 6))))
    path = os.path.join(SCRATCH, "level-one.mmpz")
    write(path, level_one)
    cleaned, back = round_trip(path)
    check(cases, "dump -> compress returns a level-1 container unchanged",
          cleaned.returncode == 0 and back.returncode == 0 and back.stdout == level_one,
          "%d -> %d bytes" % (len(level_one), len(back.stdout)))

    target = os.path.join(SCRATCH, "level-one-back.mmpz")
    written = tool(["compress", os.path.join(SCRATCH, "level-one.xml"), "-o", target])
    check(cases, "compress -o writes the same carried frame",
          written.returncode == 0 and os.path.exists(target)
          and read(target) == level_one and written.stdout == b"",
          "exit %d, %d bytes" % (written.returncode,
                                 len(read(target)) if os.path.exists(target) else 0))


def edited_document_cases(cases):
    doc = document()
    path = os.path.join(SCRATCH, "edit.mmpz")
    write(path, qcompress(doc, 1))
    cleaned = tool(["dump", path])
    check(cases, "the clean form of a foreign stream carries its frame",
          cleaned.returncode == 0 and b"mmpz-git-frame:" in cleaned.stdout,
          "exit %d, %d bytes" % (cleaned.returncode, len(cleaned.stdout)))
    edited = cleaned.stdout.replace(b'name="track 0"', b'name="edited track"')
    out = tool(["compress", "-"], stdin=edited)
    payload = zlib.decompress(out.stdout[4:]) if out.returncode == 0 and len(out.stdout) > 4 else b""
    check(cases, "an edited document is recompressed, not reverted",
          out.returncode == 0 and b'name="edited track"' in payload
          and b"mmpz-git-frame:" not in payload,
          "exit %d, payload %d bytes" % (out.returncode, len(payload)))


def local_container_cases(cases):
    """A stream this build writes needs no carrier: same-machine storage is unchanged."""
    doc = document()
    local = tool(["compress", "-"], stdin=doc)
    path = os.path.join(SCRATCH, "local.mmpz")
    write(path, local.stdout)
    cleaned = tool(["dump", path])
    check(cases, "CONTROL: a locally written container carries no frame",
          local.returncode == 0 and cleaned.returncode == 0
          and b"mmpz-git-frame:" not in cleaned.stdout,
          "carrier present=%s" % (b"mmpz-git-frame:" in cleaned.stdout))


def framing_control_cases(cases):
    """The control that keeps the cases above from passing on a copy-everything bug."""
    doc = document()
    out = tool(["compress", "-"], stdin=doc)
    framed = out.stdout
    check(cases, "CONTROL: plain XML is still framed into a container",
          out.returncode == 0 and len(framed) > 4
          and struct.unpack(">I", framed[:4])[0] == len(doc)
          and zlib.decompress(framed[4:]) == doc,
          "exit %d, %d bytes" % (out.returncode, len(framed)))
    check(cases, "CONTROL: the frame is the level-6 zlib header Qt writes",
          framed[4:6] == b"\x78\x9c", "header %r" % framed[4:6])


def invalid_frame_cases(cases):
    """A frame whose header disagrees with its payload is refused, not passed on."""
    doc = document()
    lying = struct.pack(">I", len(doc) + 99) + zlib.compress(doc, 6)
    path = os.path.join(SCRATCH, "lying.mmpz")
    write(path, lying)
    out = tool(["compress", path])
    check(cases, "compress refuses a header that lies about its payload",
          out.returncode != 0 and out.stdout == b""
          and b"declared length" in out.stderr and b"Traceback" not in out.stderr,
          "exit %d, stderr %r" % (out.returncode, out.stderr[:120]))
    out = tool(["verify", path])
    check(cases, "verify fails such a frame without a traceback",
          out.returncode != 0 and b"FAIL" in out.stdout and b"Traceback" not in out.stderr,
          "exit %d" % out.returncode)


def verify_cases(cases):
    files = containers()
    if not files:
        check(cases, "verify: a fixture to verify", False, "no .mmpz found")
        return
    out = tool(["verify", files[0]])
    check(cases, "verify reports a byte-identical clean -> smudge round trip",
          out.returncode == 0 and b"OK" in out.stdout and b"sha256(roundtrip)" in out.stdout,
          "exit %d, stdout %r" % (out.returncode, out.stdout[:120]))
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
    print("mmpz clean->smudge round trip: %d case(s), %d failed" % (len(cases), failed))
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
    SCRATCH = tempfile.mkdtemp(prefix="mmpz-roundtrip.")
    try:
        # the clean form of the level-1 fixture, written once and reused
        write(os.path.join(SCRATCH, "level-one.xml"), tool(["dump", "-"], stdin=qcompress(document(), 1)).stdout)
        cases = []
        fixture_cases(cases)
        level_one_cases(cases)
        edited_document_cases(cases)
        local_container_cases(cases)
        framing_control_cases(cases)
        invalid_frame_cases(cases)
        verify_cases(cases)
        return report(cases)
    finally:
        shutil.rmtree(SCRATCH, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))

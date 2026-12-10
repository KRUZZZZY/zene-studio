#!/usr/bin/env python3
"""The clean-to-smudge round trip keeps an unedited `.mmpz`'s PAYLOAD, and `verify` says so.

`tools/mmpz-git/gitattributes.sample` installs `filter.mmpz.clean = mmpz-git dump`
and `filter.mmpz.smudge = mmpz-git compress`.  The pair preserves the project's XML
exactly.  It cannot promise the compressed BYTES: the deflate stream a container
carries is a property of the zlib that wrote it, not of its payload (zlib-ng, the
compressor on CachyOS, Fedora and openSUSE, emits a different but equally valid
stream from the stock zlib that wrote the shipped demos).  So `mmpz-git verify`
must judge what is portable, and only REPORT the byte comparison.

What this test pins, through the CLI (no binary, no engine):

  * `verify` exits 0 for every shipped demo and for a valid level-1 container,
    whose bytes no level-6 writer reproduces - the case that failed `verify`
    before, on every zlib;
  * a byte difference is printed as its own `bytes differ (zlib <version>)` line,
    and never fails the file;
  * `verify` exits non-zero, printing FAIL and no traceback, for a container whose
    length header lies about its payload;
  * `verify` still refuses a v2 container by name (non-zero);
  * for every demo the pair dump -> compress yields a frame with the 0x78 0x9c
    header, a length prefix equal to the payload size, a payload that decompresses
    to the original XML, and dumps back to the same XML;
  * CONTROL: plain XML piped to `compress` is framed.
  * Only when a fixed probe (the largest demo) shows this host's zlib reproduces
    the stock stream is strict byte equality also asserted for every demo.  That
    case is not defined on other hosts; its absence is printed with the zlib name.

Usage:
  python3 mmpz-containers-preserved.py <path to mmpz_git.py>
Exit code 0 only when every case passed.
"""

import glob
import os
import struct
import subprocess
import sys
import zlib

TOOL = ""


def qcompress(xml, level=6):
    """Qt's qCompress frame: 4-byte big-endian length, then a zlib stream."""
    return struct.pack(">I", len(xml)) + zlib.compress(xml, level)


def read(path):
    with open(path, "rb") as fh:
        return fh.read()


def tool(args, stdin=b""):
    """Run the CLI under test. No shell, no coreutils: `cmp` is absent on macOS."""
    return subprocess.run([sys.executable, TOOL] + list(args),
                          input=stdin, capture_output=True)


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


def verify(scratch, name, data):
    path = os.path.join(scratch, name)
    with open(path, "wb") as fh:
        fh.write(data)
    return tool(["verify", path])


def frame_problem(frame, xml):
    """Why `frame` is not a faithful qCompress frame of `xml`, or None."""
    if frame[4:6] != b"\x78\x9c":
        return "header %s, not 78 9c" % frame[4:6].hex()
    if struct.unpack(">I", frame[:4])[0] != len(xml):
        return "length prefix %d != payload %d" % (struct.unpack(">I", frame[:4])[0], len(xml))
    if zlib.decompress(frame[4:]) != xml:
        return "payload differs"
    return None


def pair_problem(path):
    """Run the pair git runs on one demo: clean (dump) then smudge (compress)."""
    cleaned = tool(["dump", path])
    frame = tool(["compress", "-"], stdin=cleaned.stdout)
    if cleaned.returncode != 0 or frame.returncode != 0:
        return "dump/compress exited %d/%d" % (cleaned.returncode, frame.returncode)
    xml = zlib.decompress(read(path)[4:])
    return frame_problem(frame.stdout, xml) or (
        None if cleaned.stdout == xml else "dump != original payload")


def pair_cases(cases, files):
    bad = []
    for path in files:
        problem = pair_problem(path)
        if problem:
            bad.append("%s: %s" % (os.path.relpath(path, repository_root()), problem))
    cases.append(("pair: %d demos keep payload, 78 9c header, length prefix" % len(files),
                  not bad, "; ".join(bad[:3])))


def verify_demo_cases(cases, files):
    bad = []
    for path in files:
        r = tool(["verify", path])
        if r.returncode != 0 or b"payload round trip ok" not in r.stdout:
            bad.append("%s exit %d" % (os.path.relpath(path, repository_root()), r.returncode))
    cases.append(("verify: every shipped demo exits 0", not bad, "; ".join(bad[:3])))


def verify_edge_cases(cases, scratch):
    xml = document()
    level1 = verify(scratch, "level1.mmpz", qcompress(xml, 1))
    cases.append(("verify: a valid level-1 container exits 0", level1.returncode == 0,
                  "exit %d: %s" % (level1.returncode, level1.stdout[:200])))
    cases.append(("verify: the byte difference is its own line, naming the zlib",
                  b"bytes differ (zlib " in level1.stdout, level1.stdout[:200].decode()))
    lying = verify(scratch, "lying.mmpz", struct.pack(">I", 99) + zlib.compress(b"0123456789", 6))
    cases.append(("verify: a lying length header exits non-zero with FAIL, no traceback",
                  lying.returncode != 0 and b"FAIL" in lying.stdout
                  and b"Traceback" not in lying.stderr,
                  "exit %d stdout=%r stderr=%r" % (lying.returncode, lying.stdout[:120],
                                                   lying.stderr[-120:])))
    corrupt = verify(scratch, "corrupt.mmpz", b"\x00\x00\x00\x0agarbage")
    cases.append(("verify: an unreadable payload fails",
                  corrupt.returncode != 0 and b"FAIL" in corrupt.stdout,
                  "exit %d stdout=%r" % (corrupt.returncode, corrupt.stdout)))
    renamed = verify(scratch, "corrupt.bin", b"\x00\x00\x00\x0agarbage")
    cases.append(("verify: an unreadable payload fails whatever the file is named",
                  renamed.returncode != 0 and b"FAIL" in renamed.stdout,
                  "exit %d stdout=%r" % (renamed.returncode, renamed.stdout)))
    plain = verify(scratch, "plain.mmp", document())
    cases.append(("control: plain XML is still SKIPped with exit 0",
                  plain.returncode == 0 and b"SKIP" in plain.stdout,
                  "exit %d stdout=%r" % (plain.returncode, plain.stdout)))
    v2 = verify(scratch, "v2.mmpz", b"PK\x03\x04" + b"\0" * 40)
    cases.append(("verify: a v2 container is still refused", v2.returncode != 0, ""))


def control_case(cases):
    framed = tool(["compress", "-"], stdin=document())
    cases.append(("control: plain XML piped to compress is framed",
                  framed.returncode == 0 and frame_problem(framed.stdout, document()) is None,
                  "exit %d" % framed.returncode))


def strict_cases(cases, files):
    probe = max(files, key=lambda f: os.path.getsize(f))
    raw = read(probe)
    if qcompress(zlib.decompress(raw[4:])) != raw:
        print("note: strict byte equality not defined here: zlib %s does not reproduce "
              "the stock stream of %s" % (zlib.ZLIB_RUNTIME_VERSION, os.path.basename(probe)))
        return
    bad = [f for f in files if qcompress(zlib.decompress(read(f)[4:])) != read(f)
           or tool(["compress", "-"], stdin=tool(["dump", f]).stdout).stdout != read(f)]
    cases.append(("strict: this zlib reproduces stock, so every demo is byte-identical",
                  not bad, ", ".join(os.path.basename(b) for b in bad[:3])))


def main(argv):
    global TOOL
    TOOL = os.path.abspath(argv[1])
    files = containers()
    cases = [("fixtures: the shipped demos are present", len(files) >= 20,
              "%d .mmpz under data/projects" % len(files))]
    import tempfile
    with tempfile.TemporaryDirectory(prefix="mmpz-preserved-") as scratch:
        pair_cases(cases, files)
        verify_demo_cases(cases, files)
        verify_edge_cases(cases, scratch)
        control_case(cases)
        strict_cases(cases, files)
    for name, passed, detail in cases:
        print("%-4s %s%s" % ("ok" if passed else "FAIL", name,
                             "" if passed or not detail else "\n       " + detail))
    failed = [c for c in cases if not c[1]]
    print("%d case(s), %d failed" % (len(cases), len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

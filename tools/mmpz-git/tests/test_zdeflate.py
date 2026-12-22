#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Regression tests for tools/mmpz-git/zdeflate.py and the clean/smudge round trip.

Run:  python3 tools/mmpz-git/tests/test_zdeflate.py -v

The defect (2026-12-06, MmpzGitDepthTest on a CachyOS host): `mmpz_git.compress` used the
interpreter's `zlib.compress`, and Python there links zlib-ng, whose DEFLATE output differs
from stock zlib's.  Every shipped .mmpz re-compressed to different (valid) bytes, so
Container.test_recompress_byte_identical failed 38 times, `mmpz-git verify` called every
valid file FAIL, and a git checkout through the clean/smudge filter (gitattributes.sample)
did not give back the file that was committed.  These tests pin the fix from three sides:

  * the pure-Python port against the shipped fixtures, which stock zlib wrote, on EVERY
    host (on a stock host `compress` takes the libz fast path, so without this class the
    port itself would go unchecked there);
  * the port against stock zlib 1.3.2 known answers for the paths no fixture reaches
    (stored block, fixed block, Huffman bit-length overflow repair, window slides), each case
    asserting it really drives the path it is named for;
  * the end-to-end property through a real `git`: commit, delete, checkout, same bytes.
"""
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zlib
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import mmpz_git as M  # noqa: E402
import zdeflate as Z  # noqa: E402

ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TOOL = os.path.join(HERE, "..", "mmpz_git.py")
CONTAINERS = sorted(glob.glob(os.path.join(ROOT, "data", "projects", "**", "*.mmpz"),
                              recursive=True))


def read(p):
    with open(p, "rb") as fh:
        return fh.read()


def lcg(n, seed):
    """Deterministic bytes that do not depend on the `random` module's algorithm."""
    x, out = seed, bytearray()
    for _ in range(n):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append((x >> 16) & 0xFF)
    return bytes(out)


def xmlish(n):
    r = lcg(n // 8, 3)
    out, i = bytearray(), 0
    while len(out) < n:
        out += b'<note pos="%d" key="%d" vol="%d"/>\n' % (
            r[i % len(r)] * 37, r[(i + 1) % len(r)] % 96, r[(i + 2) % len(r)] % 101)
        i += 3
    return bytes(out[:n])


#: name -> (input, len(stock output), sha256(stock output), the code path it must drive).
#: Measured with stock zlib 1.3.2 (python-build-standalone CPython 3.12.15,
#: zlib.ZLIB_RUNTIME_VERSION == "1.3.2"): `zlib.compress(data, 6)`.
KNOWN = {
    "empty": (b"", 8,
              "aca503def43dc086a5aaa5c3d6f86bcbbc2aa6a80007ddea4a81bce2b376fceb", "fixed"),
    "fixed": (b"hello hello hello hello", 16,
              "a3f8f21735746bf6498526239e05c307d7592d25e40a30b37c0a342277dbd3c7", "fixed"),
    "stored": (lcg(5000, 1), 5011,
               "a24cfc78536655ca6375395a3c77670270c53f81562ba81de4ba76ca490536b9", "stored"),
    # 100 KB of noise: its code-length alphabet is skewed enough that the 7-bit limit
    # of the bit-length tree overflows, so trees.c's repair runs (measured: once).
    "overflow": (lcg(100000, 1), 100041,
                 "596f050af54633c60d606f088b8ce9963a142fda264a6b84525687bded039498", "overflow"),
    "xml-200k": (xmlish(200000), 31703,
                 "31b1363838e904266da25f17aa646e666441804561e599f7edc005bd9ceca6e8", "slide"),
}


class PortMatchesShippedFixtures(unittest.TestCase):
    def test_fixtures_present(self):
        self.assertGreaterEqual(len(CONTAINERS), 20, "expected the shipped .mmpz demos")

    def test_port_reproduces_every_shipped_container(self):
        """The fixtures were written by stock zlib; the port must give their exact bytes
        from their XML alone, whatever libz this interpreter links."""
        for f in CONTAINERS:
            raw = read(f)
            with self.subTest(f=os.path.relpath(f, ROOT)):
                self.assertEqual(Z.zlib_stream(zlib.decompress(raw[4:])), raw[4:])


class PortMatchesStockZlib(unittest.TestCase):
    def _paths(self, data):
        """Which rare code paths one compression drives, counted by wrapping them."""
        hits = {"stored": 0, "fixed": 0, "overflow": 0, "slide": 0}

        def counting(name, fn):
            def wrapper(*a, **k):
                hits[name] += 1
                return fn(*a, **k)
            return wrapper

        send = Z.BitWriter.send

        def header_watch(bw, value, length):
            if length == 3 and value in (2, 3) and not bw.out and not bw.n:
                hits["fixed"] += 1            # first block header: static trees
            return send(bw, value, length)

        with mock.patch.object(Z.Block, "_send_stored",
                               staticmethod(counting("stored", Z.Block._send_stored))), \
                mock.patch.object(Z.Tree, "_repair", counting("overflow", Z.Tree._repair)), \
                mock.patch.object(Z.Deflater, "_slide", counting("slide", Z.Deflater._slide)), \
                mock.patch.object(Z.BitWriter, "send", header_watch):
            out = Z.zlib_stream(data)
        return out, hits

    def test_known_answers(self):
        for name, (data, length, digest, path) in KNOWN.items():
            with self.subTest(case=name):
                out, hits = self._paths(data)
                self.assertGreater(hits[path], 0,
                                   "the %r vector no longer drives the %s path" % (name, path))
                self.assertEqual(zlib.decompress(out), data)
                self.assertEqual((len(out), hashlib.sha256(out).hexdigest()), (length, digest))


class HostDispatch(unittest.TestCase):
    def setUp(self):
        self.addCleanup(Z._host_is_stock.clear)
        Z._host_is_stock.clear()

    def test_compress_is_the_stock_stream_on_this_host(self):
        for data in (Z.PROBE, KNOWN["xml-200k"][0]):
            self.assertEqual(Z.compress(data), Z.zlib_stream(data))

    def test_a_libz_that_disagrees_is_not_used(self):
        """A host libz whose bytes differ (zlib-ng, or here level 1 standing in for one)
        must lose the fast path, and compress must still answer stock bytes."""
        real = zlib.compress
        with mock.patch.object(Z.zlib, "compress", lambda d, level=-1: real(d, 1)):
            self.assertFalse(Z.host_is_stock())
            self.assertEqual(Z.compress(Z.PROBE), Z.zlib_stream(Z.PROBE))

    def test_a_zlib_ng_runtime_is_never_trusted(self):
        with mock.patch.object(Z.zlib, "ZLIB_RUNTIME_VERSION", "1.3.1.zlib-ng"):
            self.assertFalse(Z.host_is_stock())


class GitCleanSmudgeRoundTrip(unittest.TestCase):
    """gitattributes.sample promises a checkout of an unedited .mmpz is byte-identical
    to the file that was committed.  Driven through the real filter `install` writes."""

    def setUp(self):
        if shutil.which("git") is None:
            self.skipTest("git is not on PATH")
        self.work = tempfile.mkdtemp(prefix="mmpz-git-smudge-")
        self.addCleanup(shutil.rmtree, self.work, ignore_errors=True)

    def git(self, *args):
        return subprocess.run(["git", "-C", self.work, "-c", "user.name=t",
                               "-c", "user.email=t@example.invalid"] + list(args),
                              capture_output=True)

    def test_checkout_gives_back_the_committed_bytes(self):
        self.assertEqual(self.git("init", "-q", "-b", "main", ".").returncode, 0)
        r = subprocess.run([sys.executable, TOOL, "install", "--repo", self.work],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.work, ".gitattributes"), "w") as fh:
            fh.write("*.mmpz filter=mmpz diff=mmpz merge=mmpz\n")
        picks = [f for f in CONTAINERS if os.path.basename(f) in
                 ("Surrender-Main.mmpz", "sv-DnB-Startup.mmpz", "Momo64-esp.mmpz")]
        self.assertEqual(len(picks), 3)
        for f in picks:
            shutil.copyfile(f, os.path.join(self.work, os.path.basename(f)))
        self.assertEqual(self.git("add", "-A").returncode, 0)
        self.assertEqual(self.git("commit", "-qm", "demos").returncode, 0)
        for f in picks:
            name = os.path.basename(f)
            blob = self.git("cat-file", "-p", "HEAD:" + name).stdout
            self.assertTrue(blob.startswith(b"<?xml"), "git must store the XML of " + name)
            os.remove(os.path.join(self.work, name))
        self.assertEqual(self.git("checkout", "--", ".").returncode, 0)
        for f in picks:
            with self.subTest(f=os.path.basename(f)):
                self.assertEqual(read(os.path.join(self.work, os.path.basename(f))), read(f),
                                 "checkout must give back the committed bytes")
        self.assertEqual(self.git("status", "--porcelain").stdout, b"")

    def test_verify_accepts_every_shipped_container(self):
        r = subprocess.run([sys.executable, TOOL, "verify"] + CONTAINERS,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout[-2000:])
        self.assertEqual(r.stdout.count("\nOK") + r.stdout.startswith("OK"), len(CONTAINERS))


if __name__ == "__main__":
    unittest.main()

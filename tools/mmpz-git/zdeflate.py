#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# zdeflate — the zlib stream stock zlib's compress2(level 6) writes, in pure Python.
#
# WHY THIS EXISTS.  A `.mmpz` (v1) is Qt's qCompress frame: a 4-byte length plus a zlib
# stream.  mmpz-git promises that decompress -> compress gives the SAME BYTES back, which
# is what lets the git clean/smudge filter store readable XML and still check out the
# very file that was committed (gitattributes.sample).  Python's `zlib.compress` is
# whatever libz the interpreter links, and DEFLATE output is not specified - only its
# decoding is.  zlib-ng (the system libz on CachyOS/Arch, Fedora 40+, openSUSE...)
# chooses different matches and Huffman trees, so on such a host every shipped demo
# re-compressed to different (valid) bytes, and `mmpz-git verify` called all of them
# FAIL.  The shipped fixtures, and every project a Qt build with stock zlib writes, carry
# stock zlib's choices.
#
# This module reproduces those choices exactly: deflate_slow (lazy matching, level 6:
# good 8 / lazy 16 / nice 128 / chain 128, TOO_FAR 4096) over a literal emulation of
# zlib's 64 KiB sliding window and hash chains (15-bit hash, shift 5), and trees.c's
# block splitting (16383 symbols), Huffman construction (heap order, depth tie-break,
# bit-length overflow repair) and stored/fixed/dynamic choice.  Window bytes past the
# input end are emulated too (zlib's high_water zeroing) so no comparison reads
# undefined data.  It is slow (pure Python), so `compress` below uses the host libz
# whenever a known-answer probe proves the host already writes these exact bytes.
#
# Reference: zlib 1.2.11-1.3.1 deflate.c / trees.c (their level-6 output is identical).
"""Byte-exact pure-Python reproduction of stock zlib's level-6 zlib stream."""

from __future__ import annotations

import struct
import zlib

W = 32768                      # w_size (windowBits 15)
WMASK = W - 1
HMASK = (1 << 15) - 1          # hash_bits = memLevel(8) + 7
MIN_MATCH, MAX_MATCH = 3, 258
MIN_LOOKAHEAD = MAX_MATCH + MIN_MATCH + 1
MAX_DIST = W - MIN_LOOKAHEAD
TOO_FAR = 4096
GOOD, LAZY, NICE, CHAIN = 8, 16, 128, 128   # configuration_table[6]
SYM_LIMIT = (1 << (8 + 6)) - 1              # lit_bufsize - 1 symbols per block
L_CODES, D_CODES, BL_CODES = 286, 30, 19
END_BLOCK = 256
BL_ORDER = (16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15)
EXTRA_L = (0,) * 8 + (1,) * 4 + (2,) * 4 + (3,) * 4 + (4,) * 4 + (5,) * 4 + (0,)
EXTRA_D = (0, 0, 0, 0) + tuple(b for b in range(1, 14) for _ in (0, 1))
EXTRA_BL = (0,) * 16 + (2, 3, 7)


def _tables():
    base_len, len_code, length = [], [], 0
    for code in range(28):
        base_len.append(length)
        len_code += [code] * (1 << EXTRA_L[code])
        length += 1 << EXTRA_L[code]
    len_code[255] = 28                       # length 258 is code 285, no extra bits
    base_len.append(0)
    base_dist, dist = [], 0
    for code in range(D_CODES):
        base_dist.append(dist)
        dist += 1 << EXTRA_D[code]
    return tuple(base_len), tuple(len_code), tuple(base_dist)


BASE_LEN, LEN_CODE, BASE_DIST = _tables()
# _dist_code[]: 256 entries for distances 1..256, then one per 128 from index 256 + 2
# (the slots for 256 + 0 and 256 + 1 are never read, as in trees.c).
DIST_CODE = (tuple(c for c in range(16) for _ in range(1 << EXTRA_D[c])) + (0, 0)
             + tuple(c for c in range(16, D_CODES) for _ in range(1 << (EXTRA_D[c] - 7))))


def d_code(dist):
    """zlib's d_code(): `dist` is distance - 1."""
    return DIST_CODE[dist] if dist < 256 else DIST_CODE[256 + (dist >> 7)]


def bi_reverse(code, length):
    res = 0
    for _ in range(length):
        res = (res << 1) | (code & 1)
        code >>= 1
    return res


def gen_codes(lens, max_code, bl_count):
    """trees.c gen_codes(): canonical codes, bit-reversed for LSB-first output."""
    next_code, code = [0] * 16, 0
    for bits in range(1, 16):
        code = (code + bl_count[bits - 1]) << 1
        next_code[bits] = code
    codes = [0] * len(lens)
    for n in range(max_code + 1):
        ln = lens[n]
        if ln:
            codes[n] = bi_reverse(next_code[ln], ln)
            next_code[ln] += 1
    return codes


def _static_trees():
    llens = [8] * 144 + [9] * 112 + [7] * 24 + [8] * 8
    count = [0] * 16
    for ln in llens:
        count[ln] += 1
    lcodes = gen_codes(llens, 287, count)
    return llens, lcodes, [5] * D_CODES, [bi_reverse(n, 5) for n in range(D_CODES)]


S_LLEN, S_LCODE, S_DLEN, S_DCODE = _static_trees()


class Tree:
    """One trees.c tree_desc: the frequencies in, the lengths and codes out."""

    def __init__(self, freq, stree_len, extra, extra_base, max_length):
        self.freq, self.stree_len, self.extra = freq, stree_len, extra
        self.extra_base, self.max_length = extra_base, max_length
        n = len(freq)
        self.lens = [0] * (2 * n + 2)        # +guard slot scan_tree writes at max_code+1
        self.codes, self.max_code = [], -1
        self.opt_len = self.static_len = 0

    def _smaller(self, n, m, depth):
        f = self.freq
        return f[n] < f[m] or (f[n] == f[m] and depth[n] <= depth[m])

    def _downheap(self, heap, hlen, k, depth):
        v, j = heap[k], k << 1
        while j <= hlen:
            if j < hlen and self._smaller(heap[j + 1], heap[j], depth):
                j += 1
            if self._smaller(v, heap[j], depth):
                break
            heap[k], k, j = heap[j], j, j << 1
        heap[k] = v

    def build(self):
        """trees.c build_tree(): heap-ordered Huffman build, then lengths and codes."""
        elems = len(self.freq)
        self.freq = self.freq + [0] * (elems + 1)
        heap, depth, dad = [0] * (2 * L_CODES + 2), [0] * (2 * elems + 1), [0] * (2 * elems + 1)
        hlen, max_code = self._seed_heap(heap, elems)
        for k in range(hlen // 2, 0, -1):
            self._downheap(heap, hlen, k, depth)
        node, hmax = elems, 2 * L_CODES + 1
        while hlen >= 2:
            n = heap[1]
            heap[1] = heap[hlen]
            hlen -= 1
            self._downheap(heap, hlen, 1, depth)
            m = heap[1]
            hmax -= 2
            heap[hmax + 1], heap[hmax] = n, m
            self.freq[node] = self.freq[n] + self.freq[m]
            depth[node] = max(depth[n], depth[m]) + 1
            dad[n] = dad[m] = node
            heap[1] = node
            node += 1
            self._downheap(heap, hlen, 1, depth)
        hmax -= 1
        heap[hmax] = heap[1]
        bl_count = self._gen_bitlen(heap, hmax, dad)
        self.codes = gen_codes(self.lens, max_code, bl_count)

    def _seed_heap(self, heap, elems):
        hlen, max_code = 0, -1
        for n in range(elems):
            if self.freq[n]:
                hlen += 1
                heap[hlen] = max_code = n
        while hlen < 2:                       # force at least two codes of non-zero length
            node = 0
            if max_code < 2:
                max_code += 1
                node = max_code
            hlen += 1
            heap[hlen] = node
            self.freq[node] = 1
            self.opt_len -= 1
            if self.stree_len:
                self.static_len -= self.stree_len[node]
        self.max_code = max_code
        return hlen, max_code

    def _gen_bitlen(self, heap, hmax, dad):
        """trees.c gen_bitlen(): lengths from the tree, then the overflow repair."""
        lens, bl_count, overflow = self.lens, [0] * 16, 0
        lens[heap[hmax]] = 0
        for h in range(hmax + 1, 2 * L_CODES + 1):   # HEAP_SIZE = 2 * L_CODES + 1
            n = heap[h]
            bits = lens[dad[n]] + 1
            if bits > self.max_length:
                bits, overflow = self.max_length, overflow + 1
            lens[n] = bits
            if n <= self.max_code:
                bl_count[bits] += 1
                self._account(n, bits)
        if overflow:
            self._repair(heap, bl_count, overflow)
        return bl_count

    def _account(self, n, bits):
        xbits = self.extra[n - self.extra_base] if n >= self.extra_base else 0
        f = self.freq[n]
        self.opt_len += f * (bits + xbits)
        if self.stree_len:
            self.static_len += f * (self.stree_len[n] + xbits)

    def _repair(self, heap, bl_count, overflow):
        top = self.max_length
        while overflow > 0:
            bits = top - 1
            while bl_count[bits] == 0:
                bits -= 1
            bl_count[bits] -= 1
            bl_count[bits + 1] += 2
            bl_count[top] -= 1
            overflow -= 2
        h = 2 * L_CODES + 1
        for bits in range(top, 0, -1):
            n = bl_count[bits]
            while n:
                h -= 1
                m = heap[h]
                if m > self.max_code:
                    continue
                if self.lens[m] != bits:
                    self.opt_len += (bits - self.lens[m]) * self.freq[m]
                    self.lens[m] = bits
                n -= 1


class BitWriter:
    def __init__(self):
        self.out, self.buf, self.n = bytearray(), 0, 0

    def send(self, value, length):
        self.buf |= value << self.n
        self.n += length
        if self.n >= 32:
            self.out += (self.buf & 0xFFFFFFFF).to_bytes(4, "little")
            self.buf >>= 32
            self.n -= 32

    def windup(self):
        nbytes = (self.n + 7) >> 3
        self.out += self.buf.to_bytes(nbytes, "little") if nbytes else b""
        self.buf = self.n = 0


def _run_lengths(lens, max_code):
    """The (length, count) runs scan_tree()/send_tree() walk; the guard is 0xffff."""
    lens = lens[:max_code + 1] + [0xFFFF]
    runs, prevlen, count = [], -1, 0
    nextlen = lens[0]
    max_count, min_count = (138, 3) if nextlen == 0 else (7, 4)
    for n in range(max_code + 1):
        curlen, nextlen = nextlen, lens[n + 1]
        count += 1
        if count < max_count and curlen == nextlen:
            continue
        runs.append((curlen, count, prevlen))
        count, prevlen = 0, curlen
        if nextlen == 0:
            max_count, min_count = 138, 3
        elif curlen == nextlen:
            max_count, min_count = 6, 3
        else:
            max_count, min_count = 7, 4
    return runs


def _run_symbols(curlen, count, prevlen):
    """One run as (bl symbol, extra value, extra bits) triples, in send order."""
    min_count = 3 if curlen == 0 or curlen == prevlen else 4
    if count < min_count:
        return [(curlen, 0, 0)] * count
    if curlen != 0:
        head = [] if curlen == prevlen else [(curlen, 0, 0)]
        return head + [(16, count - len(head) - 3, 2)]
    if count <= 10:
        return [(17, count - 3, 3)]
    return [(18, count - 11, 7)]


class Block:
    """The symbols of one deflate block and its flush (trees.c _tr_flush_block)."""

    def __init__(self):
        self.syms = []
        self.lfreq, self.dfreq = [0] * L_CODES, [0] * D_CODES
        self.lfreq[END_BLOCK] = 1

    def lit(self, c):
        self.syms.append((0, c))
        self.lfreq[c] += 1
        return len(self.syms) == SYM_LIMIT

    def match(self, dist, lc):
        self.syms.append((dist, lc))
        self.lfreq[LEN_CODE[lc] + 257] += 1
        self.dfreq[d_code(dist - 1)] += 1
        return len(self.syms) == SYM_LIMIT

    def flush(self, bw, stored, last):
        ltree = Tree(self.lfreq, S_LLEN, EXTRA_L, 257, 15)
        dtree = Tree(self.dfreq, S_DLEN, EXTRA_D, 0, 15)
        ltree.build()
        dtree.build()
        bl, runs = self._bl_tree(ltree, dtree)
        max_bl = max([i for i in range(3, BL_CODES) if bl.lens[BL_ORDER[i]]] or [2])
        opt = ltree.opt_len + dtree.opt_len + bl.opt_len + 3 * (max_bl + 1) + 14
        opt_b, static_b = (opt + 10) >> 3, (ltree.static_len + dtree.static_len + 10) >> 3
        opt_b = min(opt_b, static_b)
        if stored is not None and len(stored) + 4 <= opt_b:
            self._send_stored(bw, stored, last)
        elif static_b == opt_b:
            bw.send(2 + last, 3)
            self._compress(bw, S_LLEN, S_LCODE, S_DLEN, S_DCODE)
        else:
            bw.send(4 + last, 3)
            self._send_trees(bw, ltree, dtree, bl, runs, max_bl)
            self._compress(bw, ltree.lens, ltree.codes, dtree.lens, dtree.codes)
        if last:
            bw.windup()

    @staticmethod
    def _bl_tree(ltree, dtree):
        runs = (_run_lengths(ltree.lens, ltree.max_code),
                _run_lengths(dtree.lens, dtree.max_code))
        freq = [0] * BL_CODES
        for curlen, count, prevlen in runs[0] + runs[1]:
            for sym, _v, _b in _run_symbols(curlen, count, prevlen):
                freq[sym] += 1
        bl = Tree(freq, None, EXTRA_BL, 0, 7)
        bl.build()
        return bl, runs

    @staticmethod
    def _send_stored(bw, data, last):
        bw.send(last, 3)
        bw.windup()
        bw.out += struct.pack("<HH", len(data), len(data) ^ 0xFFFF) + data

    @staticmethod
    def _send_trees(bw, ltree, dtree, bl, runs, max_bl):
        bw.send(ltree.max_code + 1 - 257, 5)
        bw.send(dtree.max_code, 5)
        bw.send(max_bl + 1 - 4, 4)
        for rank in range(max_bl + 1):
            bw.send(bl.lens[BL_ORDER[rank]], 3)
        for curlen, count, prevlen in runs[0] + runs[1]:
            for sym, value, bits in _run_symbols(curlen, count, prevlen):
                bw.send(bl.codes[sym], bl.lens[sym])
                if bits:
                    bw.send(value, bits)

    def _compress(self, bw, llen, lcode, dlen, dcode):
        send = bw.send
        for dist, lc in self.syms:
            if dist == 0:
                send(lcode[lc], llen[lc])
                continue
            code = LEN_CODE[lc]
            send(lcode[code + 257], llen[code + 257])
            if EXTRA_L[code]:
                send(lc - BASE_LEN[code], EXTRA_L[code])
            dist -= 1
            code = d_code(dist)
            send(dcode[code], dlen[code])
            if EXTRA_D[code]:
                send(dist - BASE_DIST[code], EXTRA_D[code])
        send(lcode[END_BLOCK], llen[END_BLOCK])


def _match_length(win, cur, scan, best, scan_int):
    """Bytes `cur` shares with `scan` (at most MAX_MATCH), or 0 when the two bytes ending
    a match longer than `best` already differ - longest_match()'s scan_end pre-check.
    Bytes 0-2 need no check: chain members share scan's 3-byte hash, which fixes them."""
    if win[cur + best] != win[scan + best] or win[cur + best - 1] != win[scan + best - 1]:
        return 0
    diff = int.from_bytes(win[cur:cur + MAX_MATCH], "little") ^ scan_int
    return ((diff & -diff).bit_length() - 1) >> 3 if diff else MAX_MATCH


class Deflater:
    """deflate.c deflate_slow() over a literal emulation of zlib's sliding window.

    Positions are WINDOW coordinates, as in zlib: the window is 2 * W bytes, slides down
    by W when strstart reaches W + MAX_DIST, and a hash-chain entry of 0 is NIL (so the
    byte at window offset 0 is never a match candidate, exactly as in zlib)."""

    def __init__(self, data):
        self.data, self.pos = bytes(data), 0
        self.win = bytearray(2 * W)
        self.head, self.prev = [0] * (HMASK + 1), [0] * W
        self.strstart = self.lookahead = self.block_start = 0
        self.match_start = self.prev_match = self.match_available = 0
        self.match_length = self.prev_length = MIN_MATCH - 1
        self.block, self.bw = Block(), BitWriter()

    def run(self):
        while self._step():
            pass
        if self.match_available:
            self.block.lit(self.win[self.strstart - 1])
            self.match_available = 0
        self._flush(1)
        return bytes(self.bw.out)

    def _step(self):
        if self.lookahead < MIN_LOOKAHEAD:
            self._fill()
            if self.lookahead == 0:
                return False
        hash_head = self._insert(self.strstart) if self.lookahead >= MIN_MATCH else 0
        self.prev_length, self.prev_match = self.match_length, self.match_start
        self.match_length = MIN_MATCH - 1
        if hash_head and self.prev_length < LAZY and self.strstart - hash_head <= MAX_DIST:
            self._find_match(hash_head)
        if self.prev_length >= MIN_MATCH and self.match_length <= self.prev_length:
            self._emit_match()
        else:
            self._emit_literal()
        return True

    def _find_match(self, hash_head):
        length = self._longest_match(hash_head)
        if length == MIN_MATCH and self.strstart - self.match_start > TOO_FAR:
            length = MIN_MATCH - 1             # a 3-byte match this far costs more than it saves
        self.match_length = length

    def _emit_match(self):
        start, plen = self.strstart, self.prev_length
        max_insert = start + self.lookahead - MIN_MATCH
        bflush = self.block.match(start - 1 - self.prev_match, plen - MIN_MATCH)
        self.lookahead -= plen - 1
        for p in range(start + 1, min(start + plen - 1, max_insert + 1)):
            self._insert(p)
        self.strstart = start + plen - 1
        self.match_available, self.match_length = 0, MIN_MATCH - 1
        if bflush:
            self._flush(0)

    def _emit_literal(self):
        if self.match_available and self.block.lit(self.win[self.strstart - 1]):
            self._flush(0)                    # FLUSH_BLOCK_ONLY, before strstart moves
        self.match_available = 1
        self.strstart += 1
        self.lookahead -= 1

    def _insert(self, p):
        w = self.win
        h = ((w[p] << 10) ^ (w[p + 1] << 5) ^ w[p + 2]) & HMASK
        head = self.head[h]
        self.prev[p & WMASK] = head
        self.head[h] = p
        return head

    def _longest_match(self, cur):
        win, scan, best = self.win, self.strstart, self.prev_length
        chain = CHAIN >> 2 if best >= GOOD else CHAIN
        nice = min(NICE, self.lookahead)
        limit = scan - MAX_DIST if scan > MAX_DIST else 0
        scan_int = int.from_bytes(win[scan:scan + MAX_MATCH], "little")
        prev = self.prev
        while True:
            length = _match_length(win, cur, scan, best, scan_int)
            if length > best:
                self.match_start, best = cur, length
                if length >= nice:
                    break
            cur = prev[cur & WMASK]
            chain -= 1
            if cur <= limit or chain == 0:
                break
        return min(best, self.lookahead)

    def _fill(self):
        """fill_window(): slide when needed, then read as much input as fits."""
        while True:
            more = 2 * W - self.lookahead - self.strstart
            if self.strstart >= W + MAX_DIST:
                self._slide(more)
                more += W
            if self.pos >= len(self.data):
                return
            n = min(more, len(self.data) - self.pos)
            at = self.strstart + self.lookahead
            self.win[at:at + n] = self.data[self.pos:self.pos + n]
            self.pos += n
            self.lookahead += n
            if self.lookahead >= MIN_LOOKAHEAD:
                return

    def _slide(self, more):
        self.win[0:W - more] = self.win[W:2 * W - more]
        self.match_start -= W
        self.strstart -= W
        self.block_start -= W
        self.head = [m - W if m >= W else 0 for m in self.head]
        self.prev = [m - W if m >= W else 0 for m in self.prev]

    def _flush(self, last):
        bs = self.block_start
        stored = bytes(self.win[bs:self.strstart]) if bs >= 0 else None
        self.block.flush(self.bw, stored, last)
        self.block, self.block_start = Block(), self.strstart


def zlib_stream(data):
    """The zlib stream stock zlib's compress2(data, 6) returns, computed here."""
    return (b"\x78\x9c" + Deflater(data).run()
            + struct.pack(">I", zlib.adler32(data) & 0xFFFFFFFF))


# A known-answer probe: XML-like text with near and far repeats, so lazy matching, the
# TOO_FAR rule and a dynamic block are all exercised.  zlib-ng differs on it.
PROBE = b"".join(b'<note pos="%d" key="%d" len="%d" vol="100"/>\n'
                 % (i * 48 % 1931, 36 + i * 7 % 41, 12 + i % 5) for i in range(240))
_host_is_stock = []


def host_is_stock():
    """True when the host libz provably writes stock zlib's level-6 bytes."""
    if not _host_is_stock:
        stock = "ng" not in zlib.ZLIB_RUNTIME_VERSION.lower()
        _host_is_stock.append(stock and zlib.compress(PROBE, 6) == zlib_stream(PROBE))
    return _host_is_stock[0]


def compress(data):
    """Stock zlib's level-6 zlib stream for `data`, on any host."""
    return zlib.compress(data, 6) if host_is_stock() else zlib_stream(data)

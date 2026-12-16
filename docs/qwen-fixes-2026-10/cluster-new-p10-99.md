FIXED

# cluster new-p10-99 — malformed ZIP lengths can overflow the reader's signed offsets

## What this round changes

Round 1 of this unit closed the finding ALREADY-FIXED: the int overflow it describes was fixed on the branch by
commit `53566fd20b`, with `decodeCentral` computing the next-record cursor in `qint64` and refusing it past the
file. Review rejected that closure on the finding's second half — `src/core/DawProjectZipRead.cpp:275` checked a
complete record against the **file's** size, not against the **declared central directory**, so a record whose name,
extra field or comment ran from inside the directory into the end record was accepted by both readers. QA's own
correction was dropped for exceeding the 40-product-line limit, so this round implements it:

```
$ git diff --numstat -- src include plugins
17	15	src/core/DawProjectZipRead.cpp
```

32 product lines changed (17 insertions, 15 deletions), inside the limit. The test file adds 49 lines.

The remaining defect is REAL (the reviewer reproduced it, and this session reproduced it again). The overflow half
stays fixed by `53566fd20b`, an ancestor of HEAD. Verdict for the unit as a whole: **FIXED**.

## The fix at the cause

The declared directory's end is where the end record starts, and `findEndOfCentralDirectory` already requires the
declared size and offset to land exactly there. `locateDirectory` now hands that position to the reader:

- `src/core/DawProjectZipRead.cpp:214-215` — `locateDirectory` takes `int* directoryEnd`; `:246` sets
  `*directoryEnd = endOffset;  // the declared directory ends where the end record starts`.
- `:256` — `decodeCentral(const QByteArray& bytes, int directoryEnd, int cursor, CentralEntry* entry, int* next)`.
- `:259` — the 46-byte header must fit the directory (`headerAt + CentralHeaderSize > directoryEnd` is refused),
  which also keeps the negative-cursor refusal from round 1.
- `:266` — the name must fit (`nameAt + nameLength > directoryEnd` is refused).
- `:274-276` — the extra field and the comment are added in `qint64` and refused past the directory
  (`following > directoryEnd`), so neither can cross into the end record, and the sum still cannot overflow.
- `:285-297` — `holdsRecordPastCount` (the ZIP64-sentinel walk) takes the same `directoryEnd`, passes it to
  `decodeCentral`, and its trailing position check is `static_cast<qint64>(cursor) + CentralHeaderSize <=
  directoryEnd`.
- `:569` and `:575` — `scanDirectory` takes the same `directoryEnd` and passes it to `decodeCentral`.
- `:598-600` and `:615` — `dawProjectZipReadTolerant` keeps the position and hands it to both walkers.

Both directory walkers now share one boundary, and `decodeCentral` has no caller left that bounds a record with
`bytes.size()`.

## What I ran this session (unpiped exit codes)

Run from the worktree; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-99.r2/logs`.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target DawProjectDeflateImportTest -j4` (test added, fix absent) | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **8** | `test-1-red.log` |
| 3 | `cmake --build build --target DawProjectDeflateImportTest -j4` (fix applied) | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **0** | `test-2-green.log` |
| 5 | `cd build/tests && ctest -R 'DawProject' --output-on-failure` | **0** | `test-3-family-green.log` |
| 6 | `git diff -- src/core/DawProjectZipRead.cpp > <logs>/fix.patch` | 0 | `fix.patch` |
| 7 | `git apply -R <logs>/fix.patch` | 0 | |
| 8 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-3-red4b.log` |
| 9 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **8** | `test-4-red4b.log` |
| 10 | `git apply <logs>/fix.patch` | 0 | |
| 11 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-4-green4b.log` |
| 12 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **0** | `test-5-green4b.log` |
| 13 | `cd build/tests && ./DawProjectDeflateImportTest` | **0** | `test-6-green-binary.log` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

Step 2 is RED without the fix — one slot fails, and it is the new one:

```
FAIL!  : DawProjectDeflateImportTest::centralFieldsMustStayWithinTheDeclaredDirectory() 'entries.empty()'
         returned FALSE. (a record whose name crosses the directory end was read as an entry)
   Loc: [../../tests/src/core/DawProjectDeflateImportTest.cpp(800)]
Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted, 884ms
```

Step 4/5 GREEN with the fix: `100% tests passed out of 1` and `100% tests passed out of 3`
(`DawProjectInterchangeRoundTripTest`, `DawProjectDeflateImportTest`, `ControlDawProjectExportLoss`).

Step 9 is the 4b RED with the product patch reversed: the same slot fails at the same line
(`Totals: 21 passed, 1 failed, 881ms`). Step 12 is the 4b GREEN after `git apply` restored it, and step 13 runs the
binary directly so the totals are visible:

```
Totals: 22 passed, 0 failed, 0 skipped, 0 blacklisted, 881ms
```

Step 14, the gate table (`gates-1.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Test matrix

| path | case | evidence |
|---|---|---|
| normal | a stored entry inside the declared directory still reads; STORE and DEFLATE fixtures, data descriptors, both readers, round trip and export | control assertions at the top of the new slot (`entries.size() == 1`, no deviation) and the other 21 slots; `DawProject` family 3/3 (steps 4, 5, 13) |
| failure | a record whose name, extra field or comment crosses the declared directory end into the end record | new slot `centralFieldsMustStayWithinTheDeclaredDirectory`, three crossings in one loop (`:788-807`), RED at `:800` (steps 2 and 9), GREEN (steps 4, 12, 13) |
| exhaustion | 65,535-record classic directory; the ZIP64 entry-count sentinel and its walk | `aClassicDirectoryOfExactly65535EntriesReadsInFull` and `aZip64OverflowOfTheEntryCountIsRefusedNotTruncated` still pass; `holdsRecordPastCount` now gets the same boundary (`:285-297`) |
| reconfiguration | strict reader (`dawProjectZipRead`) and tolerant reader (`dawProjectZipReadTolerant`) on the same damaged file; read-fault seam | each crossing asserts both readers in the new slot (`:797-806`); `aFailedReadIsNamedAsARead` passes |
| audio thread | not reachable: container import code, no process or per-period path | `src/core/DawProjectZipRead.cpp` has no audio entry point; the change adds no allocation outside the existing read path |
| platform | plain C++/Qt arithmetic, Qt per-slot temp dir, no POSIX-only call | built and run here; nothing platform-specific added |

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
The test was written first and run against the unmodified product code: step 1 (build, EXIT=0) and step 2
(ctest, EXIT=8) fail exactly at `centralFieldsMustStayWithinTheDeclaredDirectory`, `:800`. With the fix: build
EXIT=0, ctest EXIT=0. For 4b the product patch alone was reversed (`fix.patch`, `git apply -R`, EXIT=0), rebuilt
(EXIT=0) and run: EXIT=8, same slot, same line; restored (`git apply`, EXIT=0), rebuilt (EXIT=0): EXIT=0, and the
binary run shows `22 passed, 0 failed`.

**The test is deterministic: no wall-clock timing, sleeps or races.**
It builds a ZIP in memory with the test's own `buildZip`, writes it to Qt's per-slot `QTemporaryDir`, and derives
the declared directory end from the end record's own offset field. One `quint16` length field per case is set to
`endRecord - base + 1` — one byte past the declared end — and the result is a pure function of those bytes. No
clock, sleep, thread, environment variable or ordering dependence; the untouched container is read first as a
control.

**The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.**
`decodeCentral` has exactly two callers, `holdsRecordPastCount` (`:292`) and `scanDirectory` (`:575`), and both now
pass the declared `directoryEnd`; a search for `decodeCentral(`, `scanDirectory(`, `locateDirectory(` and
`holdsRecordPastCount(` returns only `src/core/DawProjectZipRead.cpp`, so no caller was missed. Every other offset in
the reader keeps its own check: `locateDirectory` (`:237-243`, `qint64 offset + size`), `locateBody` (`:323-347`,
`qint64`, checked against the file before the `int` cast), `findEndOfCentralDirectory` (`:199-211`). The writer does
not consume these lengths.

**No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
hit other callers that legitimately exceed it.**
The bound is the declared directory's own end, which the writer sets to exactly where its end record starts, so every
archive this program writes passes; the normal-path control in the new slot and the whole `DawProject` family
(3/3, steps 5 and 13) confirm STORE, DEFLATE, data descriptors, the `retain` filter, the 65,535-record directory and
the ZIP64 sentinel cases. No public signature changed outside this translation unit (the helpers are in an anonymous
namespace), so no other target needed rebuilding; `DawProjectDeflateImportTest` and the `DawProject` family were
rebuilt and run.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
The unit's verdict is FIXED, not ALREADY-FIXED. The part that was already fixed in round 1 is the signed overflow:
`53566fd20b` made `decodeCentral` compute the cursor in `qint64` and refuse it past the file; that code is still
present at `:274-277`, now bounded by `directoryEnd` instead of `bytes.size()`. The residual defect — the boundary
review found — is fixed here at `:259`, `:266` and `:276`.

**Limits of this evidence.** The three crossings the test drives are the name, the extra field and the comment. The
header-fit guard at `:259` is the same check on the same boundary but a fixture whose 46-byte header alone crosses
the end would need a synthetic signature placed inside the directory; it is not driven separately. The near-2-GiB
wrap still has no fixture (it needs ~2 GiB); the overflow is removed by construction and its regression from round 1
still passes.

## Prevention

One function, `decodeCentral`, owns the whole-record boundary and both walkers take the directory end from one place
(`locateDirectory`), so a future record-scoped check has one door to go through. The new slot is registered in
`tests/upstream-modifications.txt` for this change and runs in the `DawProject` ctest family.

## Other findings

- None outside this finding. The control assertions in the new slot also re-prove that a well-formed container with
  one stored entry still reads with no deviation, which the earlier round's slot did not assert.

## Results of the completion check

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-99
PRE-SUBMIT CHECK for new-p10-99
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p10-99.md
  PASS  tests added or changed - tests/src/core/DawProjectDeflateImportTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

Log: `submit-check-1.log`.

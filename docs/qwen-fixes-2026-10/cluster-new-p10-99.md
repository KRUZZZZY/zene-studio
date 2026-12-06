ALREADY-FIXED

# cluster new-p10-99 — malformed ZIP lengths can overflow the reader's signed offsets

## Finding

`src/core/DawProjectZip.cpp:442-452` (historical): the central-directory name and extra-field lengths are added to
`int` offsets without checked arithmetic or a bounds check, so a container near 2 GiB can wrap the next cursor
negative and make the following entry read at a negative offset.

## Decision: ALREADY-FIXED on this branch

The reported defect is the next-record cursor of the DAWproject container's central-directory decoder. It was fixed
on this branch before this run, by commit `53566fd20b` ("cluster new-p23-79: the central directory's next-record
cursor is checked and computed past int"), which is an ancestor of HEAD:

```
$ git merge-base --is-ancestor 53566fd20b HEAD; echo $?
0
```

The finding's historical lines map onto that code. At `40104e2369^` (the last commit where the reader lived in
`DawProjectZip.cpp`; `40104e2369` is the commit that split it out, `git log --diff-filter=A`), lines 444-458 read:

```
444  const quint16 nameLength = readU16(bytes, cursor + 28);
445  const quint16 extraLength = readU16(bytes, cursor + 30);
446  const quint16 commentLength = readU16(bytes, cursor + 32);
447  const quint32 localOffset = readU32(bytes, cursor + 42);
448  const int nameAt = cursor + CentralHeaderSize;
449  if (nameAt + nameLength > bytes.size())
...
458  cursor = nameAt + nameLength + extraLength + commentLength;
```

Only the name (`:449`) is checked; the extra field and the comment are added in `int` with no check, exactly as the
finding says. At `53566fd20b^` the same sum was `src/core/DawProjectZipRead.cpp:267`.

### The code at HEAD

- `src/core/DawProjectZipRead.cpp:255-262` — `decodeCentral` converts the `int` cursor to `qint64 headerAt`, refuses
  `headerAt < 0`, and requires `headerAt + CentralHeaderSize <= bytes.size()` before it reads the signature.
- `:263-265` — `nameLength` is read, `nameAt` is `qint64`, and `nameAt + nameLength > bytes.size()` is refused.
- `:273-276` — `const qint64 following = nameAt + nameLength + readU16(bytes, cursor + 30) +
  readU16(bytes, cursor + 32);` is refused when `following > bytes.size()`; only then is it cast to `int` as `*next`.
  The four lengths can no longer sum past `INT_MAX` (the reader refuses a file past 2 GiB, `:174-183`), and a cursor
  that does not fit the file never becomes the next cursor.
- `:284-298` — `holdsRecordPastCount` walks that same cursor and its trailing position check is `qint64`
  (`static_cast<qint64>(cursor) + CentralHeaderSize <= bytes.size()`), so it cannot wrap either.
- `src/core/DawProjectZipShared.h:53-65` — `readU16`/`readU32` index `QByteArray::operator[]` with no bounds check;
  the guards above are what keep every one of their offsets inside the file.

The fix is committed with its regression slot: `aCentralRecordRunningPastTheEndRefusesTheDirectory`
(`tests/src/core/DawProjectDeflateImportTest.cpp:730-759`, slot at `:736`). It was written for the same defect one
step short of the wrap — the same unchecked sum, refused by the same check.

## What I ran this session (unpiped exit codes)

Run from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-99`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-99.r1/logs`.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | 0 | `test-1-head-green.log` |
| 3 | `git show 53566fd20b -- src/core/DawProjectZipRead.cpp > <logs>/p23-79-fix.patch` | 0 | `p23-79-fix.patch` |
| 4 | `git apply --check -R <logs>/p23-79-fix.patch` | 0 | |
| 5 | `git apply -R <logs>/p23-79-fix.patch` | 0 | |
| 6 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-2-red.log` |
| 7 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **8** | `test-2-red.log` |
| 8 | `git apply <logs>/p23-79-fix.patch` | 0 | |
| 9 | `git status --porcelain` | 0 (no output) | |
| 10 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-3-green.log` |
| 11 | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure` | **0** | `test-3-green.restored.log` |
| 12 | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | `build-4-roundtrip.log` |
| 13 | `cd build/tests && ctest -R 'DawProject' --output-on-failure` | **0** | `test-5-family-green.log` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-before-commit.log` |

Step 7 is the RED proof: with the committed fix reversed (the tree then held the finding's original `int` sum at
`:267`), the suite fails exactly one slot:

```
FAIL!  : DawProjectDeflateImportTest::aCentralRecordRunningPastTheEndRefusesTheDirectory() 'entries.empty()'
         returned FALSE. (a record whose fields run past the end of the file was read as an entry)
   Loc: [../../tests/src/core/DawProjectDeflateImportTest.cpp(752)]
Totals: 20 passed, 1 failed, 0 skipped, 0 blacklisted, 835ms
0% tests passed, 1 tests failed out of 1
```

Step 11 is the GREEN proof: fix restored, `100% tests passed out of 1`, EXIT=0. Step 13 widens it to the whole
`DawProject` family:

```
1/3 Test #449: DawProjectInterchangeRoundTripTest ...   Passed    1.68 sec
2/3 Test #450: DawProjectDeflateImportTest ..........   Passed    0.91 sec
3/3 Test #985: ControlDawProjectExportLoss ..........   Passed    2.96 sec
100% tests passed, 0 tests failed out of 3
```

One earlier family attempt (`test-4-family.log`, EXIT=8) is reported here rather than hidden: it failed with
`449 - DawProjectInterchangeRoundTripTest (Not Run)` because that binary had never been built. Step 12 built it and
step 13 is the run that counts.

Step 14, the gate table (`gates-before-commit.log`):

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

The gates were run again with this report in the tree (`gates-with-report.log`, EXIT=0, the same eight PASS lines),
and `submit_check.py` re-ran them on the committed tree in its own gate item (`submit-check-2.log`, PASS).

No product file changed this session: after step 8, `git status --porcelain` printed nothing and `git diff --stat`
was empty. The only file added by this job is this report.

## Test matrix

| path | case | evidence |
|---|---|---|
| normal | a stored entry and a DEFLATE entry read back, both readers, the XML documents parsed | the 20 other slots of `DawProjectDeflateImportTest` plus `DawProjectInterchangeRoundTripTest` and `ControlDawProjectExportLoss`, PASS at HEAD (`test-1-head-green.log`, `test-5-family-green.log`) |
| failure | a central record whose declared extra field runs past the file | `aCentralRecordRunningPastTheEndRefusesTheDirectory`, RED EXIT=8 (`test-2-red.log`), GREEN EXIT=0 (`test-3-green.restored.log`) |
| exhaustion | 65,535-record classic directory; the ZIP64 entry-count sentinel | `aClassicDirectoryOfExactly65535EntriesReadsInFull`, `aZip64OverflowOfTheEntryCountIsRefusedNotTruncated`, PASS in the same runs |
| reconfiguration | the strict reader (`dawProjectZipRead`) and the tolerant one (`dawProjectZipReadTolerant`) on the same malformed file; the read-fault seam | asserted inside the regression slot itself (`:751-758`) and `aFailedReadIsNamedAsARead`, PASS |
| audio thread | not reachable: the reader is import/container code, no process, render or per-period path | `src/core/DawProjectZipRead.cpp` has no audio entry point; no product change was made |
| platform | plain C++/Qt file arithmetic and Qt's per-slot test temp dir; no POSIX or Windows-only call in the test | test builds and runs on this box; no platform seam added |

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
The product change here is the already-committed fix `53566fd20b`. Reversing it (steps 3-5, all EXIT=0), rebuilding
(step 6, EXIT=0) and running the suite gave EXIT=8 with the single failure quoted above; restoring it (step 8,
EXIT=0), rebuilding (step 10, EXIT=0) and rerunning gave EXIT=0. So the test detects exactly this defect and passes
with the fix in place.

**The test is deterministic: no wall-clock timing, sleeps or races.**
It builds a 126-byte ZIP in memory (`buildZip`), writes it with `writeFile` into Qt's per-slot `QTemporaryDir`, and
mutates one 16-bit field — `putU16(zip, central + 30, 40000)` — so the record's declared extra field runs past the
file. No clock, no sleep, no thread, no environment variable, no ordering dependence; the outcome is a pure function
of those bytes.

**The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.**
`decodeCentral` has exactly two callers, `holdsRecordPastCount` (`src/core/DawProjectZipRead.cpp:291`) and
`scanDirectory` (`:574`); both use `next` only after the file-bounds check, and the former's trailing check is
`qint64` too (`:296-297`). Every other offset in the reader is already wide and checked: `locateDirectory`
(`:237-243`, `qint64 offset + size`), `locateBody` (`:323-347`, `qint64 headerAt`/`bodyAt`, checked against
`bytes.size()` before the `int` cast), `findEndOfCentralDirectory` (`:199-211`, reads only inside the record it
found). The writer (`src/core/DawProjectZip.cpp`) never consumes these lengths; it emits its own and preflights the
archive size. A search for the three central-directory signatures found no other decoder in `src/` or `include/`.

**No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
hit other callers that legitimately exceed it.**
No limit or check was added this session, and no product file changed (`git status --porcelain` empty after step 8).
The whole `DawProject` ctest family — round trip, DEFLATE import, export loss — passes 3/3 at HEAD (step 13), which
covers both readers, STORE and DEFLATE, data descriptors, the `retain` filter, a 65,535-record directory and the
ZIP64 sentinel refusal.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
`src/core/DawProjectZipRead.cpp:273-276`: the next cursor is `const qint64 following = nameAt + nameLength +
readU16(...) + readU16(...)`, refused when `following > bytes.size()`, and only then `*next = static_cast<int>
(following)`. With `headerAt < 0` refused at `:258` and `holdsRecordPastCount` widened at `:296`, no malformed length
can produce a negative or past-the-end cursor. The fix is commit `53566fd20b`, an ancestor of HEAD.

**Limits of this evidence.** The wrap itself (a container within ~64 KiB of `INT_MAX` bytes) needs a ~2 GiB fixture
that no unit slot in this suite builds; the regression drives the same unchecked sum one step short of the wrap and
the fix removes the overflow by construction. The `f1`/`git apply` steps reverse a *committed* fix rather than a
working-tree edit, because this job found no remaining defect to edit.

## Prevention

The reader now routes every central-directory offset through one function, `decodeCentral`, which is where both the
`scanDirectory` walk and the ZIP64 count check meet. The regression slot is registered in
`tests/upstream-modifications.txt` (line for `DawProjectDeflateImportTest.cpp`, cluster new-p23-79) and runs in the
`DawProject` ctest family, so any future edit that reintroduces narrow cursor arithmetic in that function fails here.

## Other findings

- `decodeCentral` bounds a record against the end of the **file** (`bytes.size()`), not against the declared
  central-directory end, whose position is known at `:237-243` and is guaranteed by `findEndOfCentralDirectory` to
  equal the end record's offset. A record inside the directory whose comment/extra length crosses into the end
  record is still bounded by the file and cannot read out of bounds, but it can be accepted and listed with bytes
  from the end record before the next decode reports a truncated directory. A narrow hardening follow-up would pass
  the directory end into `decodeCentral` and refuse `following > directoryEnd`. Not done here: it would change which
  malformed records are accepted, beyond the overflow this finding reports, and the branch already carries its fix.
  I did not run a container for this case, so the parse consequence is a reading of `:273-275`, not a measured
  result.

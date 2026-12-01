FIXED — cluster new-p18-27: a rejected overrun chunk was not counted against the total inflation limit

## Finding

`src/core/DawProjectZipRead.cpp` bounded the aggregate bytes a container may decompress
(`DawProjectZipLimits::maxTotalBytes`, default 1 GiB) with `report.inflatedBytes`, which `materialise()` increases by
`sink.produced`. `absorb()` tested the per-entry declaration **before** touching `sink.produced`, so a chunk that
overran the declaration was thrown away whole and contributed 0 to the total.

## Decision: REAL

Evidence on the pre-fix code (this branch, before the change):

- `src/core/DawProjectZipRead.cpp:426-433` (pre-fix) — `absorb()` opened with
  `if (sink->produced + count > expected) { return false; }`, before the CRC update and before `sink->produced += count`.
- `src/core/DawProjectZipRead.cpp:447-451` (pre-fix) — `drain()` computes `made = want - stream->avail_out` and calls
  `absorb()`; a `false` returns `DecodeStatus::Overrun` with the chunk's bytes never counted.
- `src/core/DawProjectZipRead.cpp:446` — `want = min(InflateChunkBytes, expected - sink->produced + 1)`, so one
  `inflate()` call can make a **whole 64 KiB chunk**, not one byte. The rejected unit is the chunk.
- `src/core/DawProjectZipRead.cpp:528` — `materialise()` adds `sink.produced` to `report.inflatedBytes`; hence the
  aggregate limit never sees those bytes.
- `include/DawProjectInterchange.h:445` — the field's own contract: "every byte decoded, good entry or not: what the
  total bound counts". The reader did not honour it.

The RED run below measures it: eight entries that each declared 65,535 and really held 65,536 left
`report.inflatedBytes` at **0** after 8 × 65,536 bytes had been inflated. A container of such entries (65,535 of them
fit a classic directory) inflates several GiB while the 1 GiB total limit reads zero.

## The fix

`src/core/DawProjectZipRead.cpp` only; no header changed.

- `:428-435` — `absorb()` now updates the CRC and `sink->produced` first, then checks `sink->produced > expected` and
  returns false. The bytes are counted whether or not they fit; the body is still appended only when they fit, so a
  rejected entry's bytes are never handed back as an entry.
- `:450-456` — `drain()` calls `absorb()` on what `inflate()` actually made, whatever the status, and only then applies
  the status branches. `Z_BUF_ERROR` → `Truncated` and any other error → `Damaged` keep their priority over
  `Overrun`; the only difference on those paths is that bytes produced before the error report now count too.
- `:526-528` — unchanged and now correct: `scan.report->inflatedBytes += sink.produced` sees every decoded byte, and
  `sizeAcceptable()` (`:399-407`) enforces the total with the updated accumulator on the next entry.

Callers and siblings checked:

- `decode()`'s STORE branch (`:484-486`) sets `produced = entry.compressed`, and `sizeAcceptable()` (`:384-390`)
  already refuses a STORE entry whose compressed and uncompressed sizes differ, so STORE has no equivalent gap.
- `inflatedBytes` has one reader (`sizeAcceptable`, `:399`) and one writer (`materialise`, `:528`); both were checked.
- Both reader entry points reach `drain()` through `dawProjectZipReadTolerant`: the importer
  (`src/core/DawProjectRead.cpp:502`, default limits) and the strict `.mmpz` v2 path
  (`src/core/DawProjectZipRead.cpp:616`, `allowDeflate=false`, so no DEFLATE entry is decoded there).
- The writer (`src/core/DawProjectZip.cpp`) never emits a lying entry, so no written data changes meaning.

## Regression tests

`tests/src/core/DawProjectDeflateImportTest.cpp` (the existing class for this reader; no new file, so no registration
change).

1. New: `overrunChunksStillCountAgainstTheTotalBound` (`:574-612`). Eight raw-DEFLATE entries, each declaring 65,535
   (`64 * 1024 - 1`) and really holding 65,536 zero bytes, so the first `inflate()` call fills one chunk and that chunk
   is the overrun. Limits: `maxEntryBytes = 65,536`, `maxTotalBytes = 4 × 65,536`. Expects `inflatedBytes == 262,144`
   (four decoded entries), four `corrupt_entry` deviations and four `total_oversized` ones. On the pre-fix code all
   eight decode and `inflatedBytes` is 0.
2. Corrected: `decompressionIsBoundedPerEntryAndInTotal` (`:496`). Its lying bomb (4 MiB declared as 1000) now
   contributes the 1,001 bytes it really produced, so the expected total moves from `2 * block.size()` to
   `2 * block.size() + liar.uncompressed + 1` — a larger, stricter number. The old value asserted the defect; no other
   assertion in that test changed.

Test matrix (step 3): normal path — the 11 pre-existing tests in the class (honest STORE and DEFLATE containers, data
descriptors, `retain`); failure — the new test's overrun; exhaustion — the same test's four `total_oversized`
refusals; reconfiguration — the new test sets `maxEntryBytes`/`maxTotalBytes` explicitly, `decompressionIsBounded…`
uses 1 MiB, and the defaults are exercised by `DawProjectInterchangeRoundTripTest`; audio thread — the reader runs in
the `dawproject.*` command handlers, not on the audio thread, and nothing here is allocation-free-critical; platforms —
zlib is a required dependency (`src/CMakeLists.txt:436-438`, `ZLIB REQUIRED`, `ZENE_HAVE_ZLIB`), so the DEFLATE tests
build everywhere, and the diff uses no Qt-6-only API.

## Commands and results

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-27.r1/logs/`. Builds `-j4`; ctest run from `build/tests`.

| Step | Command | EXIT | Log and result |
|---|---|---|---|
| RED build | `cmake --build build --target DawProjectDeflateImportTest -j4` | **0** | `build-1-red.log` — `Built target DawProjectDeflateImportTest` |
| RED test (fix absent) | `ctest -R DawProjectDeflateImportTest --output-on-failure` | **8** | `test-1-red.log` — `FAIL! …overrunChunksStillCountAgainstTheTotalBound()`: `Actual (report.inflatedBytes): 0`, `Expected (4 * Produced): 262144`; `FAIL! …decompressionIsBoundedPerEntryAndInTotal()`: actual 819200, expected 820201; `Totals: 13 passed, 2 failed` |
| GREEN build | same build command | **0** | `build-2-green.log` |
| GREEN test (fix applied) | same ctest command | **0** | `test-2-green.log` — `100% tests passed out of 1`, `Test #424 … Passed 0.84 sec` |
| 4b, patch out | `git diff -- src/core/DawProjectZipRead.cpp > …/logs/fix.patch` (`0`); `git apply -R …/logs/fix.patch` (`0`) | **0** | `4b-revert.log` — `diff EXIT=0`, `apply-R EXIT=0`, only the test file left modified |
| 4b, rebuild without fix | same build command | **0** | `build-3-reverted.log` |
| 4b, test without fix | same ctest command | **8** | `test-3-reverted.log` — same two failures, `inflatedBytes` actual 0, `Totals: 13 passed, 2 failed` |
| 4b, patch back | `git apply …/logs/fix.patch` | **0** | `4b-restore.log` — both files modified again |
| 4b, rebuild with fix | same build command | **0** | `build-4-restored.log` |
| 4b, test with fix | same ctest command | **0** | `test-4-restored.log` — `100% tests passed out of 1` |
| Family build | `cmake --build build -j4 --target zene DawProjectInterchangeRoundTripTest ProjectContainerTest ProjectContainerEntriesTest ProjectContainerSaveTest ProjectContainerSaveAsGuiTest` | **0** | `build-5-family.log` — `Built target zene`, `Built target lmmsobjs`, all five tests |
| Family test | `ctest -R "DawProjectInterchangeRoundTripTest\|DawProjectDeflateImportTest\|ProjectContainerTest\|ProjectContainerEntriesTest\|ProjectContainerSaveTest\|ProjectContainerSaveAsGuiTest" --output-on-failure` | **0** | `test-5-family.log` — 6/6 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1-feature-check.txt` — all 8 rows PASS, `RESULT: PASS` |
| Manifest RED, exact `red_command` from `logs/proof.json` (revert the committed product hunk, build, test) | `git diff c4ba97598f~1 c4ba97598f -- src/core/DawProjectZipRead.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch && cmake --build build --target DawProjectDeflateImportTest -j4 && cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure` | **8** | `proof-red.log` — `EXIT=8`, `424 - DawProjectDeflateImportTest (Failed)` |
| Manifest GREEN, exact `green_command` (re-apply, build, test) | `git apply …/logs/fix.patch && cmake --build build --target DawProjectDeflateImportTest -j4 && cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure` | **0** | `proof-green.log` — `100% tests passed out of 1`, `EXIT=0`; `git status --short` empty afterwards |

Gate table (`gates-1-feature-check.txt`):

```
feature-check kads-new-p18-27 (base 3436a808b, 2 changed files)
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

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Reverted: `4b-revert.log`
  `apply-R EXIT=0` → `build-3-reverted.log` EXIT 0 → `test-3-reverted.log` **EXIT 8** with
  `Actual (report.inflatedBytes): 0 / Expected: 262144`. Restored: `4b-restore.log` EXIT 0 →
  `build-4-restored.log` EXIT 0 → `test-4-restored.log` **EXIT 0**. The same pair without the intermediate patch
  round is `test-1-red.log` (EXIT 8) and `test-2-green.log` (EXIT 0).
  Both were re-run from the committed state with the exact `red_command`/`green_command` recorded in
  `logs/proof.json`: `proof-red.log` EXIT 8, `proof-green.log` EXIT 0.
- **Deterministic.** No clock, sleep, thread or environment in the test. The container is built byte by byte by the
  file's own `stored()`/`deflated()`/`buildZip()` helpers from fixed in-memory data (a zero run of 65,536 bytes) and
  written into the test's `QTemporaryDir`. The overrun is the deterministic consequence of
  `want = min(64 KiB, declared - produced + 1)` filling exactly one chunk; no timing is involved.
- **Fix at the cause, and complete.** `absorb()` (`src/core/DawProjectZipRead.cpp:428-435`) and its only caller
  `drain()` (`:450-456`) are the only place bytes are counted; `materialise()` (`:528`) is the only writer of
  `inflatedBytes` and `sizeAcceptable()` (`:399`) its only reader — all four were checked. The STORE branch
  (`:484-486`) has no equivalent gap because `sizeAcceptable()` forces `compressed == uncompressed` for STORE. Both
  reader entry points (`src/core/DawProjectRead.cpp:502`, `src/core/DawProjectZipRead.cpp:616`) go through the same
  `drain()`.
- **No collateral damage.** An honest entry still produces exactly `expected` bytes and `absorb()` returns true as
  before, so STORE and honest DEFLATE containers read identically — proven by the 11 untouched tests in the class and
  by `ProjectContainerTest`, `ProjectContainerEntriesTest`, `ProjectContainerSaveTest`,
  `ProjectContainerSaveAsGuiTest` and `DawProjectInterchangeRoundTripTest` (`test-5-family.log`, 6/6 passed). The
  only behaviour that changes is that bytes a **lying** entry produced past its declaration now count against the
  budget, which is the documented contract (`include/DawProjectInterchange.h:445`). The one existing assertion that
  had to move (`:496`) becomes larger (820,201 instead of 819,200): the old value asserted the defect.
- **Verdict FIXED.** ALREADY-FIXED / FALSE-POSITIVE do not apply; the RED run shows the defect on this branch's HEAD.
- **Realtime, undo, commands.** No audio-path code touched (this is a file-format reader called from the
  `dawproject.*` handlers), no allocation, lock, wait or log added on any audio path, no undo step involved, and no
  control command added — the ControlCommandsSnapshot canary is untouched. No `src/gui` change, so no GUI harness
  artifact is expected.

## Other findings

- None outside this fix. `writeDawProject`/the writer produce honest sizes, so no written container can hit the
  corrected path.

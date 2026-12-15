FIXED

# cluster new-p16-310 — Index scan progress counts duplicate paths more than once

**Finding:** `src/core/BrowserIndex.cpp:177` — `scanned` increments before the `known` check, even
though `admit()` says overlapping roots list a file once. Duplicate paths are excluded from the index
but still inflate the progress count. When scanning overlapping or repeated directories, the status
reports more files scanned than unique files found.

## Verdict: REAL, fixed at the cause

- Before the fix, in `admit()` (`src/core/BrowserIndex.cpp:179-191`):

  ```cpp
  ++walk->status.scanned;
  if (known) { return true; }
  ```

  A duplicate visit (a file already in `Walk::seen`, or already past the cap check as a new path)
  raised `Status::scanned` without adding an entry, so `browser.index_status`, the Search view's
  "Scanning the library: %1 files" line, and the render-queue `library-scan` task all reported
  visits rather than unique files.

- After the fix (`src/core/BrowserIndex.cpp:181-193`): a known path returns `false` before the
  increment, so only a newly seen path is counted — exactly one increment per `entryOf()` admitted
  entry, matching the dedup contract at `Walk::seen` (`src/core/BrowserIndex.cpp:149`) and
  `admit()`'s own comment ("once, however many roots hold it", `:176`).

- Callers/siblings checked:

  - `admit()` has one caller, `walkDirectory()` (`src/core/BrowserIndex.cpp:236`:
    `if (admit(info, walk)) { reportProgress(...) }`). Returning `false` for a duplicate now both
    skips the count and skips the progress publish — which is correct, because `reportProgress`
    (`:208-214`) copies `walk.status.scanned`/`analysed` into the published `Status` every
    `ProgressEvery=64` newly counted files; a duplicate changed neither counter, so publishing
    again would have been a no-op copy of the same numbers.
  - `Status::scanned` readers: `browser.index_status` (`src/core/ControlCommandsBrowserIndex.cpp:97`),
    the Search view scan line (`src/gui/BrowserSearchView.cpp:543`), and the
    `%1 files scanned` task text (`src/core/ControlCommandsRenderQueue.cpp:372-373`). All three
    now report unique files found so far, which is what the finding asked for ("reports more files
    scanned than unique files found" was the symptom). No wire field, command, or description was
    changed, so no control-command snapshot moves.
  - The walked-query sibling `BrowserCatalog::considerPath` (`src/core/BrowserCatalog.cpp:297`
    `++context->scanned`) was **deliberately not changed**: `BrowserQueryResult::scanned` is
    documented as "Files examined (after the kind filter, before the text filter)"
    (`include/BrowserCatalog.h:232`) — visits, not unique files — and `runBrowserQuery` has no
    canonical-path dedup set (`filesUnder` at `src/core/BrowserCatalog.cpp:426` returns one entry
    per path occurrence, including duplicates across roots), so counting examined files there is
    the stated contract, not this finding's defect. Only the index scan, which guarantees
    list-once via `Walk::seen`, had the mismatch.

## Test matrix

`BrowserIndexScanProgressTest` (new file, `tests/src/core/BrowserIndexScanProgressTest.cpp`, guiless;
`scanNow` is synchronous, so no threads, sleeps, clocks or races):

| Path | Case | Where |
|---|---|---|
| normal | one root counts every file once: 3 entries, `scanned == 3` | `::aSingleRootCountsEveryFileOnce` |
| defect | overlapping + repeated roots (`root, sub, root`): 8 visits → 3 unique entries, `scanned == 3`, `entries == 3`, `analysed == 0`, not truncated | `::overlappingRootsCountEachFileOnce` |
| failure / exhaustion | not applicable: features are off (`maxAnalysed=0`), no cap is approached; the `MaxEntries` truncation branch in `admit()` (`!known && found.size() >= MaxEntries`) is unchanged and still returns `false` before any count | — |
| audio thread | `admit()` runs in `scan()` on the worker (`start()`) or the caller (`scanNow()`), never in a process/play path; the change removes one increment and moves one early return — no allocation, lock, wait or log added | — |
| platform | product code is Qt-only and cross-platform (no POSIX, no `QSKIP`); the test uses `QTemporaryDir` + the existing `ZENE_BROWSER_INDEX` seam, like its `BrowserIndexLoadTest`/`BrowserIndexStoreWriteTest` siblings | — |

Registered in `tests/CMakeLists.txt` beside `BrowserIndexStoreWriteTest.cpp`/`BrowserIndexLoadTest.cpp`,
in `tests/fork-sources.txt` and `tests/all-sources.txt` (both in the recipe's sorted position), and
declared in `tests/upstream-modifications.txt` (`tests/CMakeLists.txt` is an upstream-inherited file).

## Commands and their exit codes (all logs under the run's `logs/`)

Builds and ctests were run from the worktree root (`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-310`)
and `build/tests` respectively. ctest only accepts being run from `build/tests` in this lane, so the
command is `ctest -R <Test> --output-on-failure`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only, product unfixed) | `cmake --build build --target zene -j4` then `cmake --build build --target BrowserIndexScanProgressTest -j4` | 0 / 0 | `build-1-red-zene.log`, `build-2-red.log` |
| RED run | `ctest -R BrowserIndexScanProgressTest --output-on-failure` | **8** | `test-1-red.log` |
| failing assertion in that run | `Actual (index.status().scanned): 8` / `Expected (3) : 3` at `BrowserIndexScanProgressTest.cpp:88` | — | `test-1-red.log` |
| GREEN build | `cmake --build build --target BrowserIndexScanProgressTest BrowserIndexLoadTest BrowserIndexStoreWriteTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `ctest -R BrowserIndexScanProgressTest --output-on-failure` | 0 | `test-2-green.log` |
| family (3) | `ctest -R "BrowserIndexScanProgressTest\|BrowserIndexLoadTest\|BrowserIndexStoreWriteTest" --output-on-failure` | 0 | `test-3-family.log` |
| family (8, after building the rest) | `ctest -R "BrowserIndexScanProgressTest\|BrowserIndexLoadTest\|BrowserIndexStoreWriteTest\|BrowserCatalogQueryTest\|BrowserTempoKeyTest\|ControlBrowserCommandsTest\|LibraryBrowserTest\|BrowserCatalogTest" --output-on-failure` | 0 | `test-5-family.log` |

Note: the first 8-test family attempt (`test-4-family.log`, EXIT=8) was not a regression — 4 of the 8
binaries had never been built in this worktree (`Not Run`: executable not found). After building them
(`build-6-family.log`, EXIT=0) the same family passes 8/8 (`test-5-family.log`).

### Step 4b — the test catches the bug

`fix.patch` is `git diff -- src/core/BrowserIndex.cpp` (product files only). Both directions were run
in this session:

```
cd <worktree> && git diff -- src/core/BrowserIndex.cpp > $LOG/fix.patch && git apply -R $LOG/fix.patch
  DIFF_EXIT=0, APPLY_R_EXIT=0
cmake --build build --target BrowserIndexScanProgressTest -j4          BUILD_EXIT=0  (build-7-red4b.log)
cd build/tests && ctest -R BrowserIndexScanProgressTest --output-on-failure
                                                                             EXIT=8   (test-6-red4b.log)
cd <worktree> && git apply $LOG/fix.patch                              APPLY_EXIT=0
cmake --build build --target BrowserIndexScanProgressTest -j4          BUILD_EXIT=0  (build-8-green4b.log)
cd build/tests && ctest -R BrowserIndexScanProgressTest --output-on-failure
                                                                             EXIT=0   (test-7-green4b.log)
```

RED (`test-6-red4b.log`) failure, verbatim:

```
FAIL!  : BrowserIndexScanProgressTest::overlappingRootsCountEachFileOnce() Compared values are not the same
   Actual   (index.status().scanned): 8
   Expected (3)                     : 3
   Loc: [../../tests/src/core/BrowserIndexScanProgressTest.cpp(88)]
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`:

Pre-commit (the `all-sources.txt` recipe derives from `git ls-files`, so an untracked new test
cannot reproduce until it is committed — the same ordering `cluster new-p15-286` records):

```
$ python3 …/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?
EXIT=1
  FAIL  fork-sources            exit 1
  FAIL  all-sources-reproduce   exit 1
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: FAIL
```

Both failures are that one artifact: `build/feature-check/fork-sources.log` (identical in
`all-sources-reproduce.log`) says `all-sources.txt does not match the recipe in its own header`,
with the `-` line `tests/src/core/BrowserIndexScanProgressTest.cpp` — "an entry the recipe does
not derive" because the file was untracked at that point.

Post-commit, the same command is green (`logs/gates-2.log`):

```
$ python3 …/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?
EXIT=0
feature-check kads-new-p16-310 (base c0482f9ec, 7 changed files; …)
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

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-310`
(`logs/submit-check-1.log`, **EXIT=0, RESULT: PASS - submit**): PASS for commits on the branch,
working tree clean, the report, tests added/changed
(`tests/src/core/BrowserIndexScanProgressTest.cpp`), new test files registered in
`tests/CMakeLists.txt`, and gates (`feature_check.py`). It lists five ASK items, answered here
with the evidence above:

- ? (red/green exit codes) — see "Step 4b": reverted **EXIT=8** (`test-6-red4b.log`,
  `scanned=8` vs expected 3), restored **EXIT=0** (`test-7-green4b.log`).
- ? (deterministic) — synchronous `scanNow`, three one-byte files, features off, store path via the
  `ZENE_BROWSER_INDEX` seam; no clock, sleep, thread or race (test matrix above).
- ? (cause and complete, callers/siblings) — `admit()`'s sole increment/caller and the
  `reportProgress` gate (`src/core/BrowserIndex.cpp:189,208-214,236`); the `BrowserCatalog`
  sibling checked and deliberately unchanged (its "files examined" contract,
  `include/BrowserCatalog.h:232`).
- ? (no collateral damage, limits) — store format/load untouched, no limit added; the 8-test family
  passes 8/8 (`test-5-family.log`, EXIT=0).
- ? (ALREADY-FIXED/FALSE-POSITIVE evidence) — not applicable: the verdict is FIXED, with the
  pre-fix lines at `src/core/BrowserIndex.cpp:186-187` and the RED runs as evidence.

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `test-6-red4b.log`, **EXIT=8**, `Actual (index.status().scanned): 8 / Expected (3) : 3`.
  Restored: `test-7-green4b.log`, **EXIT=0**, `1/1 Test #336: BrowserIndexScanProgressTest … Passed`.
- **Deterministic.** No wall-clock, sleeps, threads or races: `scanNow` is synchronous, the tree is
  three one-byte files in two `QTemporaryDir`s, features are off so nothing is decoded, and the store
  path is injected through the existing `ZENE_BROWSER_INDEX` seam. The 8-visit/3-unique shape is a
  property of the fixture, not of machine speed.
- **Fix at the cause, complete.** `admit()` is the only place `Walk::status.scanned` is incremented
  (`src/core/BrowserIndex.cpp:189`, sole `++walk->status.scanned`); its only caller is
  `walkDirectory()` (`:236`), whose `reportProgress` gate (`:208-214`) now correctly fires only when
  a new file was counted. The `MaxEntries` truncation branch is untouched: a new path past the cap
  still sets `truncated` and returns `false` before counting, and exactly `MaxEntries` unique files
  is still not truncated.
- **Sibling checked, deliberately unchanged.** `BrowserCatalog::considerPath`
  (`src/core/BrowserCatalog.cpp:297`) also increments a `scanned`, but its documented contract is
  "files examined" (`include/BrowserCatalog.h:232`) and that walk has no dedup set, so it is not the
  index-scan defect. Changing it would move `BrowserCatalogQueryTest`'s documented expectations
  (`result.scanned == 2` after a tag filter rejects a file) for no finding.
- **No collateral damage.** Old projects and saved data are untouched: the store format, `save()`/
  `loadLocked()`, entry ordering and features are unchanged, so an existing `browser-index.json`
  loads exactly as before (`BrowserIndexLoadTest` passes). No limit or check was added, so no caller
  that legitimately exceeds anything is rejected. The 8-test family passes 8/8 (`test-5-family.log`):
  `BrowserCatalogQueryTest`, `BrowserTempoKeyTest`, `BrowserCatalogTest`,
  `ControlBrowserCommandsTest`, `LibraryBrowserTest`, `BrowserIndexStoreWriteTest`,
  `BrowserIndexLoadTest`, `BrowserIndexScanProgressTest`.
- **Audio thread / undo / commands.** Nothing was added to process/play code; `admit()` runs on the
  scan worker (or the synchronous `scanNow` caller) only. No command was added, removed or
  re-described, so the ControlCommandsSnapshot canary does not move; `browser.index_status` still
  returns the same fields, with `scanned` now counting unique files. No provenance/undo state is
  touched (the index is a cache, not project state).
- **Verdict evidence.** REAL: pre-fix source at `src/core/BrowserIndex.cpp:186-187` (increment before
  the `known` return) versus the dedup contract at `:149` and `:176-178`, reproduced by the RED runs
  above (`scanned=8` for 3 unique files).
- **Gates.** `feature_check.py` records above: pre-commit EXIT=1 with only `fork-sources` and
  `all-sources-reproduce` red for the untracked new test (recipe derives from `git ls-files`);
  post-commit **EXIT=0, RESULT: PASS** — complexity and file-length PASS ("no new item in your
  files"). `submit_check.py` EXIT=0, `RESULT: PASS - submit` (`logs/submit-check-1.log`).

## Other findings

- The walked-query sibling (`src/core/BrowserCatalog.cpp:289-297`) counts duplicate visits in
  `BrowserQueryResult::scanned` when a query's roots overlap, because that walk has no canonical
  dedup set. Its contract says "files examined" (`include/BrowserCatalog.h:232`), so it is
  consistent as documented; if product ever wants unique-file counts there too, it needs its own
  finding and dedup design. Not changed here.

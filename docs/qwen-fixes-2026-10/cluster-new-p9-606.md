FIXED

# cluster new-p9-606 — out-of-range index numbers cast to `qint64` without checks

**Finding:** persisted JSON numbers in `src/core/BrowserIndex.cpp` were converted from `double` to
`qint64` with no finiteness or range check, so a hand-edited `browser-index.json` value such as
`1e100` for `s`, `m` or `built_ms` performed an out-of-range floating-to-integer conversion
(undefined behaviour in C++).

## Verdict: REAL, fixed at the cause

- Before (lines as read at the start of this session, before the fix):
  - `src/core/BrowserIndex.cpp:130-131` (`entryFrom`):

    ```cpp
    e.sizeBytes = static_cast<qint64>(o.value(QStringLiteral("s")).toDouble());
    e.modifiedMs = static_cast<qint64>(o.value(QStringLiteral("m")).toDouble());
    ```

  - `src/core/BrowserIndex.cpp:369` (`loadLocked`):
    `m_status.builtMs = static_cast<qint64>(all.value(QStringLiteral("built_ms")).toDouble());`

    Neither site checked `std::isfinite` nor the `qint64` range. The RED run below shows the
    observed result on this x86_64 box: `1e100` loaded as `-9223372036854775808` (qint64 min) —
    the conversion itself is undefined behaviour, so that value is incidental, not a contract.
- After: one checked helper, `jsonQint64` (`src/core/BrowserIndex.cpp:73-80`), used at all three
  sites — `s`/`m` in `entryFrom` (`src/core/BrowserIndex.cpp:144-145`) and `built_ms` in
  `loadLocked` (`src/core/BrowserIndex.cpp:383`). It returns 0 when the field is not a JSON
  number, is non-finite, or lies outside qint64's range. The upper bound is strict
  (`number >= double(qint64 max)` is rejected) because `double(qint64 max)` rounds up to exactly
  2^63, which is already out of range; `double(qint64 min)` is exactly -2^63 and remains valid.
  This is the same strict-bound pattern the tree already uses in
  `src/gui/SampleRangeFields.cpp:70-71` and `src/core/ControlCommandsRecording.cpp:181-183`.
- Fallback choice: 0 is exactly what a missing or non-number field produced before
  (`QJsonValue::toDouble()` defaults to 0), so old and hand-damaged stores keep loading; the
  entry row itself is kept (only pathless rows are dropped, `src/core/BrowserIndex.cpp:379`),
  matching how invalid feature numbers keep the row with `valid == false`
  (`src/core/BrowserIndex.cpp:114-128`). Downstream, `sizeBytes`/`modifiedMs` are only compared
  for equality (`src/core/BrowserIndex.cpp:155` area, `ControlCommandsBrowserIndex.cpp:184-185`)
  and reported as doubles, and `builtMs` is only reported, so 0 is a safe sentinel — no caller
  depends on overflow wrapping.
- Siblings checked in the same file: the only other `toDouble()` read is
  `finiteFeatureNumber` (`src/core/BrowserIndex.cpp:60-66`), whose values are range-validated
  by `validFeatureValues` (`src/core/BrowserIndex.cpp:97-106`) before the one double→int cast of
  the feature key (`src/core/BrowserIndex.cpp:125`, key is -1 or an integer in 0..11).
  The remaining `static_cast<int>` sites convert container sizes that are capped at
  `MaxEntries` (admit/load paths), and the qint64→double casts in `entryJson`/`save`
  (`src/core/BrowserIndex.cpp:133,392`) are well-defined. No other JSON→qint64 cast exists in
  the file, and `entryFrom` has the single caller `loadLocked`.

## Test matrix

The regression test lives in the existing area file
`tests/src/core/BrowserIndexStoreWriteTest.cpp` (new slot
`outOfRangeIndexNumbersAreLoadedAsZero`, lines 200-236; helper `writeIndexStore`, lines 100-107).
No new file, so no new registration is needed: both changed files were already in
`tests/fork-sources.txt` (`src/core/BrowserIndex.cpp`, `tests/src/core/BrowserIndexStoreWriteTest.cpp`).

| Path | Case | Where |
|---|---|---|
| normal | in-range `s`/`m`/`built_ms` load exactly as before (123 / 456 / 1700000000000) | `BrowserIndexStoreWriteTest::outOfRangeIndexNumbersAreLoadedAsZero` |
| failure | `1e100` / `-1e100` / `1e100` load as 0, entry kept | same test |
| exhaustion / boundary | `9223372036854775808` (= 2^63 as a double) loads as 0; `-9223372036854775808` (= qint64 min) loads exactly | same test |
| reconfiguration / restart | each case is a fresh hand-written store read back through `reload()` (the restart path), via the existing `ZENE_BROWSER_INDEX` seam | same test |
| audio thread | `loadLocked`/`entryFrom` run under the index mutex on the loading/worker thread, never in a process/play path; the helper adds no allocation, lock, wait or log | — |
| platform | product change is standard C++/Qt (`std::isfinite`, `std::numeric_limits<qint64>`), no platform-specific API; test writes plain JSON bytes | — |

## Commands and their exit codes (all logs under the run's `logs/`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only, no product change yet) | `cmake --build build --target BrowserIndexStoreWriteTest -j4` | 0 | `build-1.log` |
| RED run | `cd build/tests && ctest -R BrowserIndexStoreWriteTest --output-on-failure` | **8** | `test-1.log` |
| failing assertion in that run | `Actual (huge.at(0).sizeBytes): -9223372036854775808, Expected (qint64(0)): 0` at `BrowserIndexStoreWriteTest.cpp:221` | — | `test-1.log` |
| GREEN build | `cmake --build build --target BrowserIndexStoreWriteTest -j4` | 0 | `build-2.log` |
| GREEN run | `cd build/tests && ctest -R BrowserIndexStoreWriteTest --output-on-failure` | **0** | `test-2.log` |
| family build | `cmake --build build --target BrowserCatalogQueryTest BrowserTempoKeyTest BrowserCollectionStoreWriteTest ControlBrowserCommandsTest LibraryBrowserTest BrowserCatalogTest -j4` | 0 | `build-3.log` |
| family run | `cd build/tests && ctest -R "BrowserIndexStoreWriteTest\|BrowserCatalogQueryTest\|BrowserTempoKeyTest\|BrowserCollectionStoreWriteTest\|ControlBrowserCommandsTest\|LibraryBrowserTest\|BrowserCatalogTest" --output-on-failure` | 8 (only the pre-existing `BrowserCatalogQueryTest` failures, see Other findings; the other 6 suites pass) | `test-3.log` |
| product build | `cmake --build build --target zene -j4` | 0 | `build-6-zene.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-2.log` |

Gates table (`gates-2.log`, unpiped exit code 0): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS (no new item), file-length PASS (no new item). RESULT: PASS.

### Step 4b — the test catches the bug

`git diff -- src/core/BrowserIndex.cpp > <logs>/fix.patch` EXIT=0 (45 lines). Then, as separate
commands with their exit codes recorded in the logs:

```
git apply -R <logs>/fix.patch                                   EXIT=0   (logs/apply-revert.log)
cmake --build build --target BrowserIndexStoreWriteTest BrowserCatalogQueryTest -j4
                                                                    EXIT=0   (logs/build-4-red4b.log)
cd build/tests && ctest -R BrowserIndexStoreWriteTest --output-on-failure
                                                                    EXIT=8   (logs/test-4-red4b.log)
git apply <logs>/fix.patch                                      EXIT=0   (logs/apply-restore.log)
cmake --build build --target BrowserIndexStoreWriteTest -j4     EXIT=0   (logs/build-5-green4b.log)
cd build/tests && ctest -R BrowserIndexStoreWriteTest --output-on-failure
                                                                    EXIT=0   (logs/test-6-green4b.log)
```

The reverted run's failure is the same assertion:
`Actual (huge.at(0).sizeBytes): -9223372036854775808, Expected (qint64(0)): 0`
(`BrowserIndexStoreWriteTest.cpp:221`, `test-4-red4b.log`).
With the fix reverted, `BrowserCatalogQueryTest` also ran: EXIT=8 with the same two failures as
with the fix (`14 passed, 2 failed`, `test-5-catalog-baseline.log`), proving those are
pre-existing and unrelated (see Other findings).

## Self-check

- **? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Without the product change: `test-1.log` and `test-4-red4b.log`, EXIT=8,
  `huge.at(0).sizeBytes` loads as `-9223372036854775808` instead of 0
  (`BrowserIndexStoreWriteTest.cpp:221`). With it: `test-2.log` and `test-6-green4b.log`,
  EXIT=0. The revert/restore commands and exit codes are listed in the Step 4b section above,
  copied from the logs; the test was not weakened to pass.
- **? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  The injected values are the fixed JSON byte strings in the test
  (`BrowserIndexStoreWriteTest.cpp:204-235`): normal values, `1e100`/`-1e100`, and the exact
  2^63 / -2^63 boundaries. They are written to the pre-existing `ZENE_BROWSER_INDEX` store seam
  (a `QTemporaryDir` set in `initTestCase`) and read back synchronously through `reload()`.
  No sleeps, threads, wall clock or scheduling are involved, and no skip was added
  (no `QSKIP`/`xfail`).
- **? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  All three JSON→qint64 conversions go through `jsonQint64`
  (`src/core/BrowserIndex.cpp:144-145` for `s`/`m`, `:383` for `built_ms`); `entryFrom`'s only
  caller is `loadLocked`. The only other `toDouble()` read (`finiteFeatureNumber`, lines 60-66)
  feeds feature doubles that are range-validated (lines 97-106) before the feature-key cast
  (line 125); the remaining `static_cast<int>` sites convert `MaxEntries`-capped sizes, and the
  qint64→double casts in `entryJson`/`save` are well-defined (see Verdict section).
- **? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  In-range values (including fractional truncation, unchanged cast semantics) and qint64's
  minimum load exactly as before (test cases at `BrowserIndexStoreWriteTest.cpp:204-212` and
  `:227-235`); missing/non-number fields still yield 0, exactly the old `toDouble()` default;
  the entry row is kept and only the out-of-range number falls back to 0. The range check is
  qint64's own range, so no caller that legitimately produces a representable value is
  rejected. Family suites pass except the two pre-existing `BrowserCatalogQueryTest` failures
  proven identical with and without the fix (`test-3.log`, `test-5-catalog-baseline.log`).
  `zene` itself rebuilds cleanly (`build-6-zene.log`, EXIT=0).
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  Not applicable: the verdict is FIXED (REAL). The defect is shown in the pre-fix source
  (`src/core/BrowserIndex.cpp:130-131,369` as read before the change) and reproduced by the
  RED runs above (`test-1.log`, `test-4-red4b.log`, EXIT=8).
- **Audio thread / realtime.** Nothing in process/play code changed; `jsonQint64` is a pure
  comparison helper called from `loadLocked` under the index mutex. It allocates nothing,
  locks nothing, waits for nothing and logs nothing.
- **Undo / commands.** No control command was added or changed; `browser.index_status` reports
  the same `built_ms` field, now 0 instead of an undefined value for a damaged store.
- **Registration and gates.** No new product file; both changed files were already registered
  in `tests/fork-sources.txt`. `feature_check.py` EXIT=0 with every gate PASS (`gates-2.log`),
  including complexity (the new helper and test slot introduce no item over CCN 10) and
  file-length. No gate limit or baseline was touched.

## Other findings

- **Pre-existing, not mine:** `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata` and
  `::categoryNarrowsTheQueryAndEmptyMeansAny` fail in this environment with or without this
  change (EXIT=8, `14 passed, 2 failed` in both `test-3.log` with the fix and
  `test-5-catalog-baseline.log` with the product change reverted). This matches the recorded
  pre-existing failure in `docs/qwen-fixes-2026-10/cluster-new-p15-286.md` (Other findings):
  both slots use the default tag store under `ConfigManager::workingDir()`, and
  `ls "$HOME/Documents/Zene Studio"` in this sandbox returns `No such file or directory`
  (EXIT=2), so the tag store cannot be written. Not fixed here: outside this finding's scope.
- No other sibling double→qint64 cast was found in `BrowserIndex.cpp`; a wider sweep of the
  tree for the same pattern is a possible follow-up but is not done as part of this focused fix.

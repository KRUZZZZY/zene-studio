FIXED

# cluster new-p17-242: cancelled scans report stale progress counts

## Verdict and evidence

REAL, now FIXED. `BrowserIndex::scan()` (`src/core/BrowserIndex.cpp`) copied the walk's
progress into the published `Status` only every 64 files (`reportProgress`,
`walk.status.scanned % ProgressEvery == 0`, `ProgressEvery = 64`), and both short-circuit
branches — cancellation (`m_cancel.load()`) and a failed store write (`!saved`) — returned
without copying the walk's final `scanned`/`analysed`. A scan cancelled after 37 files
therefore reported `browser.index_status` with `scanned: 0` (the last 64-file checkpoint),
and likewise `analysed`. The finding named lines 197/303; on this branch the same code sits
at `reportProgress` (line 206 pre-fix) and the cancelled branch (line 312 pre-fix). The
successful path already published the full walk status (`m_status = walk.status`), so only
the two failure branches were stale.

## Fix

In `BrowserIndex::scan()`, both the cancelled and the failed-save branches now publish the
walk's final counts before returning:

- `src/core/BrowserIndex.cpp` (cancelled branch, ~line 326 post-fix): `m_status.scanned`,
  `m_status.analysed` and `m_status.truncated` copied from `walk.status`, then `running`
  cleared and the existing error text kept.
- `src/core/BrowserIndex.cpp` (failed-save branch, ~line 338 post-fix): the same three
  assignments, so a scan whose store could not be written also reports how far it got
  instead of the stale checkpoint. The previous index and store are still kept in both
  cases — only the reported progress changed.

The running-scan checkpoint behaviour (`reportProgress` every 64 files) is unchanged; the
fix only corrects the terminal status. No control commands added; nothing on the audio
thread (the scan runs on a worker via `start()` or synchronously via `scanNow()`); the
store format is untouched, so old projects and saved indexes load exactly as before. The
published `Status::scanned/analysed` for a completed scan are unchanged (already the full
walk status).

A test seam was added in the established `LMMS_TESTING` style (`PeakController`,
`RenderQueue`): `BrowserIndex::setScanProgressProbeForTesting()` (`include/BrowserIndex.h`,
`src/core/BrowserIndex.cpp`), a null-in-the-product atomic probe invoked on the scan thread
after each counted file with the walk's (scanned, analysed). It lets the regression cancel
the scan at an exact file count with no sleep, timing or race.

## Regression test

New file `tests/src/core/BrowserIndexCancelTest.cpp` (fork-NEW; registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt` and
`tests/upstream-modifications.txt`, all in the fix commit). Three cases through the public
`scanNow`/`status()` surface, store pointed at a `QTemporaryDir` outside the scanned tree
via `ZENE_BROWSER_INDEX` as the sibling suites do:

| case | scenario | assertion |
|---|---|---|
| `cancelledScanReportsFinalCounts` | publish a 2-file index, then scan 100 tone files cancelling at scanned==37 (probe) | `scanned == 37`, `analysed == 37`, error names the cancellation, `running == false`, previous 2 entries kept |
| `failedSaveReportsFinalCounts` | publish a 2-file index, then scan 5 files with the store path under a regular file | `scanned == 5`, `analysed == 5`, error names the failed write, previous 2 entries kept |
| `completedScanReportsFullCounts` | scan 5 files to completion with features | `scanned == 5`, `analysed == 5`, no error, 5 entries |

No wall-clock timing, sleeps or threads: `scanNow` is synchronous and cancellation is
injected by the probe at the exact count. No `QSKIP`/`QEXPECT_FAIL`.

## Commands and exits (all logs in the run's log folder)

- Build with the seam declared (product unfixed): `cmake --build build --target zene -j4` → EXIT 0 (`build-1.log`)
- Build test with probe, final-counts fix NOT yet applied: `cmake --build build --target BrowserIndexCancelTest -j4` → EXIT 0 (`build-2.log`)
- RED (probe only): `ctest -R BrowserIndexCancelTest --output-on-failure` from `build/tests` → EXIT 8 (`test-red1.log`): `cancelledScanReportsFinalCounts` FAIL `Actual (status.scanned): 0, Expected (37)`; `failedSaveReportsFinalCounts` FAIL `Actual 0, Expected (5)`; `completedScanReportsFullCounts` PASS.
- Fix applied; build: `cmake --build build --target BrowserIndexCancelTest -j4` → EXIT 0 (`build-3.log`)
- Family: `ctest -R BrowserIndex --output-on-failure` → EXIT 8 (`test-green1.log`): new test PASS, but `BrowserIndexLoadTest`, `BrowserIndexStoreWriteTest` and `BrowserIndexErrorViewTest` `Not Run` (binaries never built in this tree) — a missing-binary artifact, not a regression.
- Built the family: `cmake --build build --target zene BrowserIndexLoadTest BrowserIndexStoreWriteTest BrowserIndexErrorViewTest BrowserIndexCancelTest -j4` → EXIT 0 (`build-4.log`)
- Family green: `ctest -R BrowserIndex --output-on-failure` → EXIT 0 (`test-green2.log`), 4/4 passed.
- Procedure 4b: `git diff -- src/core/BrowserIndex.cpp include/BrowserIndex.h > …/logs/fix.patch` → EXIT 0; `git apply -R …/logs/fix.patch` → EXIT 0; rebuild → EXIT 2 (`build-red2.log`): the test no longer compiles without the seam declaration. That proves the test depends on this change but is a compile failure, not the runtime RED, so the final-counts hunks only (seam kept) were reverted instead.
- Runtime RED: rebuild `cmake --build build --target BrowserIndexCancelTest -j4` → EXIT 0 (`build-red3.log`); `ctest -R BrowserIndexCancelTest --output-on-failure` → EXIT 8 (`test-red3.log`): same two FAILs (`scanned 0` vs 37 and 5), normal case PASS.
- Fix restored (the same edit re-applied; `git diff` regenerated to `fix.patch`, `git apply --check --reverse` → EXIT 0); rebuild `cmake --build build --target zene BrowserIndexCancelTest BrowserIndexLoadTest BrowserIndexStoreWriteTest BrowserIndexErrorViewTest -j4` → EXIT 0 (`build-6.log`); `ctest -R BrowserIndex --output-on-failure` → EXIT 0 (`test-green3.log`), 4/4 passed.
- Gates: `python3 …/feature_check.py <worktree>` → first run EXIT 1 (`feature-check.log`): `fork-sources` and `all-sources-reproduce` FAIL because the new test file was not yet `git add`ed, so `git ls-files` did not derive it for `all-sources.txt` (my hand-added entry was correct only once the file is tracked). After `git add` of exactly the seven changed paths, rerun → EXIT 0 (`feature-check2.log`): all 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## Contract / collateral checks

- Callers of the changed branches: `start()` (worker; its `reportScanEnd` reads `status()` and the finished task now carries the real counts — previously the stale checkpoint) and `scanNow()` (synchronous; `browser.reindex wait` returns `statusJson()` from `status()`, so a waited-then-cancelled reindex now answers with the final counts). Both go through the one `scan()`.
- Siblings checked: the successful branch already published the full walk status; `claim()` zeroes progress per scan; `status()` derives `entries` from the published index when not running, which is left alone (the partial walk's entries are still dropped). `BrowserIndexErrorViewTest`, `BrowserIndexLoadTest` and `BrowserIndexStoreWriteTest` all pass unchanged.
- No saved-data change: the store JSON written on success is identical; failure branches still do not write or publish. No new allocations/locks on any realtime path (the probe load is an atomic acquire read on the scan thread, null in the product).

## Self-check

Answers to the five ASK items from `submit_check.py new-p17-242` (RESULT: PASS; exit 0).

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes. With the final-counts hunks reverted (seam kept): rebuild EXIT 0 (`build-red3.log`),
  `ctest -R BrowserIndexCancelTest` EXIT 8 (`test-red3.log`) — `cancelledScanReportsFinalCounts`
  FAIL (`scanned` Actual 0 vs Expected 37) and `failedSaveReportsFinalCounts` FAIL (Actual 0 vs
  Expected 5). With the fix: `ctest -R BrowserIndex` EXIT 0 (`test-green3.log`), 4/4 passed. The
  full-patch revert (`git apply -R fix.patch`, EXIT 0) fails to compile the test (EXIT 2,
  `build-red2.log`) because the test uses the new seam — recorded above rather than passed off
  as the runtime RED.
- **Deterministic: no wall-clock timing, sleeps or races.** Yes. The test drives the
  synchronous `scanNow()` and injects cancellation at an exact file count through the new
  `LMMS_TESTING` scan-progress probe (`setScanProgressProbeForTesting`): the probe calls
  `BrowserIndex::cancel()` when the walk reaches scanned == 37, on the scan thread itself.
  No sleeps, no `QTest::qWait`, no worker thread timing; the only filesystem inputs are files
  the test writes itself into `QTemporaryDir`s.
- **Fix at the cause and complete: every caller and sibling checked.** The cause was the two
  early-return branches in `BrowserIndex::scan()` not copying the walk's final counts; both
  (cancelled and failed-save) now do, verified by the two failing cases. Both callers of
  `scan()` (`start()` worker and `scanNow()`) go through the one function; the successful
  branch already published the full status and is untouched; `reportScanEnd` and
  `browser.index_status` read the corrected `status()`. The sibling suites
  (`BrowserIndexLoadTest`, `BrowserIndexStoreWriteTest`, `BrowserIndexErrorViewTest`) pass
  unchanged in the family run (EXIT 0).
- **No collateral damage.** The store JSON on success is byte-identical (failure branches
  still never write or publish), so old projects and saved indexes load as before; no new
  limit or check was added, so no caller can be newly refused. `entries` derivation in
  `status()` and the per-scan zeroing in `claim()` are untouched. No control commands were
  added (the canary is unmoved) and nothing runs on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED (first
  line of this report). The pre-fix code is cited in "Verdict and evidence" above.

## Other findings

None.

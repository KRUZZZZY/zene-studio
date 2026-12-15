FIXED

# Cluster new-p20-48 - Stale search lifecycle signals misreport progress

## Verdict and what was real

REAL. Search matches already carried a generation (`foundMatch(quint64 generation, ...)` at
`include/FileSearchJob.h:78`, emitted at `src/gui/FileSearchJob.cpp:96`), but `started()` and
`finished()` did not (`include/FileSearchJob.h:81,84`). `FileBrowser::onSearchStarted()` and
`onSearchFinished()` (`src/gui/FileBrowser.cpp:283-291`) therefore updated the progress indicator
unconditionally, while `onSearchMatch` (`:271-273`) already dropped a stale generation. When a
previous search's queued `finished` was delivered after a newer search had been committed, it reset
the indicator to idle (`setRange(0, 1)`) while the newer search was still running - the reported
symptom, reproduced deterministically by the RED run below.

## Fix

- `include/FileSearchJob.h:80-84`: `started(quint64 generation)` and `finished(quint64 generation)`
  replace the generation-less signals, carrying the same generation `foundMatch` already carried.
- `src/gui/FileSearchJob.cpp:78,100`: `runSearch` emits `started(generation)` / `finished(generation)`.
- `include/FileBrowser.h:104-105` and `src/gui/FileBrowser.cpp` (`onSearchStarted` /
  `onSearchFinished`): both slots take the generation and ignore a stale one, the same guard
  `onSearchMatch` (`src/gui/FileBrowser.cpp:273`) already had.

`FileSearchJob` is used only by `FileBrowser` (its member `m_searchJob`, connected at
`src/gui/FileBrowser.cpp:122-124`), so there is no other caller to keep in step. Nothing on the
audio thread, no undo step, no control command and no save format changed.

## Round 2: the cancellation sibling (reviewer finding)

The first attempt's guards created a collateral defect the reviewer caught: `onSearch()` increments
`m_searchGeneration` before its empty-filter and no-included-directory branches
(`src/gui/FileBrowser.cpp:231`), so when those branches `cancel()` the running search without
starting a replacement, the cancelled worker's queued `finished(oldGeneration)` is now stale and
correctly ignored by `onSearchFinished` - leaving the indicator busy forever. Before the generation
guard it happened to reset the bar by accident.

QA's corrective commit `b31a70e03b` ("qa-fix(new-p20-48): reset indicator when searches are
cancelled", already on this branch) fixes both paths at the cause: each cancel branch now resets the
indicator itself - `m_searchIndicator->setRange(0, 1)` at `src/gui/FileBrowser.cpp:236` (empty
query) and `:252` (no included directories) - because those branches are the last authority on the
indicator when no replacement search exists. This round re-verified that commit independently: with
only its two product lines reverted, both `cancelWhileBusyStopsIndicator` rows fail
(`test-2-red.log`, EXIT 8, line 236 of the test); with them restored the whole suite passes
(`test-3-green.log`, EXIT 0). No further product change was needed; this round's commit carries the
updated report and proof only.

## Regression test

`tests/src/gui/FileSearchJobTest.cpp`, in the existing test file for this area:

- `staleFinishedDoesNotStopTheIndicatorOfANewerSearch` (line 262): a queued-delivery recorder
  installed as an event filter on the browser counts the queued `MetaCall`s delivered to
  `FileBrowser` itself and snapshots the indicator range before each delivery. At the first
  search's `finished` delivery it commits a newer search, exactly as a fast typist would. The
  assertions read the state at each delivery: idle before `started(gen1)`, busy after it, still
  busy before `started(gen2)` (the stale `finished(gen1)` ignored), busy after `started(gen2)`,
  and idle once `finished(gen2)` is delivered. No wall clock, sleeps or races: the injection is a
  synchronisation hook on the queue itself, and neither query matches a file, so no `foundMatch`
  call interleaves with the counted lifecycle calls. Without the fix the stale `finished` left the
  bar idle: `FAIL! ... snaps[2] Actual std::pair(0, 1) Expected std::pair(0, 0)` at line 295.
- `aSingleSearchStillDrivesTheIndicator` (line 306): the normal path - one search still switches
  the indicator on at `started` and off at `finished`, guarding against over-filtering. It passes
  before and after the fix; the RED/GREEN proof is the slot above.
- `cancelWhileBusyStopsIndicator` (line 217, QA's round-2 addition, data-driven over both cancel
  paths - cleared query and no included directories): a `CancelAtFinished` event filter commits the
  cancellation exactly when the running search's `finished` is delivered, while the indicator is
  busy; the slot then requires the indicator idle. Deterministic for the same reason as above (the
  injection is on the queued delivery; neither query matches a fixture file).

## Commands and exit codes (round 1 logs in `.../new-p20-48.r1/logs/`, round 2 in `.../new-p20-48.r2/logs/`)

| Step | Command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target FileSearchJobTest -j4` - `build-6-red.log` | 0 |
| RED run (no product change) | `ctest -R '^FileSearchJobTest$' --output-on-failure` (from `build/tests`) - `test-5-red.log` | 8 |
| GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` - `build-7-green.log` | 0 |
| GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-8-green.log` | 0 |
| 4b patch | `git diff -- include/FileSearchJob.h src/gui/FileSearchJob.cpp include/FileBrowser.h src/gui/FileBrowser.cpp > .../fix.patch` | 0 |
| 4b revert | `git apply -R .../fix.patch` | 0 |
| 4b RED build | `cmake --build build --target FileSearchJobTest -j4` - `build-10-4b-red.log` | 0 |
| 4b RED run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-9-4b-red.log` | 8 |
| 4b restore | `git apply .../fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` - `build-11-4b-green.log` | 0 |
| 4b GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-10-4b-green.log` | 0 |
| family build | `cmake --build build --target BrowserTagMenuTest BrowserDragUrlTest FileBrowserPreviewTeardownTest -j4` - `build-12-family.log` | 0 |
| family run | `ctest -R '^(FileSearchJobTest\|BrowserDragUrlTest\|BrowserTagMenuTest\|FileBrowserPreviewTeardownTest)$' --output-on-failure` - `test-12-family.log` | 0 (4/4 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-1.log` | 0 (8 rows PASS, `RESULT: PASS`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <log dir>/gui` - `gui-harness-1.log` | 0 (`PASS: shell control-surface driver`) |
| r2 build | `cmake --build build --target zene FileSearchJobTest -j4` - `build-1.log` (r2) | 0 |
| r2 GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` (from `build/tests`) - `test-1.log` (r2) | 0 |
| r2 cancel revert | `git apply -R cancel-fix.patch` (QA's two product lines from `b31a70e03b`) | 0 |
| r2 RED build | `cmake --build build --target FileSearchJobTest -j4` - `build-2-red.log` (r2) | 0 |
| r2 RED run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-2-red.log` (r2) | 8 (both `cancelWhileBusyStopsIndicator` rows) |
| r2 restore | `git apply cancel-fix.patch` | 0 |
| r2 GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` - `build-3-green.log` (r2) | 0 |
| r2 GREEN run (with proof png) | `FILEBROWSER_LIFECYCLE_PROOF_PNG=.../gui/lifecycle-green.png ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-3-green.log` (r2) | 0 |
| r2 family build | `cmake --build build --target BrowserTagMenuTest BrowserDragUrlTest FileBrowserPreviewTeardownTest -j4` - `build-4-family.log` (r2) | 0 |
| r2 family run | `ctest -R '^(FileSearchJobTest\|BrowserDragUrlTest\|BrowserTagMenuTest\|FileBrowserPreviewTeardownTest)$' --output-on-failure` - `test-5-family.log` (r2) | 0 (4/4 passed) |
| r2 gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-1.log` (r2) | 0 (8 rows PASS, `RESULT: PASS`) |
| r2 GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <log dir>/gui` - `gui-harness-1.log` (r2) | 0 (`PASS: shell control-surface driver`) |

Screenshots (FileBrowser widget driven by the test seam, `FILEBROWSER_LIFECYCLE_PROOF_PNG`,
captured at the newer search's `started` delivery):

- With the fix: `gui/lifecycle-green.png`, 8571 bytes, sha256
  `cb7e5616d2f2a62969f764947d94cb27c60e3612eb955946e4363b27af52c82b`. The newer query
  (`second-query`) is in the field and the progress bar is busy (indeterminate stripes) while the
  newer search runs.
- Without the fix: `gui/lifecycle-red.png`, 7703 bytes. The same newer query, but the bar is
  empty/idle - the misreported progress the finding describes.
- Harness (real binary, `window.screenshot`): `gui/shell-arrange.png`, 144395 bytes, sha256
  `75aa47f1f36e42375ba53324b1a718a935b3c4284ac8b451d6f9b01d90621821` (Browser panel visible).

Round 2 regenerated the same captures in the r2 log folder: `lifecycle-green.png` sha256
`cb7e5616d2f2a62969f764947d94cb27c60e3612eb955946e4363b27af52c82b` (identical to round 1 - same
driven state) and `shell-arrange.png` sha256
`cd158b43ea97fe22a4ee34824b715c2d24ee0c977f71077d58b8eded0a6f9353`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 1: reverted with `git apply -R fix.patch` (EXIT 0), rebuilt (EXIT 0), the test failed
  (`test-9-4b-red.log`, EXIT 8, `snaps[2]` at line 295); restored, it passed (`test-10-4b-green.log`,
  EXIT 0). Round 2 (cancellation sibling): reverted only QA's two product lines with
  `git apply -R cancel-fix.patch` (EXIT 0), rebuilt (EXIT 0), both `cancelWhileBusyStopsIndicator`
  rows failed (`test-2-red.log`, EXIT 8, test line 236); restored with `git apply` (EXIT 0), rebuilt
  (EXIT 0), the suite passed (`test-3-green.log`, EXIT 0).
- **The test is deterministic.** No wall clock, sleeps or races: the oracle is the indicator's
  range read at each queued delivery, the newer search / cancellation is committed from an
  event-filter hook on the delivery itself, and neither query matches a fixture file so no
  `foundMatch` call can shift the counted sequence. The final idle waits read delivered state
  (`QTRY_VERIFY` on the range), not a count.
- **The fix is at the cause and complete.** Both lifecycle signals now carry the generation (the
  cause), and both slots apply the same stale-generation guard `onSearchMatch` already had -
  including the sibling `started` direction, which a stale `finished`-only guard would leave
  wrong. The cancellation sibling is covered at its cause too: the two cancel branches in
  `onSearch` reset the indicator themselves (`src/gui/FileBrowser.cpp:236,252`), since after
  `++m_searchGeneration` the cancelled worker's `finished` is stale by design and no replacement
  search will ever idle the bar. `FileSearchJob` has no other user in the tree (only
  `FileBrowser`'s member, connected at `src/gui/FileBrowser.cpp:122-124`), so no sibling caller
  keeps the old behaviour. The normal paths are covered by the pre-existing slots
  (`clearingTheQueryCancelsItsScan`, `queuedResultFromAnOlderSearchIsDiscarded`, the
  no-included-directory slots) and by `aSingleSearchStillDrivesTheIndicator`.
- **No collateral damage.** Round 1 changed only the two lifecycle signals, their emits and their
  two slots; round 2 (QA's `b31a70e03b`) added two `setRange(0, 1)` lines in the cancel branches -
  setting the bar idle exactly where the old accidental stale-`finished` reset used to do it, so
  behaviour outside the bug is unchanged. No saved data, project format, undo entry or command
  changed. The browser family (`BrowserTagMenuTest`, `BrowserDragUrlTest`,
  `FileBrowserPreviewTeardownTest`) passes (`test-5-family.log`, r2, 4/4), and `zene` rebuilds
  cleanly (`build-3-green.log`, r2, EXIT 0). No limit or check was added that another caller could trip.
- **ALREADY-FIXED / FALSE-POSITIVE ask: not applicable.** The verdict is FIXED, and the RED runs
  above show the defect present without the product change. No audio-thread code: the diff touches
  a widget and the job's worker (the `ThreadPool`, not the audio thread); nothing allocates, locks,
  waits or logs on the audio path, and no undo step or control command was added.

## Other findings

- None beyond the finding.

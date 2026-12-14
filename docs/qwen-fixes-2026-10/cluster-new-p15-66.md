FIXED

# Cluster new-p15-66 - Clearing the search leaves its filesystem scan running

## Verdict and what was real

`FileBrowser::onSearch()` commits the query to a `FileSearchJob` at
`src/gui/FileBrowser.cpp:251` (`m_searchJob.search(searchTask, generation)`). When the query became
empty, the branch at `src/gui/FileBrowser.cpp:226-232` hid the search tree, showed the file tree and
returned. It never touched the job, and the only code that stopped a scan was the job's destructor
(`src/gui/FileSearchJob.cpp:38-45`, before this change) and the *next* `search()`
(`src/gui/FileSearchJob.cpp:47-58`, before this change), which sets the stop flag and then blocks the
GUI thread in `m_task.get()` until the worker returns.

So after the user cleared a broad query the worker kept walking its `QDirIterator` over every selected
directory (`src/gui/FileSearchJob.cpp:80-98`) and kept emitting `foundMatch` for a generation the browser
now discards (`src/gui/FileBrowser.cpp:253-255`), and the next query paid for the abandoned scan with a
join on the GUI thread. That is the reported symptom, and it is real on this branch: the RED run below
shows the job still holding the cleared query's scan.

Everything else about the report is unchanged: the search tree is still hidden and the file tree shown
when the field is cleared.

## Fix

- `include/FileSearchJob.h:65-67` declares `cancel()`; `src/gui/FileSearchJob.cpp:43-50` defines it as
  the one place that stops the worker (`m_stop`), collects the task (`m_task.get()`) and leaves the flag
  clear for the next scan. `~FileSearchJob()` (`:38-41`) and `search()` (`:52-58`) now call it instead of
  each repeating the stop/join, so every path that stops a scan is the same path.
- `src/gui/FileBrowser.cpp:228` calls `m_searchJob.cancel()` in the empty-filter branch, before hiding the
  search tree. The worker's `finished()` (`src/gui/FileSearchJob.cpp:100`) still reaches
  `FileBrowser::onSearchFinished()` (`src/gui/FileBrowser.cpp:270-273`), so the progress indicator leaves
  its busy range exactly as it did when a scan ended by itself.

`FileSearchJob` is used only by `FileBrowser` (searched the tree: `src/gui/FileSearchJob.cpp`,
`src/gui/FileBrowser.cpp:115-117,251`), so there is no other caller to keep in step. No command, undo
step, save format, mixer or audio-path code changed.

## Regression test

`tests/src/gui/FileSearchJobTest.cpp:71-109`, `clearingTheQueryCancelsItsScan`, in the existing test file
for this area (registered as `FileSearchJobTest`, `tests/CMakeLists.txt:1540`):

- The field is driven with `QTest::keyClicks`/`QTest::keyClick` on the real `QLineEdit` named
  `browserSearch` - typing commits a scan, five Backspace presses clear it, as a user does.
- The oracle is the test seam `FileBrowser::hasActiveSearchForTesting()` (`include/FileBrowser.h:83-87`),
  which forwards `FileSearchJob::hasActiveSearchForTesting()` (`include/FileSearchJob.h`), both under
  `#ifdef LMMS_TESTING` (the repository's seam convention, `include/CPULoadWidget.h:49-53`). It answers
  "does the job still hold a committed scan that the next `search()` would join". `QLineEdit::textEdited`
  and `FileBrowser::onSearch()` both run synchronously inside the key event, and `cancel()` joins the
  worker before it returns, so the assertion is a state read - no clock, no sleep, no event-loop poll.
- The test also checks the visible outcome is unchanged (exactly one visible results tree after the
  clear) and that the cancelled job commits the next query again.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-66.r1/logs/`)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target FileSearchJobTest -j4` - `build-1-red.log` | 0 |
| RED run (no product change; only the seam and the test) | `ctest -R '^FileSearchJobTest$' --output-on-failure` (from `build/tests`) - `test-1-red.log` | 8 |
| GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` - `build-2-green.log` | 0 |
| GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-2-green.log` | 0 |
| 4b patch | `git diff -- include/FileSearchJob.h src/gui/FileSearchJob.cpp src/gui/FileBrowser.cpp > .../fix.patch` | 0 |
| 4b revert | `git apply -R .../fix.patch` | 0 |
| 4b RED build | `cmake --build build --target FileSearchJobTest -j4` - `build-3-red-reverted.log` | 0 |
| 4b RED run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-3-red-reverted.log` | 8 |
| 4b restore | `git apply .../fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target FileSearchJobTest zene -j4` - `build-4-green-restored.log` | 0 |
| 4b GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` - `test-4-green-restored.log` | 0 |
| family build | `cmake --build build --target BrowserDragUrlTest BrowserTagMenuTest -j4` - `build-5-family.log` | 0 |
| family run | `ctest -R '^(FileSearchJobTest\|BrowserDragUrlTest\|BrowserTagMenuTest)$' --output-on-failure` - `test-5-family.log` | 0 (3/3 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-1.log` | 0 (8 rows PASS, `RESULT: PASS`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <log dir>/gui` (from `tests/`) - `gui-screenshot-1.log` | 0 (`PASS: shell control-surface driver`) |

The RED failure is
`FAIL!  : FileSearchJobTest::clearingTheQueryCancelsItsScan() '!browser.hasActiveSearchForTesting()' returned FALSE. (clearing the query must cancel the scan it started)` at
`tests/src/gui/FileSearchJobTest.cpp:96`, and the 4b reversed-patch run reproduces the same line.

Screenshot (whole shell, Browser panel visible, offscreen 1600x1000): `gui/shell-arrange.png`,
135777 bytes, sha256 `a67d15648608d49a683c771215ca96e472cbb36838a2b20b39012bdd10b3657b`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted with `git apply -R fix.patch` (EXIT 0), rebuilt (EXIT 0), the test failed (`test-3-red-reverted.log`,
  EXIT 8, line 96). Restored with `git apply fix.patch` (EXIT 0), rebuilt (EXIT 0), the test passed
  (`test-4-green-restored.log`, EXIT 0). The first RED run before any product change has the same
  failure (`test-1-red.log`, EXIT 8).
- **The test is deterministic.** No wall clock, sleeps or races: the oracle is the `LMMS_TESTING` seam
  `FileBrowser::hasActiveSearchForTesting()` (a read of `std::future::valid()`), driven by
  `QTest::keyClicks`/`keyClick` on the real field. `textEdited`, `onSearch()` and `cancel()`'s
  stop-and-join all run synchronously inside the key event, so the value is fixed when the next line runs.
- **The fix is at the cause and complete.** The stop/join that `search()` and the destructor each had is
  now `FileSearchJob::cancel()`, and the empty-filter branch calls it; the three stop paths share one
  implementation. `FileSearchJob` has no other user in the tree (only `FileBrowser`'s member
  `m_searchJob`, connected at `src/gui/FileBrowser.cpp:115-117` and started at `:251`), so no sibling
  caller is left with the old behaviour. The worker's own cancellation check
  (`src/gui/FileSearchJob.cpp:85`) is unchanged.
- **No collateral damage.** Only the cleared-query branch changed; the non-empty path, the generation
  guard, the result trees, the indicator, the tag menu and drag payload are untouched. No saved data,
  project format, undo entry or command changed (nothing in `src/core`, `src/gui/FileBrowser.cpp`'s other
  actions or `tools/` changed). The browser family tests (`BrowserTagMenuTest`, `BrowserDragUrlTest`) and
  the pre-existing `queuedResultFromAnOlderSearchIsDiscarded` all still pass (`test-5-family.log`, 3/3).
  The added `cancel()` is a no-op when no scan is held, and no limit or check was added that another
  caller could trip.
- **ALREADY-FIXED / FALSE-POSITIVE ask: not applicable.** The verdict is FIXED, and the RED runs above
  show the defect present without the product change. No audio-thread code: the diff touches a widget
  and the job's worker (the `ThreadPool`, not the audio thread); nothing allocates, locks, waits or logs
  on the audio path, and no undo step or control command was added.

## Other findings

- The same class exists on another path that this finding does not name: switching the Browser panel's
  source hides the previous source's `FileBrowser` (`src/gui/shell/BrowserPanel.cpp:217-223`,
  `showSource()` -> `m_searchSlot`/`m_stack`), and `FileBrowser` has no `hideEvent` that cancels, so a
  scan started in the Samples tab keeps running while another tab is shown. It is not fixed here: it is
  a different trigger from "the filter becomes empty", and cancelling on hide would also change what a
  source shows when the user switches back. Worth its own finding.
- The search field is connected to `textEdited` only (`src/gui/FileBrowser.cpp:114`), so a programmatic
  `setText(QString())` does not clear the search. That is intentional for programmatic updates and was
  not changed. I did not verify whether Qt's trailing clear button emits `textEdited`; the test drives
  Backspace, which certainly does, so the fix does not depend on that answer.

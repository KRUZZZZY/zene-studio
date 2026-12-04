FIXED

# Cluster new-p14-110 - A query with no included directory kept the previous query's results

## Verdict and what was real

`FileBrowser::onSearch()` (`src/gui/FileBrowser.cpp:229`) builds the directory list from
`m_directories` (`:241`) and removes the two content directories whose boxes are unchecked
(`:242-243`). When that list came out empty, the branch at `src/gui/FileBrowser.cpp:244` was a single
line, `if (directories.isEmpty()) { return; }`. It returned without touching `m_searchTreeWidget` or
`m_fileBrowserTreeWidget`.

The browser is in the search state at that moment: the last non-empty query cleared and showed the
search tree, and hid the file tree (`src/gui/FileBrowser.cpp:265-267`), so the search tree still holds
the earlier query's rows, and `reloadTree()` (`:293`) clears only the *file* tree and never shows it
back. The new query is therefore displayed over the previous query's results.

Both ways into `onSearch` hit it: typing in the field (`src/gui/FileBrowser.cpp:121`, `textEdited`)
and the checkbox path (`reloadTree()` ends with `onSearch(m_filterEdit->text())` at
`src/gui/FileBrowser.cpp:353` when the field is not empty). That is exactly the reported "run a
search, then change the query after unchecking the last included content directory".

`FileBrowser` is live product code: `src/gui/shell/BrowserPanel.cpp:322-350` registers the Presets,
Samples, Projects, Favorites, Home and Computer sources. The finding names the real path.

## Fix

`src/gui/FileBrowser.cpp:244-255` now stops at the same state as a query that matched nothing:

```cpp
	if (directories.isEmpty())
	{
		// BUG new-p14-110: with no directory included the query cannot match anything, so keeping
		// the rows an earlier query left (or the unfiltered listing) would present them as this
		// query's results. Show the empty result list instead, and stop the scan this query
		// abandons just as the cleared-query branch above does.
		m_searchJob.cancel();
		m_searchTreeWidget->clear();
		m_searchTreeWidget->show();
		m_fileBrowserTreeWidget->hide();
		return;
	}
```

- `clear()` removes the previous query's rows; `show()` on the search tree plus `hide()` on the file
  tree is the empty state - the unfiltered listing must not stand in for results the query did not
  produce.
- `cancel()` is the same call the cleared-query branch makes (`src/gui/FileBrowser.cpp:235`, cluster
  new-p15-66). Without it the abandoned scan keeps walking and the next query joins it on the GUI
  thread. `FileSearchJob::cancel()` (`src/gui/FileSearchJob.cpp:43-50`) is a no-op when no scan is
  held, and the worker's queued `finished()` still resets the progress indicator, so the indicator
  cannot stay busy.
- The generation counter is still bumped first (`:231`), so a queued match from the abandoned scan
  is dropped by `onSearchMatch` (`:271`).

No header changed, so no other target needed a rebuild beyond the two built below. Nothing in
`src/core`, no command, no undo entry, no save format and no audio-path code changed.

## Regression test

`tests/src/gui/FileSearchJobTest.cpp`, the existing test file for this area (registered as
`FileSearchJobTest`, `tests/CMakeLists.txt:1644`, `QT_QPA_PLATFORM=offscreen` property at
`tests/CMakeLists.txt:4699`). Two new slots, with small helpers at `:43`, `:49`, `:63`:

- `aQueryWithNoIncludedDirectoryShowsAnEmptyResultList` (`:187`): a browser over two throwaway
  directories, both content boxes unchecked (no directory included), then a query typed into the real
  `QLineEdit` named `browserSearch` (`src/gui/FileBrowser.cpp:119`). The search tree must be shown and
  empty and the file listing hidden. Without the fix the search tree is hidden, so this fails at
  `:213`.
- `changingTheQueryAfterTheLastDirectoryIsUncheckedClearsTheOldResults` (`:221`): the reported order -
  a query is typed (the result list replaces the listing), the content boxes are unchecked one at a
  time, the row an earlier query left is in the results list, then the query is changed. That row must
  be gone. Without the fix it stays, so this fails at `:271` (`Actual 1`, `Expected 0`).

The row is put into the real results tree by `seedPreviousResults()` (`:63`) because the scan runs on
a worker thread and the test must not wait on it; the fixtures' directories are empty, so no scan can
add or remove anything. The oracles are widget state: `isHidden()`, `topLevelItemCount()`,
`QLineEdit::text()`. No clock, no sleep, no event-loop poll.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-110.r1/logs/`. `WT` is the
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-110`,
`LOGS` the folder above. ctest ran from `$WT/build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only, product unmodified) | `cmake --build build --target FileSearchJobTest -j4` | 0 | `build-1-red.log` |
| RED run, first draft | `ctest -R '^FileSearchJobTest$' --output-on-failure` | 8 | `test-1-red.log` (fails at `:213` and `:262`) |
| GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` | 0 | `build-2-green.log` |
| GREEN run, first draft | `ctest -R '^FileSearchJobTest$' --output-on-failure` | 8 | `test-2-green.log`: slot 1 passed; slot 2 failed because the last checkbox in the loop was already unchecked, so no `reloadTree()` ran. The draft, not the fix: the assertion moved after the query change (the finding's own step). |
| rebuild after the test correction | `cmake --build build --target FileSearchJobTest -j4` | 0 | `build-3-green2.log` |
| GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` | 0 | `test-3-green2.log` (`100% tests passed out of 1`) |
| 4b save the product patch | `git diff -- src/gui/FileBrowser.cpp > $LOGS/fix.patch` | 0 | `fix.patch`, 24 lines |
| 4b revert it | `git apply -R $LOGS/fix.patch` | 0 | - |
| 4b RED build | `cmake --build build --target zene FileSearchJobTest -j4` | 0 | `build-4-red-reverted.log` |
| 4b RED run | `ctest -R '^FileSearchJobTest$' --output-on-failure` | 8 | `test-4-red-reverted.log`: `FAIL! ... :213` and `:271`, `Actual 1` / `Expected 0` |
| 4b restore | `git apply $LOGS/fix.patch` | 0 | - |
| 4b GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` | 0 | `build-5-green-restored.log` |
| 4b GREEN run | `ctest -R '^FileSearchJobTest$' --output-on-failure` | 0 | `test-5-green-restored.log` |
| family build | `cmake --build build --target BrowserTagMenuTest BrowserDragUrlTest FileBrowserPreviewTeardownTest -j4` | 0 | `build-6-family.log` |
| family run, before the build | `ctest -R '^(FileSearchJobTest\|FileBrowserPreviewTeardownTest\|BrowserTagMenuTest\|BrowserDragUrlTest)$'` | 8 | `test-6-family.log` (`Not Run`: those three binaries were not built yet) |
| family run | same command | 0 | `test-7-family.log` (4/4 passed) |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene $LOGS/gui` | 0 | `gui-screenshot-1.log` (`PASS: shell control-surface driver`) |
| picture, fixed | `FILEBROWSER_SEARCH_PROOF_PNG=$LOGS/gui/browser-search-nodirs-green.png ctest -R '^FileSearchJobTest$' --output-on-failure` | 0 | `test-8-green-png.log` |
| picture, bug present: revert | `git apply -R $LOGS/fix.patch` | 0 | - |
| rebuild | `cmake --build build --target zene FileSearchJobTest -j4` | 0 | `build-7-red-png.log` |
| picture, bug present | `FILEBROWSER_SEARCH_PROOF_PNG=$LOGS/gui/browser-search-nodirs-red.png ctest -R '^FileSearchJobTest$' --output-on-failure` | 8 | `test-9-red-png.log` (same two failures) |
| restore | `git apply $LOGS/fix.patch` | 0 | - |
| final GREEN build | `cmake --build build --target zene FileSearchJobTest -j4` | 0 | `build-8-green-final.log` |
| final GREEN family run | `ctest -R '^(FileSearchJobTest\|FileBrowserPreviewTeardownTest\|BrowserTagMenuTest\|BrowserDragUrlTest)$' --output-on-failure` | 0 | `test-10-green-final-family.log` (4/4 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT` | 0 | `gates-1.log` (`RESULT: PASS`, 8 rows PASS) |

## Pictures

The FileBrowser's search field cannot be driven over the control socket: no registered command types
into a browser widget, and adding one for a bug fix is forbidden (it moves the
`ControlCommandsSnapshot` canary). So the state is driven by the regression test itself and captured
with `QWidget::grab()` behind `FILEBROWSER_SEARCH_PROOF_PNG`, the seam
`tests/src/gui/BitInvaderViewLengthTest.cpp:103-107` already uses; the same binary's shell screenshots
come from the control socket's `window.screenshot` in the GUI-harness run above.

| Picture | sha256 | Shows |
|---|---|---|
| `gui/browser-search-nodirs-red.png` | `9f76118a90e15af56d9af4aed0e104125e0cddf73d630203857434e7a100d2a8` | the bug: field says `staler`, **User content** and **Factory content** unchecked, `stale-result.wav` still listed as if it matched |
| `gui/browser-search-nodirs-green.png` | `ea7f386cf6f773ed2aaa33a65ef947430d326568f1633c1f26432bd73afb84a1` | the fix: the same state with an empty result list |
| `gui/shell-arrange.png` | `98ec174ffd5706b864cf5dbcbca16456f0153f605c717fd0adea322b9ef1aa96` | `window.screenshot` of the shell in the GUI-harness run (the app still starts and renders) |

Both browser pictures were opened and checked: the red one shows the stale row, the green one shows the
same field text and the same unchecked boxes with no row.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Product patch saved (`git diff -- src/gui/FileBrowser.cpp`, EXIT 0), reverted with
  `git apply -R fix.patch` (EXIT 0), rebuilt (EXIT 0, `build-4-red-reverted.log`), test ran and failed
  with EXIT 8 (`test-4-red-reverted.log`: `:213` and `:271`, `Actual 1` / `Expected 0`). Restored with
  `git apply fix.patch` (EXIT 0), rebuilt (EXIT 0, `build-5-green-restored.log`), test passed with
  EXIT 0 (`test-5-green-restored.log`). The same pair was repeated for the pictures (`test-9-red-png.log`
  EXIT 8, `test-8-green-png.log` EXIT 0) and the final family run is `test-10-green-final-family.log`
  EXIT 0. The first RED run before any product change failed the same way (`test-1-red.log`, EXIT 8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both slots read widget state
  that the synchronously-connected slots set inside the same call: `QLineEdit::textEdited` ->
  `FileBrowser::onSearch` (`src/gui/FileBrowser.cpp:121`) and the content box's
  `QCheckBox::checkStateChanged` / `stateChanged` -> `FileBrowser::reloadTree`
  (`src/gui/FileBrowser.cpp:195` on Qt >= 6.7, `:197` below it). No `QTest::qWait`, no `QTRY_*`, no
  sleep or clock read was added; the scan's results are not waited for at all - the fixture directories
  are empty and the stale row is inserted directly (`seedPreviousResults`), so nothing depends on the
  timing of the worker thread. `cancel()` joins the worker before returning, so the state after each
  call is fixed.
- **The fix is at the cause and complete.** `onSearch` has exactly two callers, the `textEdited`
  connection (`src/gui/FileBrowser.cpp:121`) and `reloadTree()`'s tail (`:353`); both reach the fixed
  branch. Its sibling branch, a cleared query (`:233-239`), already cancelled and switched the trees,
  and the new branch now does the same plus `clear()`; the scan-stop lives in one place,
  `FileSearchJob::cancel()` (`src/gui/FileSearchJob.cpp:43-50`). `FileSearchJob` has no other user in
  the tree. The other browser search, `BrowserSearchView` (`src/gui/BrowserSearchView.cpp`), has no
  include-directory list (it queries the catalog), so there is no sibling with this state to change.
  `reloadTree()` needs no change: with an empty query it already leaves the file tree shown, and with a
  query it delegates to the fixed `onSearch`.
- **No collateral damage.** The other branches of `onSearch` and `reloadTree` are unchanged; only the
  empty-include-list case changed. No project, config or save data is read or written, no command,
  undo step, mixer or audio-path code is touched, and nothing was added that could reject a caller -
  `cancel()` is a no-op without a scan, and the branch is entered only when the include list is empty.
  The three pre-existing tests in the file (`clearingTheQueryCancelsItsScan`,
  `queuedResultFromAnOlderSearchIsDiscarded`) and the browser family
  (`BrowserTagMenuTest`, `BrowserDragUrlTest`, `FileBrowserPreviewTeardownTest`) still pass
  (`test-10-green-final-family.log`, 4/4).
- **ALREADY-FIXED / FALSE-POSITIVE ask: not applicable.** The verdict is FIXED, and the RED runs above
  show the defect present without the product change. No control command was added, no undo or
  transport file changed, and the GUI work is a widget path on the GUI thread only: nothing allocates,
  frees, locks, waits or logs on the audio thread.

## Other findings

- `FileBrowser::onSearch()` also runs a full directory scan on every keystroke (`src/gui/FileBrowser.cpp:268`),
  and each scan is joined on the GUI thread when the next query starts (`FileSearchJob::cancel()`).
  That is existing behaviour, not this bug, and it belongs to the search-job family (new-p15-66 had
  the same shape for the cleared query).
- The Favorites source passes `""` as its directory list when no favourite exists
  (`src/gui/shell/BrowserPanel.cpp:331`); `QString("").split('*')` yields one empty string, so the
  empty-list branch is not reached there and the scan walks `""`. Unrelated to this finding, but worth
  its own report.

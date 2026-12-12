FIXED

# new-p8-187: rebuilding the plugin browser drops its current row

## Verdict evidence (REAL, fixed)

- `src/gui/PluginBrowser.cpp:213-232` (before the fix): `rebuildKeepingView()` saved the
  roots' expansion and the scroll position, then `addPlugins()` called
  `m_descTree->clear()` (`src/gui/PluginBrowser.cpp:274`), discarding every item including
  the tree's current one, and never restored it. After the queued rebuild the tree had no
  current row, so keyboard navigation from the search field and Enter (`itemActivated` ->
  `openInNewTrack()`, `src/gui/PluginBrowser.cpp:137-139`) had nothing to act on.
- Reproduction (RED, before the fix): `ctest -R '^PluginBrowserRowTest$'` from `build/tests`
  exited 8 (`test-red-1.log`): `aFavouriteChangeKeepsTheCurrentRowCurrent`,
  `aNewFavouriteCopyDoesNotStealTheCurrentRow`,
  `aFolderMoveFollowsTheCurrentRowToItsFolder` and `aCurrentRootRowIsKeptAcrossARebuild`
  all failed with "the rebuild dropped the current row".

## Fix

- `include/PluginBrowser.h:74-76`: `PluginDescWidget::organiserKey()` exposes the row's
  stable organiser key (`pickerorganiser::keyOf(m_pluginKey)`, the same identity the
  organiser stores: module name plus sub-plugin attributes, `PluginOrganiser.h:40-62`).
- `src/gui/PluginBrowser.cpp` `rebuildKeepingView()`: before `addPlugins()`, save the
  current item's organiser key, the root it sat under, and whether it was a root row. After
  the rebuild, expansion restore and the search filter, restore it: a plugin row under its
  original root when it still lists that key, else its Favourites copy, else its first
  listed copy; a root row by its root text. When no visible row lists the key any more
  (hidden by the organiser or by the search filter) the current item the rebuilt tree picked
  is cleared, so no stale or hidden row stays current, and Enter loads nothing. No current
  row stays no current row.
- Siblings checked: `EffectSelectDialog` never clears its model on an organiser change
  (`refreshOrganisation()` re-marks rows in place, `src/gui/modals/EffectSelectDialog.cpp:272-288`),
  so its selection survives by construction; `DevicePicker` builds its rows once in its
  constructor and only filters (`applyFilter()` re-targets a hidden current row itself,
  `src/gui/shell/DevicePicker.cpp:183-198`). Neither shares the clear-and-rebuild pattern.
- No audio-thread, undo or command-surface change: the rebuild is GUI-thread view state;
  favourites still change through the existing `plugin.organise` command. No collateral
  change to saved data or project loading.

## Regression tests (`tests/src/gui/PluginBrowserRowTest.cpp`, existing area file)

Driven on the real `PluginBrowser` the main window shows (tripleoscillator). The favourite
case drives the actual user workflow: a `QContextMenuEvent` on the row opens
`PluginDescWidget::contextMenuEvent` (`src/gui/PluginBrowser.cpp:557`) and the test triggers
its "Add to Favourites" entry (`pickFromRowMenu`, polling `QApplication::activePopupWidget()`
as the suite's other context-menu drives do); the entry runs `plugin.organise` and emits
`organised()`, queueing the rebuild under test. The remaining cases drive `plugin.organise`
and the browser's own search field.

| case | covers |
| --- | --- |
| `aFavouriteChangeKeepsTheCurrentRowCurrent` | normal path (corrected round 2): the row's own context menu "Add to Favourites" keeps the row current under its root after the queued rebuild; Enter then loads it on a new track |
| `aNewFavouriteCopyDoesNotStealTheCurrentRow` | reconfiguration: the new Favourites copy must not steal the current row |
| `aFolderChangeKeepsTheCurrentRowCurrent` | reconfiguration: filing to a folder keeps the row current (folder copy also listed) |
| `hidingTheCurrentPluginLeavesNoCurrentRow` | exhaustion: hidden plugin leaves no current row; Enter loads nothing |
| `aRebuildWithNoCurrentRowStaysWithNone` | exhaustion: no current row invents none |
| `aFilteredOutCurrentRowIsNotRestoredAsCurrent` | failure: a row hidden by the search filter is not restored as current |
| `aCurrentRootRowIsKeptAcrossARebuild` | root row restored by root text |

## Commands and exit codes (logs in the run's log folder)

- RED build: `cmake --build build --target PluginBrowserRowTest -j4` -> `build-red-2.log`, EXIT=0
- RED run: `ctest -R '^PluginBrowserRowTest$' --output-on-failure` (from `build/tests`) -> `test-red-1.log`, EXIT=8 (5 failures, incl. the filter case in its first form)
- GREEN build: `cmake --build build --target zene PluginBrowserRowTest -j4` -> `build-green-2.log`, EXIT=0
- GREEN run: `ctest -R '^PluginBrowserRowTest$' --output-on-failure` -> `test-green-14.log`, EXIT=0 (all pass)
- 4b reverse: `git diff -- src/gui/PluginBrowser.cpp include/PluginBrowser.h > fix.patch` (EXIT=0), `git apply -R fix.patch` (EXIT=0), rebuild `build-red-4b.log` (EXIT=0), run `test-red-4b.log` EXIT=8 (4 failures: the three current-row cases and the root case; the single-case run `test-red-4b-one.log` EXIT=1)
- 4b forward: `git apply fix.patch` (EXIT=0), rebuild `build-green-4b.log` (EXIT=0), run `test-green-4b.log` EXIT=0
- Family: `ctest -R '^(PluginBrowserRowTest|EffectPickerOrganiserTest|DeviceOrganiserTest)$' --output-on-failure` -> `test-family.log`, EXIT=0
- GUI proof (round 2, menu-driven): `ZENE_GUI_PROOF_DIR=<log>/proof ./build/tests/PluginBrowserRowTest aFavouriteChangeKeepsTheCurrentRowCurrent` -> `test-proof-1.log`, EXIT=0; screenshot `proof/proof-browser-row-restored.png` (sha256 789fbbe8606b6ebd774d0cdf54469333bcb684caa74dcc1ba7f5749831e5cb06) shows the restored highlighted TripleOscillator row under Zene Studio with the new Favourites copy present. Driver: the test right-clicks the row (context menu at `src/gui/PluginBrowser.cpp:557`), triggers "Add to Favourites", lets the queued rebuild complete, asserts the restored current row, captures `window.screenshot`, then presses Enter which loads the instrument.
- Round-2 runs (r2 log folder): build `build-2.log` EXIT=0; focused test `ctest -R '^PluginBrowserRowTest$'` -> `test-green-1.log` EXIT=0; 4b reverse (`git diff be86a89e2f HEAD -- src/gui/PluginBrowser.cpp include/PluginBrowser.h > fix.patch` EXIT=0, `git apply -R` EXIT=0) rebuild `build-red-4b.log` EXIT=0, run `test-red-4b.log` EXIT=8 (the menu-driven favourite case fails first, with the other three current-row cases); 4b forward (`git apply` EXIT=0) rebuild `build-green-4b.log` EXIT=0, run `test-green-4b.log` EXIT=0.
- Gates: `python3 .../feature_check.py <worktree>` -> `feature-check-3.log`, EXIT=0 (RESULT: PASS; plain output in the log). Registration: `tests/upstream-modifications.txt` gained the `src/gui/PluginBrowser.cpp` line for cluster new-p8-187 in the same commit; the test file was already registered in `tests/fork-sources.txt`.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it: round-1 4b
  (r1 logs) reverted only `src/gui/PluginBrowser.cpp` + `include/PluginBrowser.h`, EXIT=8 without
  and EXIT=0 with; round 2 repeats it for the menu-driven test against the delivered commit
  `8018672a2c`: `git diff be86a89e2f HEAD -- <product files> > fix.patch` (EXIT=0),
  `git apply -R` (EXIT=0), rebuild EXIT=0, run `test-red-4b.log` EXIT=8 (the context-menu-driven
  favourite case fails: "the rebuild dropped the current row"), `git apply` (EXIT=0), rebuild
  EXIT=0, run `test-green-4b.log` EXIT=0. The pre-fix RED run is `test-red-1.log` EXIT=8.
- Deterministic, no wall-clock timing, sleeps or races: the rebuild is queued with
  `QTimer::singleShot(0)`; the test's seam is `settleRebuild()`, which drains posted events and
  processes events four times (synchronisation on the event queue, no sleep and no timeout), and
  `waitForTheLoaders()` joins the loader threads the row started. The filter case types into the
  browser's own search field with `QTest::keyClicks` (the real `textEdited` path) and asserts the
  filter text before the organiser change queues the rebuild.
- Fix at the cause, complete: the cause is `rebuildKeepingView()` clearing the tree without
  saving the current item (`src/gui/PluginBrowser.cpp:222` originally, `addPlugins()`'s
  `m_descTree->clear()`); the fix saves and restores it there, the single rebuild entry point
  (both callers - the organiser notifier at `src/gui/PluginBrowser.cpp:98` and the row's
  `organised` signal at `:256` - go through it). Siblings have no clear-and-rebuild:
  `EffectSelectDialog::refreshOrganisation()` re-marks rows in place
  (`src/gui/modals/EffectPickerOrganiser.cpp`/`EffectSelectDialog.cpp:272`) and
  `DevicePicker` builds once and only filters (`applyFilter()` retargets a hidden current row,
  `src/gui/shell/DevicePicker.cpp:194`). No control commands added; no audio-thread code touched;
  undo unchanged (the organiser change itself is the existing `plugin.organise` command).
- No collateral damage: the change is GUI view state only - it reads the tree's current item and
  row keys and calls `setCurrentItem`; no project or config data is written, read differently or
  limited, so old projects and saved organiser data load exactly as before. The one behavioural
  edge it adds is clearing a stale current item when the saved plugin is no longer visible
  (hidden/filtered), which previously was an auto-picked first row - Enter then loads nothing
  instead of an arbitrary plugin, matching `BrowserPanel`'s "nothing highlighted yet" contract.
- Verdict is FIXED (not ALREADY-FIXED/FALSE-POSITIVE), so no such citation is owed; the REAL
  evidence is the RED run above.
- Unverified: Qt 5 / MSVC builds were not run here (only this box's Qt 6 build); the fix uses no
  Qt-6-only API (`QTreeWidgetItemIterator`, `setCurrentItem` are in both).

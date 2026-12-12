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

Driven on the real `PluginBrowser` the main window shows (tripleoscillator), through
`plugin.organise` (the row menu's command) and the browser's own search field:

| case | covers |
| --- | --- |
| `aFavouriteChangeKeepsTheCurrentRowCurrent` | normal path: favourite change keeps the row current under its root; Enter then loads it on a new track |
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
- GUI proof: `ZENE_GUI_PROOF_DIR=<log>/proof ./build/tests/PluginBrowserRowTest aFavouriteChangeKeepsTheCurrentRowCurrent` -> `test-proof-2.log`, EXIT=0; screenshot `proof/proof-browser-row-restored.png` (sha256 e2ed0c7fb38a1830beed52cf0986f88f2b4c88e70bea20e904027ce223a9f005) shows the restored highlighted TripleOscillator row under Zene Studio with the new Favourites copy present. Driver: the test sets the tree's current item, runs the row menu's `plugin.organise` command, lets the queued rebuild run, asserts the current row, captures `window.screenshot`, then presses Enter.
- Gates: `python3 .../feature_check.py <worktree>` -> `feature-check-3.log`, EXIT=0 (RESULT: PASS; plain output in the log). Registration: `tests/upstream-modifications.txt` gained the `src/gui/PluginBrowser.cpp` line for cluster new-p8-187 in the same commit; the test file was already registered in `tests/fork-sources.txt`.

## Self-check

- RED/GREEN: yes, above (`test-red-1.log` EXIT=8 before the product change; `test-green-4b.log` EXIT=0 with it; 4b `test-red-4b.log` EXIT=8 without it).
- Test catches the bug, not a tautology: the assertions fail on the unmodified product code (current item is null after the rebuild) and pass with the fix; no assertion was weakened.
- Siblings checked: `EffectSelectDialog` and `DevicePicker` (see Fix). No control commands added; no audio-thread code touched; undo unchanged.
- Unverified: Qt 5 / MSVC builds were not run here (only this box's Qt 6 build); the fix uses no Qt-6-only API (`QTreeWidgetItemIterator`, `QSet`, `setCurrentItem` are in both).

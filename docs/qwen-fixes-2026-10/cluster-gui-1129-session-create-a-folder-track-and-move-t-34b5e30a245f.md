FIXED

# gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f - folder row has no collapse arrow

Scope of the verdict: the **missing collapse arrow** is fixed. The other half of the finding
(dragging a track onto a folder row should make it a child) is NOT changed - see "Not changed" below.

## Decision: REAL (collapse arrow)

- `src/tracks/TrackFolder.cpp:198-208` (before the fix) built the folder row from a bare `gui::TrackView`,
  the header label and a `FolderSummaryLane`. No arrow; the docstring above it (0.3.0 text) says so.
- The state the arrow would drive was reachable only from the Folder menu
  (`src/gui/TrackFolderMenu.cpp:100`, `Collapsed`) and the socket (`track.folder_set_collapsed`,
  `src/core/ControlCommandsTrackFolder.cpp:175`). The list already hides collapsed children
  (`src/gui/editors/TrackContainerView.cpp:316-324`, `hiddenByFolder`).
- RED reproduced it on this branch before any product change: the folder's header column had no
  `folderCollapseArrow` (see commands).

## Fix

`src/tracks/TrackFolder.cpp`: `addCollapseArrow()` (called from `TrackFolder::createView`) adds a 16 px
`QToolButton` (object name `folderCollapseArrow`) just right of the header label.
- A click invokes `track.folder_set_collapsed` with the flipped flag - the same command the menu runs, so one undo
  step, song marked modified, and no new control command.
- `showCollapsedState()` sets the arrow (down = expanded, right = collapsed), accessible name and tooltip. It is
  run at construction (so a loaded collapsed folder starts right) and on `TrackFolder::stateChanged`
  (queued, like the list's own re-layout), so menu, socket and undo collapses turn it too.
- GUI-thread only; nothing on the audio thread. No saved-data or serialization change.
- The existing `TrackView` indent code moves every direct child of the settings widget by the folder depth,
  so the arrow indents with the label in nested folders.

## Not changed (needs a design decision) - NEEDS-CONTEXT for this half

"Dragging a track onto a folder only reorders" is the existing contract: `TrackView::mouseMoveEvent`
(`src/gui/tracks/TrackView.cpp:521-543`) swaps row order via `moveTrackViewUp/Down`; membership is set by
`track.set_folder` / Folder > Move to folder (`docs/KNOWN-LIMITATIONS.md` M3 entry, `TrackFolderMenuTest`).
Making a drag reparent would change every reorder past a folder row (rows swap as soon as the pointer is over
another row, so there is no "dropped on the folder" moment to detect) and the undo story for it. I did not guess
that behaviour. It needs a decision on the gesture (drop zone, modifier or an indent drag).

## Commands (copied from my logs; LOGDIR = /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f.r1/logs)

Test: `TrackFolderMenuTest::aFolderRowHasACollapseArrowThatFoldsItsChildren` (tests/src/gui/TrackFolderMenuTest.cpp).
It uses only code on the base (`Track::create`, `setParentFolder`, `findChild` by name, a click), so the red run
fails on its behaviour assertion.

| Step | Command | EXIT |
|---|---|---|
| RED build (first try: my test had a const-correctness compile error, fixed) | `cmake --build build --target TrackFolderMenuTest -j4 > LOGDIR/red-build-1.log` | 2 |
| RED build | `cmake --build build --target TrackFolderMenuTest -j4 > LOGDIR/red-build-2.log` | 0 |
| RED test | `ctest -R TrackFolderMenuTest --output-on-failure > LOGDIR/red-test-1.log` (build/tests) | 8 |
| GREEN build | `cmake --build build --target zene TrackFolderMenuTest TrackFolderTest FolderSummaryLaneTest MixerSendsOnFadersTest -j4 > LOGDIR/green-build-1.log` | 0 |
| GREEN test | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR/green-test-1.log` | 0 |
| family | `ctest -R '^(TrackFolderMenuTest\|TrackFolderTest\|FolderSummaryLaneTest\|MixerSendsOnFadersTest)$' --output-on-failure > LOGDIR/green-family-1.log` | 0 (4/4 passed) |
| 4b revert | `git diff -- src/tracks/TrackFolder.cpp > LOGDIR/fix.patch && git apply -R LOGDIR/fix.patch` | 0 |
| 4b build | `cmake --build build --target TrackFolderMenuTest -j4 > LOGDIR/rev-build-1.log` | 0 |
| 4b reverted test | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR/rev-test-1.log` | 8 |
| 4b reapply | `git apply LOGDIR/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene TrackFolderMenuTest -j4 > LOGDIR/restored-build-1.log` | 0 |
| 4b restored test | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR/restored-test-1.log` | 0 |
| gates | `python3 .../feature_check.py <worktree> > LOGDIR/gates-1.log` | 0 (8 PASS) |
| GUI driver | `QT_QPA_PLATFORM=offscreen python3 LOGDIR/../driver/folder_arrow_driver.py <worktree> build/zene LOGDIR/shots > LOGDIR/driver-1.log` | 0 |

Red and reverted-red both stop at:
`FAIL! : TrackFolderMenuTest::aFolderRowHasACollapseArrowThatFoldsItsChildren() 'arrow != nullptr' returned FALSE. (the folder's row has no collapse arrow)`
(the other 5 test functions passed in that run).

GUI harness: the driver starts the real `build/zene` headless and over the control socket runs `track.add` (folder
and sample), `track.set_folder`, `window.screenshot`, `track.folder_set_collapsed`, `window.screenshot`.
The screenshots show the folder row with a down arrow (child row visible below it) and then a right arrow (child
row gone): `LOGDIR/shots/folder-expanded.png` sha256 aef7c4c6984d21a8ad12e53ebccecfbbd539d182f547d92c4b92c5bacaaa593a,
`LOGDIR/shots/folder-collapsed.png` sha256 82940db26a0f4635f68387152feb62d84c598d06a7bbc77143d806e8235bc1b2.
The click handler itself is exercised by the Qt test (`arrow->click()` folds and unfolds).

## Self-check

- Regression fails without the fix and passes with it: yes - red-test-1 EXIT=8, rev-test-1 EXIT=8, green-test-1 EXIT=0, restored-test-1 EXIT=0.
- Deterministic: no sleeps or timestamps; `QTRY_*` waits only for the queued `stateChanged` slot and the list re-layout.
- Cause fixed, siblings checked: `createView` is the only place the folder row is built; other track views have no
  collapse state. The click goes through the same command as the menu, so undo/modified behaviour is identical.
- No collateral damage: view construction only; no save format, command, or schema change; no new control command
  (ControlCommandsSnapshot untouched). The menu toggle is kept as is.
- Realtime: GUI thread only.
- Skips: none added (no QSKIP/QEXPECT_FAIL).
- New function complexity: `addCollapseArrow` and `showCollapsedState` are straight-line (CCN 1); gate `complexity` PASS.
- Registration: `src/tracks/TrackFolder.cpp` is fork-new and already in tests/fork-sources.txt; the test file is already in
  tests/upstream-modifications.txt; gate `fork-sources` PASS.
- Unverified: the Qt5/MSVC build (only the local Qt 6 / gcc build ran); `Qt::RightArrow/DownArrow` and `QToolButton::setArrowType` exist in Qt 5 and 6.

Delegation: Haiku ran the RED build/test, the GREEN build/test/family, and the 4b revert-rebuild-reapply sequence; I read the logs for the key facts (red FAIL line, green pass lines) myself.

## Other findings

- The folder row's header label shows an empty name for a folder made with `track.add type=folder` (screenshot shows a blank label); not touched.
- The `createView` docstring's 0.3.0 history (no pin or indent affordance, "no chevron") and the `track.folder_set_collapsed` description ("no chevron is drawn", tools/mcp-zene-control/zene_control/commands_snapshot.json:33604, and include/TrackFolder.h:121) are now stale; I only annotated the docstring because changing a command description moves the ControlCommandsSnapshot canary.

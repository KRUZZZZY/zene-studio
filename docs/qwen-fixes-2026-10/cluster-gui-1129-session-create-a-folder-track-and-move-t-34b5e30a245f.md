FIXED

# gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f - folder row has no collapse arrow

Round 2 added the other half of the finding: dragging a track onto a folder row now makes it a child.
Round 1 added the collapse arrow.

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

## Round 2: dragging a track onto a folder (reviewer: "does not make it a child")

Cause: `TrackView::mouseMoveEvent` (`src/gui/tracks/TrackView.cpp`, Action::Move branch) only swapped rows with
`moveTrackViewUp/Down`; nothing set membership, which only `track.set_folder` / Folder > Move to folder did.

Fix (GUI only, no new control command):
- `TrackView::mouseMoveEvent` first asks `aimAtFolder()`. Over a folder row this track is not in and may join
  (`TrackFolder::canHold`: not itself, not one of its own ancestors), the drag aims at the folder instead of swapping,
  except in the row's far quarter (the quarter the pointer reaches last: top quarter when dragging up, bottom when
  dragging down), which still swaps - so a track can still be dragged past a folder. A pointer over a plain row,
  over the track itself, or over a folder it is already in behaves exactly as before.
- `TrackView::onTrackGripReleased` (the grip's release ends the drag) calls `dropIntoFolder()` if the drag was aimed at a
  folder; that calls the new `moveTrackIntoFolder()` (`src/gui/TrackFolderMenu.cpp`, declared in
  `include/TrackFolderMenu.h`), which runs `track.set_folder` - the menu's own command, so one undo step, the project
  marked modified, a refusal shown like the menu's.
- Membership only: the track keeps its row (docs/TRACK-FOLDER-DESIGN.md 8.3). I first also moved the row under the folder
  and the undo test caught that `TrackContainer::moveTrack` (`src/core/TrackContainer.cpp:368-390`) journals every reorder
  as its own undo step, so the drop became two steps; that repositioning was removed. A drag that swaps rows before the drop
  journals those moves as it always did.

Test (`tests/src/gui/TrackFolderMenuTest.cpp`) - real Qt events: a press on the track's grip, a move over the folder's row, a
release on the grip:
- `draggingATrackOntoAFolderMakesItAChildThatTheArrowCollapses`: drop at the middle of the folder's row; the track's
  `parentFolder()` is the folder, its row is under the folder's, the arrow hides it and shows it again.
- `aDragIntoAFolderIsOneUndoStep`: the same from above (dragging down), then one `control.undo` takes it back out.
- `draggingPastAFolderOnlyReorders`: a drag to the far quarter swaps the rows and leaves the track out of the folder.
It uses only code on the base (grip, `QMouseEvent`s, `Track::create`), so with the product change reverted it builds and
fails on its behaviour assertion.

## Commands (copied from my logs; LOGDIR2 = /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f.r2/logs)

| Step | Command | EXIT |
|---|---|---|
| GREEN build #1 (before the repositioning was removed) | `cmake --build build --target zene TrackFolderMenuTest TrackFolderTest FolderSummaryLaneTest MixerSendsOnFadersTest -j4 > LOGDIR2/green-build-1.log` | 0 |
| test #1 | `ctest -R '^TrackFolderMenuTest$' > LOGDIR2/green-test-1.log` | 8 (`aDragIntoAFolderIsOneUndoStep`: undo took the row move, not the membership) |
| GREEN build | `cmake --build build --target zene TrackFolderMenuTest TrackFolderTest FolderSummaryLaneTest MixerSendsOnFadersTest -j4 > LOGDIR2/green-build-2.log` | 0 |
| GREEN test | `ZENE_GUI1129_SHOT_DIR=LOGDIR2/shots ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR2/green-test-2.log` | 0 |
| family | `ctest -R '^(TrackFolderMenuTest\|TrackFolderTest\|FolderSummaryLaneTest\|MixerSendsOnFadersTest)$' > LOGDIR2/green-family-2.log` | 0 |
| 4b revert | `git diff -- include/TrackFolderMenu.h include/TrackView.h src/gui/TrackFolderMenu.cpp src/gui/tracks/TrackView.cpp > LOGDIR2/fix.patch && git apply -R LOGDIR2/fix.patch` | 0 |
| 4b build | `cmake --build build --target TrackFolderMenuTest -j4 > LOGDIR2/rev-build-2.log` | 0 |
| 4b reverted test | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR2/rev-test-2.log` | 8 |
| 4b reapply | `git apply LOGDIR2/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene TrackFolderMenuTest -j4 > LOGDIR2/restored-build-2.log` | 0 |
| 4b restored test | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOGDIR2/restored-test-2.log` | 0 |
| gates | `python3 .../feature_check.py <worktree> > LOGDIR2/gates-1.log` | 0 (8 PASS) |

The reverted run fails exactly the two drag-into-folder tests and passes the reorder test (`rev-test-2.log`):
`FAIL! draggingATrackOntoAFolderMakesItAChildThatTheArrowCollapses() Compared QObject pointers are not the same, Actual (rows.track->parentFolder()): <null>` (TrackFolderMenuTest.cpp:209) and the same for `aDragIntoAFolderIsOneUndoStep` (:230); `Totals: 8 passed, 2 failed`.

GUI evidence: the test, run with `ZENE_GUI1129_SHOT_DIR` set, writes `grab()` PNGs of the main window after the drag and after the arrow click
(the control socket has no mouse command and I may not add one, so `window.screenshot` cannot drive a drag):
`LOGDIR2/shots/drag-folder-child.png` sha256 cdb44206519e7aee84a5b0165cb1b51538717a16bd6aef886b2d709e34406069 (folder row with the down arrow and the dropped track below it),
`LOGDIR2/shots/drag-folder-collapsed.png` sha256 fc341d60b62655bb48601bd82be601c778b361650225e154817134547cfc8031 (right arrow, the child row gone).
The round-1 shots (`logs` of the r1 run) show the arrow driven over the socket.

Design choices a reviewer may want to change: the quarter-row zone rule, and no row move on drop.

## Round 1 commands (collapse arrow; LOGDIR = /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f.r1/logs)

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

- Regression fails without the fix and passes with it (exit codes): round 2 - rev-test-2 EXIT=8 (two drag tests fail), restored-test-2 EXIT=0, green-test-2 EXIT=0; round 1 - red-test-1 EXIT=8, green-test-1 EXIT=0 (r1 logs).
- Deterministic: no sleeps, timestamps or races. The drag is three `QApplication::sendEvent` calls with chosen positions (press on the grip, move over the folder row, release on the grip); `QTRY_*` only waits for the event loop to apply the queued arrow/list updates.
- Fix at the cause and complete: the missing membership step is `TrackView::onTrackGripReleased` -> `dropIntoFolder` -> the Folder menu's own command, so drag, menu and socket cannot disagree. Siblings checked: the grip is the only thing that sets Action::Move (`TrackView.cpp` `onTrackGripGrabbed`); Ctrl+grip starts a copy drag (`TrackGrip.cpp:80-95`) and never reaches Move, so it is untouched; a folder dragged over its own descendants is refused by `canHold`, and a track already in the folder reorders as before.
- Undo: the drop is exactly the one `track.set_folder` step (`aDragIntoAFolderIsOneUndoStep`); I removed an extra row move that made it two steps (see Round 2).
- No collateral damage: GUI event handling only; no save format, schema or control command changes; plain-row drags are unchanged; passing a folder still works through the row's far quarter (`draggingPastAFolderOnlyReorders`). Folder tests (TrackFolderTest, FolderSummaryLaneTest, MixerSendsOnFadersTest) pass.
- Realtime: GUI thread only; nothing on the audio thread.
- Skips: none added.
- Complexity / file length: gate `complexity` and `file-length` PASS (no new item in my files).
- Registration: all changed files are already registered (gate `fork-sources` PASS).
- Unverified: the Qt 5 / MSVC build (only the local Qt 6 / gcc build ran); the drag was driven with synthetic events, not a physical mouse.

Delegation: Haiku ran the green build/test, then the green, revert-red, restore sequence in round 2 (and the round-1 builds/tests); I read the logs for the key lines and the screenshots myself.

## Other findings

- The folder row's header label shows an empty name for a folder made with `track.add type=folder` (screenshot shows a blank label); not touched.
- The `createView` docstring's 0.3.0 history (no pin or indent affordance, "no chevron") and the `track.folder_set_collapsed` description ("no chevron is drawn", tools/mcp-zene-control/zene_control/commands_snapshot.json:33604, and include/TrackFolder.h:121) are now stale; I only annotated the docstring because changing a command description moves the ControlCommandsSnapshot canary.

FIXED

# gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f - folder row has no collapse arrow

Round 3 (this round) finishes the other half of the finding: dragging a track onto a folder row makes it a child
and moves its row under the folder, in one undo step. Round 1 added the collapse arrow; round 2's drag set membership
only and left the row where the drag ended, which the reviewer sent back.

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

## Decision: REAL (drag onto a folder)

- Before round 2, `TrackView::mouseMoveEvent` (`src/gui/tracks/TrackView.cpp`, Action::Move branch, now line 541)
  only swapped rows with `moveTrackViewUp/Down`, and the grip release (`onTrackGripReleased`, now line 653) only
  cleared the action. Membership came only from Folder > Move to folder / `track.set_folder`.
- Round 2 (commit c006e6ae64) set membership through `track.set_folder` but left the row where the drag ended, so a
  track dragged down onto a folder stayed above it as a "child" (rev-test-2 below shows that: row 5, folder row 6).

## Fix (round 3, GUI only; no control command, wire schema or TRACK-FOLDER-DESIGN 8.3 change)

`src/gui/tracks/TrackView.cpp`:
- `aimAtFolder` (line 664) and its quarter-row rule are unchanged: over a folder row the track may join, the drag
  aims at the folder instead of swapping; the row's far quarter still swaps, so a track can pass a folder. Plain
  reorders are unchanged.
- `TrackView::dropIntoFolder` (line 728) no longer runs `track.set_folder`. It checks the folder still exists and
  `canHold` the track, then records ONE step with `control::addUndoStep(undo, redo)` and applies the forward half:
  - `indexUnderFolder` (line 690): the index just after the folder's last descendant (recursive, via the
    `parentFolder()` chain), or just after the folder when it has none, counted with the dragged track left out of
    the list - the index `control::moveTrackToIndex` takes.
  - `applyFolderDrop(id, folderId, index)` (line 707), by track id (an undo step never holds a Track*): 
    `setParentFolder(folder)` (nullptr for the root), then `control::moveTrackToIndex` (records no undo step: it holds
    the structural-replay guard), then the song editor's `TrackContainerView::moveTrackView(view, index)` moves the
    on-screen row. The model is already at that index, so `TrackContainer::moveTrack` journals nothing
    (`src/core/TrackContainer.cpp:368-390`, `from != indexTo` guard) - the same pattern as `placeRowView`
    (`src/core/ControlCommandsTrackRole.cpp:179-195`).
  - Forward = `applyFolderDrop(id, folder, target)`; undo = `applyFolderDrop(id, previousFolder, originalIndex)`, where
    `originalIndex` is the row at release (rows the drag swapped on the way were journalled as their own steps, as before).
  - `Song::setModified()`.
- `include/TrackView.h`: the `dropIntoFolder` comment updated. `include/TrackFolderMenu.h` / `src/gui/TrackFolderMenu.cpp`:
  round 2's `moveTrackIntoFolder` helper (its only caller was the old drop) is removed, so both files are back to their
  base content.
- GUI thread only; nothing on the audio thread. Saved data unchanged (membership was already saved; order was too).

## Test (`tests/src/gui/TrackFolderMenuTest.cpp`, real Qt events: press on the grip, move over the folder row, release)

- `draggingATrackOntoAFolderMakesItAChildThatTheArrowCollapses` (r2): drag up onto a folder; child, row under it; the arrow hides/shows it.
- `aDragIntoAFolderIsOneUndoStep` (extended): drag DOWN onto a folder; parent is the folder, row == folder row + 1, model index
  == view row; ONE `control.undo` restores parent null AND the original row; `control.redo` puts it back in and under the folder.
- `aDroppedTrackLandsUnderTheFoldersLastChild` (new): T, F, C with C in F; drag T down onto F; T's row == C's row + 1, both in F;
  the arrow hides both and shows both.
- `draggingPastAFolderOnlyReorders` (r2, unchanged): the far quarter still only reorders.
- `saveShot` (evidence only, active only with `ZENE_GUI1129_SHOT_DIR`) now processes events before `grab()` so the picture shows the
  re-laid-out rows.

## Commands (round 3; LOG3 = /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-create-a-folder-track-and-move-t-34b5e30a245f.r3/logs)

All builds from the worktree, all ctest runs from `build/tests`. Subagents ran them; I checked the logs' summary/FAIL lines.

| Step | Command | EXIT |
|---|---|---|
| GREEN build | `cmake --build build --target zene TrackFolderMenuTest TrackFolderTest FolderSummaryLaneTest MixerSendsOnFadersTest -j4 > LOG3/green-build-1.log 2>&1` | 0 |
| GREEN test | `ZENE_GUI1129_SHOT_DIR=LOG3/shots ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG3/green-test-1.log 2>&1` | 0 |
| family | `ctest -R '^(TrackFolderMenuTest\|TrackFolderTest\|FolderSummaryLaneTest\|MixerSendsOnFadersTest)$' --output-on-failure > LOG3/green-family-1.log 2>&1` | 0 (4/4) |
| RED vs pre-drag base | `git diff c006e6ae64~1 -- include/TrackView.h src/gui/tracks/TrackView.cpp include/TrackFolderMenu.h src/gui/TrackFolderMenu.cpp > LOG3/fix.patch && git apply -R LOG3/fix.patch` | 0 |
| | `cmake --build build --target zene TrackFolderMenuTest -j4 > LOG3/rev-build-1.log 2>&1` / `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG3/rev-test-1.log 2>&1` | 0 / **8** |
| | `git apply LOG3/fix.patch` | 0 |
| RED vs round 2 (membership only, HEAD) | `git diff HEAD -- <same 4 files> > LOG3/fix-vs-head.patch && git apply -R LOG3/fix-vs-head.patch`; build `rev-build-2.log`; test `rev-test-2.log`; `git apply LOG3/fix-vs-head.patch` | 0; 0; **8**; 0 |
| restored | build `restored-build-1.log` / test `restored-test-1.log` | 0 / 0 |
| shots added to the test | build `green-build-3.log`; `ZENE_GUI1129_SHOT_DIR=LOG3/shots ctest -R '^TrackFolderMenuTest$' --output-on-failure -V > LOG3/green-test-3.log 2>&1`; family `green-family-3.log` | 0; 0 (`Totals: 11 passed, 0 failed, 0 skipped`); 0 (4/4) |
| final 4b (final test file) | `git diff c006e6ae64~1 -- include/TrackView.h src/gui/tracks/TrackView.cpp include/TrackFolderMenu.h src/gui/TrackFolderMenu.cpp > LOG3/fix-final.patch && git apply -R LOG3/fix-final.patch` | 0 |
| | `cmake --build build --target zene TrackFolderMenuTest -j4 > LOG3/rev-build-3.log 2>&1` | 0 |
| | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG3/rev-test-3.log 2>&1` | **8** |
| | `git apply LOG3/fix-final.patch` | 0 |
| | `cmake --build build --target zene TrackFolderMenuTest -j4 > LOG3/restored-build-3.log 2>&1` | 0 |
| | `ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG3/restored-test-3.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG3/gates-1.log 2>&1` (final product code; gates-2.log repeats it after the test-only shot change, run with `python3 -I`) | 0 (8 PASS, `RESULT: PASS`); 0 |

`rev-test-3.log` (fix reverted to the pre-drag base): `Totals: 8 passed, 3 failed, 0 skipped`:
- `FAIL! draggingATrackOntoAFolderMakesItAChildThatTheArrowCollapses() ... Actual (rows.track->parentFolder()): <null>` (TrackFolderMenuTest.cpp:212)
- `FAIL! aDragIntoAFolderIsOneUndoStep() ... Actual (rows.track->parentFolder()): <null>` (:234)
- `FAIL! aDroppedTrackLandsUnderTheFoldersLastChild() ... Actual (track->parentFolder()): <null>` (:262)

`rev-test-2.log` (round 2's membership-only drop): `Totals: 9 passed, 2 failed`:
- `FAIL! aDragIntoAFolderIsOneUndoStep() Actual (rowOf(rows.track)): 5 Expected (rowOf(rows.folder) + 1): 7` (:233)
- `FAIL! aDroppedTrackLandsUnderTheFoldersLastChild() Actual (rowOf(track)): 7 Expected (rowOf(child) + 1): 10` (:261)

GUI evidence. The control socket has no mouse command and a bug fix may not add one, so `window.screenshot` cannot drive a drag.
The Qt test drives the real drag and, with `ZENE_GUI1129_SHOT_DIR` set, saves `grab()` of the main window (green-test-3.log run, EXIT 0):
- `LOG3/shots/drag-down-under-last-child.png` sha256 d7417dc68e2fb61ca2b42a7db67226e170577227fb671f75a24d109d55c71bae: the
  dragged track (selected in the inspector, trk-10) is indented under the folder's existing child, below the folder row with the down arrow.
- `LOG3/shots/drag-down-under-last-child-collapsed.png` sha256 bddd32fbaa57013593225228a74f458f765f347dc0cd5bd6ac29962b848144b1:
  the same folder with the right arrow and both child rows hidden.
- `LOG3/shots/drag-folder-child.png` sha256 654548a688ded254bc5a5c41bf83f5efe068a2a1cf411839b52b91ae6d845dec and
  `LOG3/shots/drag-folder-collapsed.png` sha256 5a6a5d90d35dffb34077e75c2de89b9e9fc264e6cbfa900c338fce150f1829e4 (drag up, expanded / collapsed).
I viewed the two drag-down images myself.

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

- Regression fails without the fix and passes with it: rev-test-3 EXIT=8 (3 drag tests fail on membership), restored-test-3 EXIT=0,
  green-test-3 EXIT=0; against round 2's product rev-test-2 EXIT=8 (fails on the row). Round 1: red-test-1 EXIT=8, green-test-1 EXIT=0 (r1 logs).
- Deterministic: no sleeps, timestamps or races. The drag is three `QApplication::sendEvent` calls with chosen positions; `QTRY_*`
  only waits for the event loop to apply the queued arrow/list updates.
- Fix at the cause and complete: the drop is `onTrackGripReleased` -> `dropIntoFolder`. Siblings: the grip is the only thing that sets
  Action::Move (`onTrackGripGrabbed`); Ctrl+grip starts a copy drag and never reaches Move; the Folder menu and `track.set_folder`
  stay membership-only by design (TRACK-FOLDER-DESIGN 8.3) and are untouched. Undo/redo of the drop look the track and folders up by id
  (`control::trackWithId`), so a step survives the objects being rebuilt by other steps.
- Undo: one honest step - `aDragIntoAFolderIsOneUndoStep` undoes membership AND row with a single `control.undo` and redoes both with one
  `control.redo`; `moveTrackToIndex` holds the replay guard and `moveTrackView` finds the model already at the index, so no extra reorder step.
- No collateral damage: no save format, schema or control command change; plain-row drags and passing a folder are unchanged
  (`draggingPastAFolderOnlyReorders`); folder tests TrackFolderTest, FolderSummaryLaneTest, MixerSendsOnFadersTest pass.
- Realtime: GUI thread only; nothing new on the audio thread (`moveTrackToIndex` -> `TrackContainer::moveTrack` is the product's own reorder path).
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable, the verdict is FIXED (REAL: see "Decision" sections).
- Skips: none added (no QSKIP/QEXPECT_FAIL).
- Complexity / file length: gates `complexity` and `file-length` PASS (no new item in my files).
- Registration: all changed files already registered; `fork-sources` PASS. TrackFolderMenu.h/.cpp end identical to their base.
- No `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` file changed, so no state-sequence is needed.
- Unverified: the Qt 5 / MSVC build (only local Qt 6 / gcc ran); the drag was driven with synthetic Qt events, not a physical mouse.
- Design limits a reviewer may want to change: a dragged FOLDER moves alone (its children keep their rows, though they stay its members);
  the quarter-row zone rule is unchanged from round 2.

Delegation: Sonnet extended the regression test (my scenarios and assertions) and ran the GREEN, revert-to-base RED, revert-to-round-2 RED
and restore sequence; Haiku ran the gates twice, the rebuild/test after I added the screenshot calls, and the final 4b revert/restore.
I designed and wrote the product change (per the diagnostic checkpoint), reviewed the test diff, read the logs' result lines and viewed the screenshots.

## Other findings

- The folder row's header label shows an empty name for a folder made with `track.add type=folder`; not touched.
- Stale text: the `createView` docstring's 0.3.0 history ("no chevron") and the `track.folder_set_collapsed` description
  (tools/mcp-zene-control/zene_control/commands_snapshot.json, include/TrackFolder.h:121) still say no chevron is drawn; changing the
  command description moves the ControlCommandsSnapshot canary, so it is left alone.
- `TrackContainerView::moveTrackView` calls `PatternTrack::swapPatternTracks` with the track at the destination index, which assumes an
  adjacent swap; a long move of a pattern track (from this drop, or the existing `placeRowView`) would swap pattern indices with a non-neighbour.
  Not changed here.

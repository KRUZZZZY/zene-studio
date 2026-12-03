FIXED

# Cluster gui-1202-session-c-automation-lanes-track-childre-6df5d524a1d5 — undo appends the restored automation track group to the end of the arranger

Finding: `src/gui/editors/TrackContainerView.cpp:205` (branch
`bugs/qwen-gui-1202-session-c-automation-lanes-track-childre-6df5d524a1d5`, base `4a2f1a27cf`).
Reported workflow: remove the first instrument track, the one that owns an automation lane, then
press Ctrl+Z; the rows came back at the bottom of the track list instead of at the top.

## Verdict

REAL, and fixed at the cause. The model already restores the group at its saved indexes; the VIEW
list did not follow it: `addTrackView` appended every new row, and a restored track's row is built
on a later event-loop turn (the `trackAdded` slot is queued), so by the time the row was created the
track was no longer the last one in the model — but the row was still drawn last.

## Evidence (file:line on this branch)

Before the fix (`git show HEAD:src/gui/editors/TrackContainerView.cpp`):

- `:203-205` — `TrackView * TrackContainerView::addTrackView( TrackView * _tv )` began with
  `m_trackViews.push_back( _tv );`: the view list order was creation order, whatever order the model
  held.
- `:137-147` — `TrackContainer::trackAdded` is caught with a DIRECT connection that POSTS
  `createTrackView(added.data())` on a `Qt::QueuedConnection`: a track's row is built on the next
  event-loop turn, so a track that appears and is then reordered before that turn gets its row
  created after the reorder, with nothing to place it.
- `src/core/ControlStructuralSupport.cpp:276-281` (`journalTrackRemoval`'s undo lambda) and
  `:332-341` (`restoreGroup`) — the RESTORE path recreates the track and calls
  `moveTrackToIndex(restored, index)`, i.e. the model does put it back at its saved index. The
  product's own comment there ("... and where it was, not at the end") is the contract the view
  broke.
- `src/core/ControlCommandsArrangement.cpp:345-346` — `track.remove` removes the owner's lanes and
  then the owner, one `journalTrackRemovalWithLanes` step, which is the group the undo restores.
- `src/gui/tracks/TrackView.cpp:208` — the only caller of `addTrackView`, in the `TrackView`
  constructor: every row of every arranger/pattern editor goes through the changed function.

The finding's line 205 is exactly the `m_trackViews.push_back( _tv );` statement on this tree.

## The fix

`src/gui/editors/TrackContainerView.cpp:203-226` — a new file-local helper `rowForTrack()` (line
208) answers "the row this track takes among the rows already drawn": the place the track has in
the model (`TrackContainer::trackIndex`, `include/TrackContainer.h:95`), found by the first existing
row whose track belongs after it. `addTrackView` now inserts the row there (line 226) instead of
appending it. A track the container does not hold (index `-1`) still goes at the end, as before.
Nothing else changed: `groupedWithLaneChildren` / `realignTracks` still put a lane directly under
its owner, and the scroll layout is refilled from the list by `TrackPinStrip::sync` on every
`realignTracks`, so the widget order follows the list without a second change.

## Regression test

`tests/src/gui/AutomationLaneUndoOrderGuiTest.cpp:239`
`AutomationLaneUndoOrderGuiTest::undoingARemovalDrawsTheRowsBackAtTheirOwnPosition`.

The test builds the reported arrangement in the real application (an instrument track at row 0, its
automation lane under it, two peers after it), removes the first track through the track header's
own **Actions > "Remove this track"** item (the real widget, not the command), then presses the key
combination the Edit menu's Undo action is bound to (Ctrl+Z offscreen) via `QTest::keyClick` on the
main window. It asserts: the removal asked no question (it had a recorded undo), one undo step was
recorded and Ctrl+Z took exactly that one back (`control.undo_depth`), the model rows equal the rows
drawn before the removal, and the DRAWN rows (`SongEditor::trackViews()`, top to bottom, by track
id) equal that same list. Without the fix the first drawn row is a peer (`trk-11`) instead of the
restored owner (`trk-8`).

Why a new file: the same test first lived in `tests/src/gui/AutomationLaneChildGuiTest.cpp`, and
that pushed the file from 499 to 572 code lines — Gate 7 (file length, 500) reports that as a new
violation. The test and its helpers moved to their own file (200 code lines), registered in
`tests/CMakeLists.txt` and both scope manifests; `AutomationLaneChildGuiTest.cpp` is unchanged.

## Commands and exit codes (all from this session; logs in the run's log folder)

`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-c-automation-lanes-track-childre-6df5d524a1d5`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-automation-lanes-track-childre-6df5d524a1d5.r1/logs`.

RED/GREEN with the fix in place first (`$L/newtest-exitcodes3.log`):

| command | exit |
| --- | --- |
| `cmake --build $WT/build --target AutomationLaneUndoOrderGuiTest -j4 > $L/build-22.log 2>&1` | 0 |
| `cd $WT/build/tests && ctest -R AutomationLaneUndoOrderGuiTest --output-on-failure > $L/test-18.log 2>&1` | 0 |

Step 4b (`bash $L/run-4b-final.sh`; codes in `$L/4b-exitcodes-final.log`):

| command | exit |
| --- | --- |
| `git diff -- src/gui/editors/TrackContainerView.cpp > $L/fix.patch` | 0 (`GIT_DIFF_EXIT=0`) |
| `git apply -R $L/fix.patch` | 0 (`GIT_APPLY_REVERSE_EXIT=0`) |
| `cmake --build $WT/build --target AutomationLaneUndoOrderGuiTest -j4 > $L/build-23.log 2>&1` | 0 (`BUILD_REVERTED_EXIT=0`) |
| `cd $WT/build/tests && ctest -R AutomationLaneUndoOrderGuiTest --output-on-failure > $L/test-19.log 2>&1` | **8** (`TEST_REVERTED_EXIT=8`) |
| `git apply $L/fix.patch` | 0 (`GIT_APPLY_EXIT=0`) |
| `cmake --build $WT/build --target AutomationLaneUndoOrderGuiTest -j4 > $L/build-24.log 2>&1` | 0 (`BUILD_FIXED_EXIT=0`) |
| `cd $WT/build/tests && ctest -R AutomationLaneUndoOrderGuiTest --output-on-failure > $L/test-20.log 2>&1` | 0 (`TEST_FIXED_EXIT=0`) |

`$L/test-19.log` (without the fix): `FAIL! : ...undoingARemovalDrawsTheRowsBackAtTheirOwnPosition()
Compared lists differ at index 0. Actual (drawnRows()): "trk-11" Expected (drawnBefore): "trk-8"`.
`$L/test-20.log` (with it): `100% tests passed out of 1`.

The family (`$L/4b-exitcodes-final.log`: `BUILD_FAMILY_EXIT=0`, `TEST_FAMILY_EXIT=0`):

| command | exit |
| --- | --- |
| `cmake --build $WT/build -j4 --target AutomationLaneChildGuiTest TrackViewDeferredLifetimeTest HybridTrackRoleGuiTest TrackFolderMenuTest > $L/build-25.log 2>&1` | 0 |
| `cd $WT/build/tests && ctest -R 'AutomationLanesTest\|AutomationLaneChildrenTest\|AutomationLaneChildGuiTest\|AutomationLaneUndoOrderGuiTest\|TrackFolderTest\|MainWindowTest\|TrackViewDeferredLifetimeTest\|ArrangerTimelineTest\|ArrangerZoomBoundTest\|ArrangerTakePunchTest\|ArrangerFileDropTest\|TrackFolderMenuTest\|MainWindowGeometryTest\|ArrangerKeysNavigatorTest\|ArrangerClipboardKeysTest\|ArrangerOverlaysVideoLaneTest\|HybridTrackGuiTest\|HybridTrackRoleGuiTest\|HybridTrackRoundTripTest\|HybridTrackInstrumentRoleTest' --output-on-failure -j2 > $L/test-21.log 2>&1` | 0 |

`$L/test-21.log`: `100% tests passed out of 20` (every row-touching GUI test in this build, including
the deferred-view lifetime test and the hybrid-track role switch, whose `placeRowView` also reorders
a row after an undo).

GUI harness on the REAL binary (a `src/gui` change needs it). The driver builds the arrangement over
the control socket, removes the first track, undoes it, and captures the window with
`window.screenshot`; the drawn order itself is asserted by the C++ test above.

| command | exit |
| --- | --- |
| `bash $L/run-visual-step.sh` (apply -R, rebuild, capture, apply, rebuild, capture) | 0 |
| `$L/visual-exitcodes-step.log`: `GIT_APPLY_REVERSE_EXIT=0`, `BUILD_ZENE_REVERTED_EXIT=0`, `DRIVER_BEFORE_FIX_EXIT=0`, `GIT_APPLY_EXIT=0`, `BUILD_ZENE_FIXED_EXIT=0`, `DRIVER_AFTER_FIX_EXIT=0` | 0 each |
| `$L/driver-step2-exitcodes.log`: `BUILD_ZENE_EXIT=0`, `DRIVER_EXIT=0` | 0 each |
| `QT_QPA_PLATFORM=offscreen PYTHONPATH=$WT/tests python3 $L/gui-1202-driver-step2.py $WT/build/zene $L/evidence-step2` | 0 |

Pictures (the socket's own `window.screenshot`, after the same removal and undo):

- `$L/evidence-step2-before-fix/gui-1202-step2-after-undo.png`, sha256
  `01a985a143c3c0f46de016ab38f408b972f950e7f6e83cc21777322905f163da` — the defect: the peers are
  the first two rows and the restored `AudioFileProcessor` + its lane are at the bottom.
- `$L/evidence-step2/gui-1202-step2-after-undo.png`, sha256
  `e4f3c1c56614004604c92c0dad76b45e406f7525d80666a4f9e95b23019a441f` — the fix: `AudioFileProcessor`,
  its lane (indented, ellipsised), then `Peer A`, `Peer B`.

Gates (`$L/gates-final2.log`, unpiped):

| command | exit |
| --- | --- |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $L/gates-final2.log 2>&1; echo $?` | 0 (`FEATURE_CHECK_EXIT=0`, `RESULT: PASS`) |

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

(A first gate run, `$L/gates-final.log`, was FAIL on file-length because the test had been added to
the 499-line `AutomationLaneChildGuiTest.cpp`; that file was restored and the test moved to its own
file. A second, `$L/gates-final2.log`, is the PASS above. `tests/all-sources.txt` and
`tests/fork-sources.txt` derive from `git ls-files`, so the new test is staged in the same change.)

## Registration

- `tests/fork-sources.txt` — the new test file, with its reason (split out for Gate 7).
- `tests/all-sources.txt` — the same path in the whole-tree scope, in `LC_ALL=C` order.
- `tests/CMakeLists.txt` — the target, and the `LMMS_TEST_PLUGIN_DIR` list that lets the test load
  the real `tripleoscillator` like its sibling `AutomationLaneChildGuiTest` does.
- `tests/upstream-modifications.txt` — one new line for the inherited
  `src/gui/editors/TrackContainerView.cpp` change; both manifests end with a newline.

## Self-check

**1. The regression test FAILS with the product change reverted, and PASSES with it.** Proved in
step 4b above: `TEST_REVERTED_EXIT=8` (`$L/test-19.log`, rows differ at index 0) and
`TEST_FIXED_EXIT=0` (`$L/test-20.log`). Same file, same build tree, only `fix.patch` applied.

**2. The test is deterministic.** No wall-clock wait, sleep or race: the removal is driven by
`QAction::trigger()` on the Actions-menu item and the modal answer is clicked from a `QTimer`
started with interval 0 that fires inside the box's own event loop (the pattern its sibling test
uses); the queued row build is awaited with `QCoreApplication::processEvents()`, which runs the
posted event, not a timer; the undo is the key combination the QAction itself carries, read from
`QAction::shortcut()`, so the platform's binding is followed rather than named. The observed data
are track ids and `control.undo_depth`, not timings.

**3. The fix is at the cause and complete.** The cause is the append in `addTrackView`; the only
caller is the `TrackView` constructor (`src/gui/tracks/TrackView.cpp:208`), so every row of every
`TrackContainerView` (song editor, pattern editor) goes through the changed line. Sibling paths
checked: `realignTracks` (still groups lane children and refills the scroll layout from the list via
`TrackPinStrip::sync`), `moveTrackView` (a drag still moves the view and the model together),
`removeTrackView` / `removeAllTrackViews` (list only loses entries), `clearAllTracks`, and the redo
of the same step (`removeGroup` removes by id; no view is created there). The role-switch path
`src/core/ControlCommandsTrackRole.cpp:184-195` (`placeRowView`) queued a `moveTrackView` to work
around this same append; it is unchanged and still correct — with the fix the row is already in
place and its `moveTrackView` finds `indexFrom == indexTo` and returns.

**4. No collateral damage.** No serialization, save format, command, schema or model code changed:
the diff is one GUI function plus a test and its registration. Old projects load through
`removeAllTrackViews()` + `TrackContainer::loadSettings`, which never reaches `addTrackView` with a
stale list; the new row placement is a no-op when the model and the view list already agree, which
`test-21.log` shows for every row-touching GUI test (20 of 20 passed), including project load
(`AutomationLaneChildGuiTest::aLegacyOwnerWithoutTheFoldAttributeLoadsWithItsLaneVisible`) and the
pattern editor (`aZeroWidthPatternEditorKeepsOnePixelPerBar`). No limit or check was added.

**5. ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED, and the evidence above
is the pre-fix code plus a test that fails on it.

**Audio thread.** Nothing added here runs on the audio thread: the change is inside
`TrackContainerView`, a GUI class, on the GUI thread; no allocation, lock, wait, signal or I/O was
added to any render or process path, and no control command was added (the commands snapshot is
untouched).

**Qt 5.15 / MSVC / macOS.** The test's shortcut helper keeps the repository's existing
`#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)` split (`QKeyCombination` vs the packed `int`), uses no
Qt-6-only API elsewhere, no `windows.h` names and no `std::filesystem`.

## Other findings

- `src/core/ControlCommandsTrackRole.cpp:184-195` (`placeRowView`, called at `:222`) exists because
  `moveTrackToIndex` did not move a view.
  The role switch still needs its queued `moveTrackView` for the case where the view already exists;
  it is not a defect now and was left alone.
- A driver whose checks read `arrangement.get_state` cannot see this defect: that command reports the
  MODEL order, which was always right. Measured this session: `$L/driver-step2-before-fix.log` (the
  same driver, run on the build with `fix.patch` reverted, `DRIVER_BEFORE_FIX_EXIT=0` in
  `$L/visual-exitcodes-step.log`) printed every check ok and `PASS`. Only the drawn rows distinguish
  the two builds, which is why the regression test reads `SongEditor::trackViews()` and why the
  screenshots above are the visual evidence.

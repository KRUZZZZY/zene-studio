FIXED

# cluster new-p14-447-port: moving a mixed selection could index past the saved offsets

## Verdict: REAL

`ClipView::setInitialOffsets()` saved one offset per selected **ClipView** and skipped
every other `selectableObject` in the selection (`src/gui/clips/ClipView.cpp`, before this
fix lines 1416-1430). The `Action::MoveSelection` drag in `mouseMoveEvent()` then indexed
that vector two different ways:

- the leftmost-clamp loop used `std::distance(so.begin(), it)` — the clip's position in
  the **whole, mixed** selection — so a non-clip object ahead of a clip shifted every
  later clip's index, and the last clip's index ran past `m_initialOffsets.size()-1`;
- the move loop used the position in the filtered `clips` list, so the two loops could
  also disagree about which offset named which clip.

`RubberBand::selectedObjects()` returns every selected `selectableObject` child
(`src/gui/editors/Rubberband.cpp:41`, `src/gui/editors/Rubberband.cpp:70-84`:
`findChildren<selectableObject*>()` filtered by `isSelected()`), and the code in this
file already filters that list with `dynamic_cast<ClipView*>` in several places
(`getClickedClips()`, now `src/gui/clips/ClipView.cpp:1292`), so a mixed selection is an
expected input, not a hypothetical one. With a mixed selection the leftmost clamp was
computed from the wrong clip (or from out-of-bounds memory), so a selection dragged
toward tick zero was clamped wrongly and could be moved to garbage positions — the RED
runs below show left clips landing at tick 149447600 / 215967248 instead of 0.

## Fix

Offsets are now keyed by the clip they belong to, so position in a mixed selection is
irrelevant and no index exists to run past the end:

- `include/ClipView.h:219`: `m_initialOffsets` is a `QHash<Clip *, TimePos>` instead of a
  positional `QVector<TimePos>` (declaration only, plus the `<QHash>` include).
- `src/gui/clips/ClipView.cpp:160`: constructor initialiser updated to the new type.
- `src/gui/clips/ClipView.cpp:1422-1436` (`setInitialOffsets()`): inserts each selected
  clip's offset under that `Clip*`, still skipping non-ClipView objects.
- `src/gui/clips/ClipView.cpp:943-982` (`mouseMoveEvent()`, `Action::MoveSelection`):
  both the leftmost computation (line 962) and the move loop (line 974) look the offset
  up by clip with `constFind()`; a clip with no saved offset (not selected at the press)
  is skipped instead of being moved by a neighbour's offset or by out-of-bounds memory.

Siblings checked and left consistent, unchanged: `getClickedClips()`
(`src/gui/clips/ClipView.cpp:1292`), the clipboard-key selection
(`src/gui/ArrangerClipKeys.cpp:247`, `selectedViews()`), and `ShellSelection` reporting
filter the same mixed list to ClipViews without positional indexing — they already agree
with this fix's contract. This file has no other reader of `m_initialOffsets`.

No control command was added (the ControlCommandsSnapshot canary does not move), no file
format or journal change, and the move is still the same `Clip::movePosition()` calls
during the drag as before — undo behaviour of a selection move is unchanged.

## Regression test

`tests/src/gui/ArrangerMixedSelectionMoveTest.cpp` (new; registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`):

- `makeMixedScene()` (line 156) builds the real song editor scene: a plain
  `selectableObject` selected on the first track **before** the first clip view, a clip
  at tick 0 on track 1 and the grabbed clip at one bar on track 2, all three selected;
  it asserts `selectedObjects()` is exactly `[mixed, left, grabbed]`.
- `dragGrabbedBy()` (line 178) drives the real `ClipView` press/move/release with
  `QMouseEvent`s (press in the grabbed clip's lower half, clear of the resize grips).
- `aMixedSelectionDragClampsAtZero()` (line 97): dragging two bars left must clamp at
  tick zero (left stays 0, grabbed stays 192). Without the fix this FAILs (see RED).
- `aMixedSelectionDragMovesByTheSameDelta()` (line 108): dragging one bar right moves
  both clips by one bar; without the fix this FAILs too (garbage leftmost clamps it).

Deterministic: no sleeps, no wall-clock, no races. Positions are chosen from
`m_editor->pixelsPerBar()` and fixed tick deltas; the events are delivered
synchronously with `QApplication::sendEvent()`. The mixed object is part of the scene
setup, not a timing seam.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-447-port.r5/logs)

- New test target did not exist until the build tree regenerated: `cmake --build build
  --target ArrangerMixedSelectionMoveTest -j4` EXIT=2 (`build-1.log`, "No rule to make
  target" — the lane guard refuses a manual configure, EXIT=97 in `build-2.log`);
  building an existing target regenerated it: EXIT=0 (`build-3.log`); the new test then
  built after one compile fix to the test itself: EXIT=0 (`build-5.log`).
- RED (initial, fix not yet written): `cmake --build build --target
  ArrangerMixedSelectionMoveTest -j4` EXIT=0 (`build-5.log`);
  `ctest -R '^ArrangerMixedSelectionMoveTest$' --output-on-failure` (from `build/tests`)
  EXIT=8 (`test-1.log`): both test functions FAIL — `aMixedSelectionDragMovesByTheSameDelta`
  showed `Actual (m_leftClip->startPosition().getTicks()): 1181427232`.
- GREEN: `cmake --build build --target zene ArrangerMixedSelectionMoveTest -j4`
  EXIT=0 (`build-6.log`, ClipView.cpp and its includers recompiled for the header change);
  `ctest -R '^ArrangerMixedSelectionMoveTest$' --output-on-failure` EXIT=0 (`test-2.log`,
  run with `ZENE_EVIDENCE_DIR=.../logs/evidence` for the screenshot below).
- Family: first `ctest -R 'Arranger'` EXIT=8 (`test-3-family.log`) only because six
  Arranger test executables had never been built in this tree ("Not Run", not a failure);
  after `cmake --build build --target ArrangerTimelineTest ArrangerZoomBoundTest
  ArrangerTakePunchTest ArrangerFileDropTest ArrangerKeysNavigatorTest
  ArrangerOverlaysVideoLaneTest ArrangerClipboardKeysTest -j4` EXIT=0 (`build-7-family.log`),
  `ctest -R 'Arranger' --output-on-failure` EXIT=0 (`test-4-family.log`):
  "100% tests passed out of 9" (all six previously unbuilt tests plus
  ArrangerClipboardKeysTest, ArrangerMixedSelectionMoveTest and ArrangerZoomNoGestures).
- Step 4b (proves the test catches the bug): `git diff -- include/ClipView.h
  src/gui/clips/ClipView.cpp > .../logs/fix.patch` DIFF_EXIT=0 (92 lines);
  `git apply -R .../logs/fix.patch` REVERT_EXIT=0; rebuild EXIT=0 (`build-8-red.log`);
  `ctest -R '^ArrangerMixedSelectionMoveTest$' --output-on-failure` EXIT=8
  (`test-5-red.log`): both functions FAIL, left clip at 215967248 / 149447600.
  `git apply .../logs/fix.patch` APPLY_EXIT=0; rebuild EXIT=0 (`build-10-green.log`);
  `ctest -R '^ArrangerMixedSelectionMoveTest$' --output-on-failure` EXIT=0
  (`test-7-green.log`). (One combined rebuild attempt ran in the wrong directory and did
  not rebuild — `build-9.log` EXIT=1, `test-6.log` EXIT=8 on the stale RED binary; it was
  rerun correctly as build-10/test-7 above. No GREEN claim rests on it.)
- GUI harness (real `zene` binary over the control socket):
  `QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-447-port.r5/logs/gui` (from
  `tests/`) EXIT=0 (`test-8-gui-harness.log`, "PASS: shell control-surface driver").
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` EXIT=1 on the first run (`feature-check-1.log`) only because the new test
  file was still untracked, so the `git ls-files` recipes in the scope manifests could
  not derive it; with the files staged, the same command EXIT=0 (`feature-check-2.log`):
  all eight rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity "no new item in your files",
  file-length "no new item in your files"), RESULT: PASS.

## Screenshots (the changed entry point, driven)

The changed entry point is the arranger clip drag itself, so the screenshot is taken by
the regression test driving the real `ClipView` press/move/release (not a control
command): with `ZENE_EVIDENCE_DIR` set, `aMixedSelectionDragClampsAtZero()` grabs the
song editor after the leftward drag. I opened the result
(`logs/evidence/mixed-drag-left-clamped.png`, sha256
`41a543ebfb604f3465ded7b9cfc57c19768bfe88e186e77732191e381d7ff298`): the ruler shows bars
1-9, the first track's clip starts under bar 1 (tick 0) and the second track's clip
starts one bar later — exactly the clamped positions the test asserts, after a drag that
without the fix moved the left clip to a garbage tick. The control-socket harness shots
(`logs/gui/shell-arrange.png` sha256
`cd158b43ea97fe22a4ee34824b715c2d24ee0c977f71077d58b8eded0a6f9353`, from
`tests/control-shell.py` EXIT=0 via `window.screenshot`) show the fixed binary rendering
the arrange view; they are supplementary, the widget grab is the driven-interaction
evidence.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it:
  step 4b above — RED `ctest` EXIT=8 (`test-5-red.log`, both functions FAIL with garbage
  ticks 215967248 / 149447600) after `git apply -R` (REVERT_EXIT=0) and rebuild EXIT=0;
  GREEN `ctest` EXIT=0 (`test-7-green.log`) after `git apply` (APPLY_EXIT=0) and rebuild
  EXIT=0. The initial RED before the fix was also EXIT=8 (`test-1.log`).
- Deterministic: no wall-clock timing, sleeps or races. The test injects fixed mouse
  events synchronously (`QApplication::sendEvent`) at positions computed from
  `pixelsPerBar()` and fixed tick deltas (192 ticks/bar), and the mixed-selection order
  is asserted as scene setup (`selectedObjects() == [mixed, left, grabbed]`), so a
  platform where that order cannot be built fails loudly instead of passing vacuously.
- Fix at the cause and complete: the cause was a positional index into a clip-filtered
  vector from an unfiltered (mixed) selection. The fix removes positional indexing
  entirely (keyed by `Clip*` at both use sites, `src/gui/clips/ClipView.cpp:962` and
  `:974`), so mixed selections, reordered selections and clips selected after the press
  (no saved offset → skipped) are all handled by the same lookup. Every other reader of
  this selection was checked: `getClickedClips()` (`:1292`), `selectedViews()` in
  `ArrangerClipKeys.cpp:247`, and `RubberBand::selectedObjects()` itself already filter
  to ClipViews without indexing a parallel vector, so they stay consistent unchanged.
- No collateral damage: the change touches only the in-memory drag offsets of a
  ClipView; nothing is saved, loaded or serialised differently, so old projects load
  exactly as before. No limit or check was added that could reject a legitimate caller —
  a clip without a saved offset is skipped by this drag only (it was never part of the
  pressed selection). The Arranger family (9 tests, `test-4-family.log` EXIT=0) passes.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable — verdict is FIXED. The bug was
  reproduced on this branch (RED exit 8 with out-of-bounds garbage ticks) before the fix.
- Realtime / undo: `mouseMoveEvent()` runs on the UI thread during a mouse drag;
  `constFind()` on a two-entry hashmap and the existing `movePosition()` calls add no
  audio-thread work, allocation policy change, lock, wait or log. Undo is unchanged:
  the same `Clip::movePosition()` calls happen during the drag as before this fix, and
  no control command was added or changed.
- Portability: `QHash`/`constFind`/`constEnd` are Qt 5.15 and Qt 6 API, no Qt-6-only
  calls, no `std::filesystem`, no POSIX paths in the test.
- GUI path: the regression test drives the real ClipView widget (press/move/release
  events on the grabbed clip) and asserts the resulting clip positions on the model;
  the screenshot above is the editor grab after that same drag. It does not call a
  handler or a control command directly.

## Other findings

- While adding the target, `cmake --build build --target ArrangerMixedSelectionMoveTest`
  failed with "No rule to make target" until an existing target was built once to
  regenerate the build tree (the lane guard refuses a manual `cmake -S . -B build`
  configure, EXIT=97). Noted for other lanes; not a product bug.

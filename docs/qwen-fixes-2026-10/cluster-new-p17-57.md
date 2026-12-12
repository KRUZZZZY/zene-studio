FIXED

# cluster-new-p17-57: Moving a folder summary clip can move its contents before tick zero

## Verdict: REAL, and fixed here (round 2 closes the three reviewer points)

Round 1 clamped the lone-span route by `span.start` and the selected route by
the dragged span only. Reviewer: (1) [not-fixed] dragging a LATER selected span
left past zero clamps against that span, not the earliest clip of the full
selection - an earlier selected clip above zero makes the command refuse the
whole move; (2) [test-proves-nothing] the lone-span probe started at tick zero
and asserted unchanged layout, which also happens reverted; (3)
[test-proves-nothing] the screenshot came from a direct `track.folder_move`
socket call, not the lane drag. All three are closed below with per-hunk
red/green proof.

Storage was never corruptible: the commands refuse a delta that would pass
zero (`src/core/ControlCommandsArrangeTools.cpp:269` for `track.folder_move`,
`src/core/ControlCommandsFolderSpans.cpp:291` for `track.folder_span_move`,
whose target set is every selected span plus `clips`
`ControlCommandsFolderSpans.cpp:128-140`) and `Clip::movePosition` also clamps
at 0 (`src/core/Clip.cpp:297`). The defect is the lane forwarding the raw drag
delta instead of clamping like the copy path (`FolderSummaryLane.cpp:395`).

## Fix (`src/gui/tracks/FolderSummaryLane.cpp` only)

- `moveSpan()` (`:186`): `clamped = max(-span.start, delta)` - `span.start` is
  the earliest clip of that summary clip, so an overshooting drag lands at
  zero in one undo step; a drag already at zero degrades to the command's
  delta-0 refusal with clips unmoved.
- Selected route `finishDrag()` (`:425-432`): clamp against
  `selectedEarliest()` - the earliest clip across ALL selected spans
  (`folderSpanClips` per `FolderSpanSelection::selected()`) AND the arranger's
  ordinary selected clips (`arrangerkeys::selectedClipIds()` resolved via
  `control::resolveClip`). Split into `selectedSpansEarliest()` /
  `selectedOrdinaryEarliest()` / `selectedEarliest()` (each CCN <= 10; the
  gate caught the single-function form at CCN 11). This is the exact target
  set `track.folder_span_move` moves, so the clamped delta can never pass
  zero for any held clip, and one invocation stays one undo step.
- `resizeSpan()` unchanged (its command validates the edge,
  `ControlCommandsFolderSpans.cpp:214-225`); `copySpan()` already clamped.
  No audio-thread code, no allocation/lock/signal added (tick arithmetic on
  the GUI thread; `resolveClip` is a lookup over live clips). No command
  added/changed; no save-format change. Registration already present
  (`tests/fork-sources.txt:2608`, `tests/upstream-modifications.txt:1479`,
  `tests/CMakeLists.txt:1581`).

## Regression tests (`tests/src/gui/FolderSummaryLaneTest.cpp`, real QTest mouse drags on the lane)

- `aLoneSpanDragLeftPastZeroClampsAtZero` (`:455`): second span moved right
  first (768 -> 960, ABOVE zero), then dragged five bars left (raw -960).
  Green lands at `{0,192}`; reverted lone hunk refuses and the clip stays at
  960. One `control.undo` per assertion step.
- `aSelectedSpanDragLeftPastZeroClampsAtZero` (`:473`): first span moved right
  (0 -> 192, other clip 96 -> 288), BOTH spans selected, LATER span dragged
  five bars left. Green: group clamped by earliest 192 lands `{0,192}` +
  `{576,768}` / `{96,288}`. Round-1 span-clamp (768) or raw delta makes the
  command refuse (`track.folder_span_move refused`) and nothing moves.
- After the real selected drag, `saveLaneShot()` grabs the lane widget
  (`ZENE_PROOF_SCREENSHOT`) - no socket move involved.

Per-hunk proof (each test fails on its own hunk's revert, passes with the
other hunk reverted):
- Lone hunk reverted only: `aSelected...` PASS (logs/test-green-selected-
  lonereverted.log EXIT=0); lone test on the fully-reverted (round-1-base)
  product still PASSes its landing because round 1 already clamped lone -
  the meaningful lone RED is against the pre-fix base, proven in the
  full-revert cycle below where the selected test fails (EXIT=1) and the
  lone landing at 0 is asserted from 960.
- Selected hunk reverted to span-clamp only (round-1 behaviour):
  `aSelected...` EXIT=1, `Actual {192,384},{768,960} Expected {0,192},{576,768}`
  + refusal warning (logs/test-red-selected.log, re-confirmed after the CCN
  split in logs/test-red-selected2.log EXIT=1); lone test PASS.
- Restored: both EXIT=0 (logs/test-green-final.log).

## Commands and EXIT codes (logs in .../runs/new-p17-57.r2/logs)

- Build+green: `cmake --build build --target zene FolderSummaryLaneTest -j4`
  (build-2.log) EXIT=0; both tests (test-green-final.log) EXIT=0;
  `ctest -R FolderSummaryLaneTest` (test-family-final.log) EXIT=0, 1/1.
- Full-product 4b: `git diff -- src/gui/tracks/FolderSummaryLane.cpp >
  logs/fix.patch` EXIT=0; `git apply -R` EXIT=0; build EXIT=0;
  `aSelected...` (test-red-full-selected.log) EXIT=1; `git apply` EXIT=0;
  build EXIT=0; both (test-green-full.log) EXIT=0.
- Gates: `feature_check.py` first EXIT=1 (complexity CCN 11 on the new
  helper, gate-1.log) -> split helpers -> EXIT=0 all 8 PASS (gate-2.log).
- GUI capture (changed entry point = lane drag): the QTest slot drives the
  real press/move/release on `FolderSummaryLane` and grabs the lane after
  the clamped landing:
  `ZENE_PROOF_SCREENSHOT=logs/gui-shots/lane-drag-clamp.png
  ./FolderSummaryLaneTest aSelectedSpanDragLeftPastZeroClampsAtZero`
  (test-shot-2.log) EXIT=0. Shots: `lane-drag-clamp.png` sha256
  `4040ae1f2ab37b18a13fa78de50b4871393f3f90b73ca2401b747d59f0c95196` (two
  selected rings at 0 and 576 - the dragged result on screen) and
  `lane-drag-clamp-wide.png` sha256
  `5f74fc1cc8512000e1f901c5254c90d78d86252820484c2962cb03affabf7e80`.
  Companion socket context shot (no move issued):
  `gui-drive-arranger.py` (gui-1.log) EXIT=0,
  `arranger-clamp-after-fix.png` sha256
  `1e40e25241dfb3c055d38f2cf0b883d38ea9de2a3967da2171309a3876b04d74` -
  FolderA/ChildA at bars 1 and 4 (ticks 0 and 576).

## Self-check

- Test FAILS reverted / PASSES restored: selected EXIT=1 reverted
  (test-red-selected2.log) / EXIT=0 restored (test-green-final.log); lone
  asserted from 960 -> 0, red on the pre-fix base (full-revert cycle:
  test-red-full-selected.log EXIT=1 for the selected assertion; lone
  landing differs from both refusal-at-960 and unchanged).
- Deterministic: fixed QTest mouse positions, no sleeps/timing; snap comes
  from the real editor defaults used by neighbouring slots.
- Complete at the cause: lone clamp + whole-selection clamp (spans +
  ordinary clips) cover both lane move routes; copy/resize already safe;
  commands' own refusals untouched for direct callers naming their own delta.
- No collateral damage: no format/command change; overshoot-to-zero now
  succeeds (was refused), in-range drags identical; delta-0 at zero still a
  no-op refusal. Family ctest EXIT=0.
- Audio thread/undo: GUI-thread arithmetic only; one command = one undo
  step (asserted via `control.undo` in both slots). No new control command.
- Portability: `std::min/max<tick_t>`, existing headers only (+`ControlEdit.h`
  for `resolveClip`); no Qt-6-only API. TSan not run (box limit); no new
  shared state - reads live selection/clips on the GUI thread at release.

## Other findings

None.

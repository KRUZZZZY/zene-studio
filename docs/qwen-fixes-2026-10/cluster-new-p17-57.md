FIXED

# cluster-new-p17-57: Moving a folder summary clip can move its contents before tick zero

## Verdict: REAL, fixed on this branch (round 3 adds the ordinary-clip lane-drag regression)

The accepted product clamp from round 2 is unchanged on HEAD: lone-span moves clamp
at `-span.start` (`src/gui/tracks/FolderSummaryLane.cpp:187`), and selected-span moves
clamp at `selectedEarliest()` (`FolderSummaryLane.cpp:229-236`, used at `:449-452`),
which takes the minimum of every selected summary span's earliest clip
(`selectedSpansEarliest()`, `:196-209`) and every arranger-selected ordinary clip
(`selectedOrdinaryEarliest()`, `:212-224`). The command itself still refuses any
delta that would pass zero over all targets (`src/core/ControlCommandsFolderSpans.cpp:130-140`,
`:283-296`), and `track.folder_move` refuses past zero for non-selected folder moves
(`src/core/ControlCommandsArrangeTools.cpp:269`); `Clip::movePosition` clamps at 0
(`src/core/Clip.cpp:297`). The defect was the lane forwarding the raw drag delta; the
fix makes the lane clamp like the copy path (`FolderSummaryLane.cpp:439`).

## Round 3 regression (`tests/src/gui/FolderSummaryLaneTest.cpp:503-534`)

`aSelectedSpanDragClampsByAnEarlierOrdinarySelectedClip` creates an ordinary
arranger clip outside the folder at tick 192 (above zero), selects the folder's
later summary span (768..960) and that ordinary clip, then drives a real
press/move/release drag six bars left on `FolderSummaryLane` via `dragLaneSpan(1, -6)`.
The whole selection clamps by the ordinary clip at 192 (delta -192), so the summary
span lands at `{576,768}` and the ordinary clip at `{0,192}`; `m_b` is unchanged.
One `control.undo` restores both (`m_a` second span `{768,960}`, outside clip
`{192,384}`). The test also calls `saveLaneShot()` after the real drag.

## Commands and EXIT codes (logs in .../runs/new-p17-57.r3/logs)

- Green initial: `cmake --build build --target FolderSummaryLaneTest -j4`
  (build-1.log) EXIT=0; `./FolderSummaryLaneTest aSelectedSpanDragClampsByAnEarlierOrdinarySelectedClip`
  (test-new-green-1.log) EXIT=0.
- Product reversed (full product diff vs base `be86a89e2f`):
  `git diff be86a89e2f HEAD -- src/gui/tracks/FolderSummaryLane.cpp > logs/fix.patch`
  EXIT=0; `git apply -R logs/fix.patch` EXIT=0;
  `cmake --build build --target zene -j4` (build-red-zene.log) EXIT=0;
  `cmake --build build --target FolderSummaryLaneTest -j4` (build-red-test.log) EXIT=0;
  `./FolderSummaryLaneTest aSelectedSpanDragClampsByAnEarlierOrdinarySelectedClip`
  (test-new-red-1.log) EXIT=1: `folder summary: track.folder_span_move refused:
  'delta' moves the clips, and not before the song's start`, actual
  `{0,192},{768,960}` vs expected `{0,192},{576,768}` at
  `FolderSummaryLaneTest.cpp(522)`.
- Restore: `git apply logs/fix.patch` EXIT=0; committed the test
  (commit-test-1.log EXIT=0) and `git status --porcelain` was empty.
- Green restored: `cmake --build build --target zene -j4` (build-green-zene.log)
  EXIT=0; `cmake --build build --target FolderSummaryLaneTest -j4`
  (build-green-test.log) EXIT=0;
  `ZENE_PROOF_SCREENSHOT=.../gui-shots/lane-drag-ordinary-clamp.png
  ./FolderSummaryLaneTest aSelectedSpanDragClampsByAnEarlierOrdinarySelectedClip`
  (test-new-green-2.log) EXIT=0; `ctest -R FolderSummaryLaneTest
  --output-on-failure` (test-family-1.log) EXIT=0, 1/1 passed.
- Gates: `python3 .../feature_check.py <worktree>` (gate-1.log) EXIT=0, all 8 PASS.

## Screenshots (real lane drag slot, `saveLaneShot()` inside the new test)

- `.../runs/new-p17-57.r3/logs/gui-shots/lane-drag-ordinary-clamp.png`
  sha256 `271f96f13da277fae8e89eda0e041e9ebd161eaf5773c1422e59b7ef0963ed93` -
  lane grab after the QTest mouse drag; the selected second span is at 576..768
  (cyan ring), clamped via the earlier ordinary clip at 192.
- `.../runs/new-p17-57.r3/logs/gui-shots/lane-drag-ordinary-clamp-wide.png`
  sha256 `f4c43d95634273c8c1c04d461fab795b1d5d03910590d39b39acc98cc2626be3` -
  wide track-content grab from the same run.

## Self-check

- Regression fails reverted / passes restored: new test EXIT=1 with product diff
  reversed (test-new-red-1.log, refusal + mismatch at line 522), EXIT=0 restored
  (test-new-green-2.log); family ctest EXIT=0.
- Deterministic: fixed QTest mouse press/move/release positions on the real lane
  widget, no sleeps or wall-clock timing; test clip positions are explicit ticks.
- Complete at cause: lone, selected-span and selected-span-plus-ordinary-clip
  routes all clamp before invoking the command; the new test exercises the
  ordinary-clip branch of `selectedEarliest()` (spans earliest 768 vs ordinary 192).
- No collateral damage: product code unchanged from accepted round 2; no save
  format, command or gate change; direct command callers keep their refusal.
- Audio thread/undo: GUI-thread tick arithmetic and selection lookup only; one
  drag is one `track.folder_span_move`, verified by a single `control.undo`.

## Other findings

None.

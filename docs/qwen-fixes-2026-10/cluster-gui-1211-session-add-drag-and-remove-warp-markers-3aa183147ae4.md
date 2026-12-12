FIXED

# gui-1211-session-add-drag-and-remove-warp-markers-3aa183147ae4: Knife mode no longer bypasses enabled warp-marker editing

REAL bug, fixed at the cause. In `SampleClipView::mouseDoubleClickEvent` the Knife-mode guard returned before
the `m_warpEditing` branch, so with the arranger in Knife a double-click added and removed nothing even though
Warp markers > Edit warp markers was on. The fix handles enabled warp editing first and applies the Knife
guard only when warp editing is off. No other behaviour changes: with editing off the Knife guard still
suppresses the sample-picker path, and with editing on in Draw mode the gestures are exactly as before.

## Evidence (file:line, this branch after the fix)

| Claim | Evidence |
| --- | --- |
| Cause: the Knife guard ran before the warp-editing branch | Pre-fix `src/gui/clips/SampleClipView.cpp:546` (`if (knifeMode()) return;` ahead of `if (m_warpEditing)` at :548) |
| Fix: warp editing is handled first, Knife guard second | `src/gui/clips/SampleClipView.cpp:549-557` (m_warpEditing add/remove at :552-553, Knife return at :557) |
| Add/remove go through the registered commands (one undo step each) | `addWarpMarkerAt` -> `warp.add` (`src/gui/clips/SampleClipView.cpp:922`), `removeWarpMarkerAt` -> `warp.remove` (:933), both unchanged |
| Dragging a marker already won over Knife (press path checked first) | `mousePressEvent` calls `startWarpDrag` first (`src/gui/clips/SampleClipView.cpp:443`); `startWarpDrag` requires `m_warpEditing` and a guide under the pointer (:871-883) |
| Springboard: with no marker, a press on a selected clip is a clip move (the reported "drag moved the clip") | `ClipView::mousePressEvent` MoveSelection for a selected clip (`src/gui/clips/ClipView.cpp:729-732`); consequence of there being no marker to drag, not a separate defect |
| Sibling double-click guards unchanged (no warp editing there) | `src/gui/clips/MidiClipView.cpp:625`, `PatternClipView.cpp:83`, `AutomationClipView.cpp:222` all still return on Knife first |

## Regression test

`SampleClipWarpRefusalTest::warpEditingSurvivesKnifeModeForAddDragUndoAndRemove`
(`tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp`, slot added by this change) drives the real song editor:
select the clip, switch the arranger to Knife (`setEditModeKnife`), enable Warp markers > Edit warp markers
through the real context menu, then double-click the waveform (asserts exactly one marker at the click tick and
an amber line through the waveform), drag the marker (asserts `warpDragging`, one committed move, clip neither
moved nor split), `control.undo` (the Ctrl+Z path) restores the pre-drag map, double-click the marker removes
it, and with editing off a Knife double-click adds nothing. The type is switched back to Draw at the end and in
`init()`, so no tool state leaks into the next case.

## Commands and exit codes (copied from this session's logs)

| Command | Log | EXIT |
| --- | --- | --- |
| `git diff -- src/gui/clips/SampleClipView.cpp > logs/fix.patch` | (stdout) | 0 |
| `git apply -R logs/fix.patch` (product reverted for RED) | (stdout) | 0 |
| `cmake --build build --target SampleClipWarpRefusalTest -j4` (RED build) | `logs/build-13.log` | 0 |
| `./SampleClipWarpRefusalTest warpEditingSurvivesKnifeModeForAddDragUndoAndRemove` (RED: FAIL `Actual (m_clip->warpMarkers().size()): 0, Expected: 1` at `SampleClipWarpRefusalTest.cpp:304`) | `logs/test-12.log` | 1 |
| `git apply logs/fix.patch` (fix restored) | (stdout) | 0 |
| `cmake --build build --target SampleClipWarpRefusalTest SampleClipWarpEditTest zene -j4` | `logs/build-14.log` | 0 |
| `ZENE_WARP_KNIFE_SHOT=logs/shot-knife-warp-marker.png ./SampleClipWarpRefusalTest warpEditingSurvivesKnifeModeForAddDragUndoAndRemove` (GREEN; also captures the screenshot) | `logs/test-13.log` | 0 |
| `ctest -R SampleClipWarpRefusalTest --output-on-failure` (from `build/tests`) | `logs/test-14.log` | 0 |
| `ctest -R SampleClipWarpEditTest --output-on-failure` (from `build/tests`) | `logs/test-15.log` | 0 |
| `python3 .../feature_check.py <worktree>` (final run, gates-4) | `logs/gates-4.log` | 0 |

Earlier wrong-path background builds (`build-8.log`/`build-9.log`/`build-10.log`, "not a directory" / exit 127)
were discarded and superseded by the correct-path runs above; no claim rests on them. An earlier draft of this
test in `SampleClipWarpEditTest.cpp` tripped the 500-code-line file-length gate (`logs/gates-1.log`, EXIT=1);
the test was moved to `SampleClipWarpRefusalTest.cpp` and the gate then passed (`logs/gates-4.log`, EXIT=0).

Screenshot: `logs/shot-knife-warp-marker.png` (sha256 `2ec78c2cec1de1dc1ee68be8a49368374313261d1fac3a7e5ff120f7953c7aec`),
the clip view grabbed after the double-click under Knife with editing on; opened this session and checked: the
amber marker line stands through the waveform. The clip view is not a top-level window, so the grab fallback is
used (same reason as `ArticulationMapEditorTest`).

## Self-check

| ASK | Answer and evidence |
| --- | --- |
| The regression test FAILS with your product change reverted and PASSES with it (exit codes) | RED: product reverted with `git apply -R logs/fix.patch` (EXIT=0), rebuilt (`build-13.log` EXIT=0), `./SampleClipWarpRefusalTest warpEditingSurvivesKnifeModeForAddDragUndoAndRemove` EXIT=1 (`test-12.log`: actual markers 0, expected 1). GREEN: `git apply logs/fix.patch` (EXIT=0), rebuilt incl. `zene` (`build-14.log` EXIT=0), same command EXIT=0 (`test-13.log`: PASS, Totals 3 passed 0 failed). |
| The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses) | No sleeps, timers or threads in the new code. Pointer input is `QTest::mouseDClick/mousePress/mouseRelease` and a synthetic `QMouseEvent` move sent to the real view; positions derive from `warpOverlayFrame(0).pixelsPerTick` (no pixel guessing), snap is set to `WarpSnap::Off`, and assertions read the marker map via `warp.list`. The only timer is the pre-existing `triggerInSubmenu` helper's `QTimer::singleShot(0)` menu dismissal used by every warp GUI test. |
| The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent | Cause is the guard order in `mouseDoubleClickEvent` (`SampleClipView.cpp:549-557` after the fix). Siblings checked: press (`startWarpDrag` already first, :443), move (`dragWarpMarker`), release (`finishWarpDrag`), menu toggle (`setWarpEditing`), and the other clips' double-click Knife guards (Midi/Pattern/Automation, unchanged - they have no warp editing). Drag under Knife already worked once a marker exists; only add/remove were blocked. |
| No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it | No save-format, limit or command change; only the branch order in one handler moved. Editing off + Knife still returns before the picker (asserted in the test); editing off + Draw still reaches the unchanged picker path; editing on + Draw is the pre-existing path. Both warp families pass: `ctest -R SampleClipWarpRefusalTest` EXIT=0 (`test-14.log`) and `ctest -R SampleClipWarpEditTest` EXIT=0 (`test-15.log`); `zene` builds EXIT=0 (`build-14.log`). |
| If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it | Not applicable - verdict is FIXED (real bug reproduced RED above). The earlier cluster gui-1201 judged the same title FALSE-POSITIVE for the non-Knife path; this finding's Knife condition is what reproduced. |

Realtime/undo: no audio-thread code touched; the handler runs on the GUI thread and still sends exactly one
registered `warp.add` / `warp.move` / `warp.remove` per gesture (one honest undo step each, asserted via
`control.undo` in the test). No control commands added. No header changed.

## Other findings

- Lane build guard refuses manual `cmake` configure ("configuring is the parent's job"), so a brand-new test
  target could not be created in-lane; the regression therefore lives in the existing
  `SampleClipWarpRefusalTest` target. Registering a dedicated target is a parent-side follow-up, not needed
  for the fix.
- Pre-existing Knife semantics, unchanged here: a press/release on an *unselected* clip in Knife mode splits
  it (`ClipView.cpp` Split action) before any double-click event. The reported repro selects the clip first,
  where the press is a move-selection; suppressing Knife's core press behaviour while warp editing is on
  would be a separate design change and is not part of this fix.

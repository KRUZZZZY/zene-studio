FALSE-POSITIVE

# gui-1201-session-add-drag-and-remove-warp-markers-e7d694fc07a6: warp edit mode does add markers from waveform double-clicks

No product code changed. The reported gesture (menu toggle, then double-click the waveform) adds a marker on this branch
at every row of the clip, through the real context menu and through Qt's real window-level event routing. The sweep run
never showed that Edit warp markers was on when it double-clicked, and a drag that starts on empty waveform moves the clip by design.

## Code evidence (file:line, current branch)

| Claim | Evidence |
| --- | --- |
| The toggle and the gesture share one flag, set by the menu action | `src/gui/clips/SampleClipView.cpp:849` (`connect(editing, &QAction::toggled, this, &SampleClipView::setWarpEditing)`), `:785-791` (`setWarpEditing` sets `m_warpEditing`), `:847` (menu shows the current state). |
| A double-click with editing on adds, or removes when on a marker | `src/gui/clips/SampleClipView.cpp:548-553` (`mouseDoubleClickEvent`: `warpGuideAt` -> `removeWarpMarkerAt`, else `addWarpMarkerAt`). `:916-925` calls `warp.add`, and a refusal is now reported by `reportWarpRefusal` (`:776-781`, cluster `...-005dcb217181`). |
| "The drag moved the clip" is the designed fall-through when no marker is under the pointer | `src/gui/clips/SampleClipView.cpp:443` (`startWarpDrag` first) and `:867-870` (returns false when `warpGuideAt` finds no marker), then `ClipView::mousePressEvent` at `:501`. With zero markers there is nothing to drag, so the clip moves. That is a consequence of the double-click not having added, not a separate defect. |
| Nothing recreates the view between the toggle and the gesture | A clip's view is created only from `TrackView::createClipView` (`src/gui/tracks/TrackView.cpp:175,196,627`), driven by `Track::clipAdded` and the constructor. `m_warpEditing` (`include/SampleClipView.h:103`) is only written at `:787`. |
| No overlay swallows the press | `ArrangerRangeOverlay` is `WA_TransparentForMouseEvents` unless a range, smart or audition tool is active (`src/gui/ArrangerOverlays.cpp:80`); the sweep's active tool was Draw. |

## What the sweep run actually shows (`.../ux-sweep/session/runs/m0-train-58/chunk-07`)

- `events.jsonl`, items 69-73: right-click (611,419), move to "Warp markers" (699,614), click (976,613), `dclick 610 422`, then `state warp.list` and `drag 610 422 640 422`.
- Nothing in that run reads the editing flag or the menu's checked state back. `shot-65.png` is taken with the menu already closed, and `shot-66.png` (after the double-click) shows no amber line and no refusal message.
- The first `warp.list` call failed with `args: missing required property 'clip'` (item 73). The `marker_count: 0` that the finding cites came from the later call (item 74), after the drag.
- `shot-67.png` has the clip at 1.2.1, one beat right of where it was in `shot-64/65/66`. That is the 30 px drag snapped to a beat, a plain clip move.
- The sweep's `dclick` is `mouseMove` then two back-to-back `mousePress` calls over VNC (`ux-sweep/gui.py:719-723`), with no check that the application received a double-click event.

I could not replay that VNC input here. What I could do is drive the same gesture with the product's own event path.

## Reproduction attempts (this session, scratch test, not kept)

Scratch method added to `tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp` (diff saved as `logs/scratch-experiment.diff`, then reverted with `git restore`). It runs in the real song editor, with a sample clip 299 px wide and 31 px high:

1. Toggle on **Warp markers > Edit warp markers** through the real context menu (`triggerInSubmenu`), and assert `warpEditing()`.
2. For **every** row `y = 0..30` at the click x (tick 100): check `window->childAt(...) == the SampleClipView`, double-click, read `warpMarkers().size()`, then clear the map.

| Run | Log | Result |
| --- | --- | --- |
| (a) `QTest::mouseDClick(m_view, ...)` (events sent to the view) | `logs/test-2.log` (`ctest -R SampleClipWarpRefusalTest -V`, EXIT=0) | 31 of 31 rows: `hit==view true`, `markers 1`. `Totals: 4 passed, 0 failed`. |
| (b) `QTest::mouseDClick(window->windowHandle(), ...)` at the view's window position, which is Qt's real press / release / double-click routing | `logs/test-5.log` (`./SampleClipWarpRefusalTest scratchRows`, EXIT=0) | 31 of 31 rows: `hit==view true`, `markers 1`. `Totals: 3 passed, 0 failed`. |

So the toggle-to-gesture handoff works at every row of a default-height clip, through the real menu action and the real routing. A drag with editing on and no marker under the pointer moves the clip, which is the designed behaviour. A drag on a marker is covered by the existing `SampleClipWarpEditTest`.

Not verified: the VNC double-click timing of the sweep's driver. If a double-click event was not delivered there, the first and second presses would be two ordinary clip presses and no marker would be added, which matches what was observed. I did not reproduce that.

## Commands and exit codes

| Command | EXIT |
| --- | --- |
| `cmake --build build --target SampleClipWarpRefusalTest -j4 > logs/build-1.log 2>&1` (scratch method added) | 0 |
| `ctest -R SampleClipWarpRefusalTest --output-on-failure > logs/test-1.log 2>&1` | 0 |
| `ctest -R SampleClipWarpRefusalTest -V > logs/test-2.log 2>&1` (run (a)) | 0 |
| `cmake --build ... > logs/build-2.log` (window routing), `ctest -V > logs/test-3.log` | 0, **8** (SIGSEGV in `ClipView::mousePressEvent` -> `TextFloat::setTitle`, see Other findings) |
| `cmake --build ... > logs/build-3.log`, `ctest -V > logs/test-4.log` (all slots) | 0, **8** (same crash) |
| `./SampleClipWarpRefusalTest scratchRows > logs/test-5.log 2>&1` (run (b)) | 0 |
| `git restore tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp` | 0; `git status --short` empty |

## Self-check

Read-first gates for a not-real verdict: this report cites code at `file:line`, and the observed symptom was run under the finding's own conditions (real menu toggle, real editor, default track height, every row). The one condition I could not reproduce is the VNC driver's input timing.

| ASK | Answer and evidence |
| --- | --- |
| Regression test fails without the fix and passes with it | Not applicable: FALSE-POSITIVE, no product change. The existing `SampleClipWarpEditTest::aDoubleClickAddsAMarkerAndOneOnAMarkerRemovesIt` and `SampleClipWarpRefusalTest` already cover the gesture. |
| The test is deterministic | Not applicable: no test was added. The scratch runs used no sleeps or timers beyond the existing menu helper. |
| The fix is at the cause and complete | Not applicable: no fix. The siblings (press, move, release, double-click, menu toggle) were read at the lines in the evidence table. |
| No collateral damage | Not applicable: no product, save-format or limit change. |
| FALSE-POSITIVE: code or contract | `src/gui/clips/SampleClipView.cpp:548-553, 785-791, 849, 867-870`; the run evidence is in "Reproduction attempts" (`logs/test-2.log`, `logs/test-5.log`). |
| A GUI entry point changed, so a harness run and screenshot are needed | No `src/gui` file changed (`git status --short` is empty); the proof manifest holds a `code-reference` only. |

## Other findings

- `tests/src/gui/Warp/SampleClipWarpRefusalTest.cpp` `closeFloats()` deletes every top-level `TextFloat`, including the one `ClipView` keeps for itself. A later press that arrives through real window routing then crashes (`ClipView::mousePressEvent` -> `TextFloat::setTitle`, SIGSEGV, `logs/test-3.log` and `logs/test-4.log`). The current tests dispatch to the view directly and do not hit it. Not fixed here.
- The sweep's `warp.list` call without a `clip` argument (item 73) is a sweep-driver mistake, not a product defect.

Delegation: none. The work was reading a handful of functions and one scratch build and run, which was smaller than writing the requests; the build and ctest runs were done directly because they were two short invocations.

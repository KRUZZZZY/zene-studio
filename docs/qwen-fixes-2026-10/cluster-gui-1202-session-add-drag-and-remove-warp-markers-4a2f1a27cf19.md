FALSE-POSITIVE

# gui-1202-session-add-drag-and-remove-warp-markers-4a2f1a27cf19: the double-click adds AND paints a warp marker on this branch

No product code changed, and no test changed. On this branch the documented gesture - the clip's own
`Warp markers > Edit warp markers`, then a double-click on the waveform - adds the marker to `warp.list` **and** draws
the amber line, in the sweep's own fixture and at the sweep's own row of the clip. Driven through the real
`SampleClipView`, the marker lands in the map and 26 of the clip's 31 pixel rows carry the guide at the click column
(`logs/test-3-scratch.log`). The sweep run's own records cannot show a missing marker - it never read the map - and they
do show no refusal message, which is what an executed `warp.add` that was refused would have produced. The finding's
stated root cause (a silent return at the `EditLocks` guard) is excluded: nothing was locked in that session.

## Code evidence (file:line, current branch)

| Claim | Evidence |
| --- | --- |
| The menu toggle is the flag the gesture reads | `src/gui/clips/SampleClipView.cpp:849` (`connect(editing, &QAction::toggled, this, &SampleClipView::setWarpEditing)`), `:785-791` (`setWarpEditing` writes `m_warpEditing`), `:845-848` (the menu shows the state it is built from). |
| A double-click in warp-edit mode adds, or removes when a guide is under the pointer | `src/gui/clips/SampleClipView.cpp:544-554`: `:551` `warpGuideAt(...) >= 0 ? removeWarpMarkerAt(...)`, `:552` `addWarpMarkerAt(me->pos().x())`. |
| The add sends one `warp.add` and reports a refusal in the app's own words | `src/gui/clips/SampleClipView.cpp:916-925` (the guard `:918`, the mapping `:920-921`, the invoke `:922-923`, `reportWarpRefusal` `:924`), `:776-781` (status bar + `TextFloat`), `:927-935` (the remove sibling, guard at `:931`). |
| **An added marker repaints the clip, so the amber line cannot stay off screen** | `src/core/SampleClip.cpp:705-719` (`setWarpMarkers`: `publishWarp`, `setModified`, **`emit sampleChanged()` at `:717`**) -> `src/gui/clips/SampleClipView.cpp:87` (`connect(m_clip, SIGNAL(sampleChanged()), this, SLOT(updateSample()))`) -> `:96-109` (`updateSample` calls `update()` at `:98`) -> `src/gui/clips/ClipView.cpp:233-240` (`ClipView::update()` sets `m_needsUpdate = true` at `:239`) -> the next paint redraws the cached pixmap and draws the guide at `src/gui/clips/SampleClipView.cpp:679` (`paintWarpGuides(p, shownWarpGuides(), frame, QColor(0xff, 0xb0, 0x00), m_warpDrag)`). |
| The cache needs *no* second invalidation from the gesture | `ClipView::update()` is the invalidation (`src/gui/clips/ClipView.cpp:233-240`), so `sampleChanged` is enough; the probe below settles the cache to "current, no marker" before the gesture and the line still appears. |
| The finding's root cause is not reachable in that session | `src/core/EditLocks.cpp:180-184`: `locks(clip)` is false unless the clip or its track is in the lock sets; the run's events contain no `clip.set_locked`/`track.set_locked` (one "lock" string in 244 events, inside the agent's final summary). |
| A refused `warp.add` would have been visible for 6-8 s | `src/gui/clips/SampleClipView.cpp:776-781`: `statusBar()->showMessage(result.errorMessage, 8000)` and `TextFloat::displayMessage(..., 6000)`. |

## What the sweep run actually shows

Run `.../ux-sweep/session/runs/m0-train-60/chunk-07`, use id `b-warp-markers-on-clip` (`results.jsonl`):

- `events.jsonl` item 169: `gui.py import .../audio/stereo-loop.wav` -> `clip-26`, `trk-25`, `length: 224`.
- Items 171-177: `click 615 420 right`, `move 711 614` (hover the `Warp markers` submenu), `click 974 615` (its first
  row), `click 994 519`. Items 179-183 repeat the menu pass 30 px lower: `click 613 420 right`, `move 702 644`,
  `click 978 644`. Nothing in the run reads the toggle's state back; the menu opened at item 189 shows
  `Edit warp markers` checked, which is the only evidence the gesture could have run.
- Item 185: `$G dclick 605 419; $G shot shot-88.png` - the gesture, then a screenshot 0.3 s later.
- Item 187: `$G state warp.list; $G log` -> `{"error": {"kind": "invalid_args", "message": "args: missing required property 'clip'"}, "ok": false}`. **That is the only read of the map in the run**, so the run has no evidence that a marker was or was not added.
- `shot-88.png` (after the gesture) and `shot-92.png`/`shot-94.png` (a minute later, after other interactions): measured over the clip's rows (`x` 480-700, `y` 400-425) there is no amber pixel at all, the clip is still the selected blue, and there is no `TextFloat` and no refusal on the status bar (it carries the standing "No sound output: Dummy ..." line). A run in which `addWarpMarkerAt` had executed would show one of the two: a line, or the refusal.
- The driver's `dclick` is `mouseMove` then two `vncdotool` `mousePress` calls (`ux-sweep/gui.py:769-773`), and `vncdotool`'s `mousePress` is `mouseDown` + `mouseUp` (measured from the installed package this session). Nothing in the run confirms that the application received a `MouseButtonDblClick`; two plain presses on an already-selected clip are a move gesture and change nothing (`src/gui/clips/ClipView.cpp:705-708`, `:1140` `updateCursor`), which is exactly `shot-88.png`.

So the observation "no marker" is explained by the gesture never reaching `addWarpMarkerAt`, and the run cannot support
"a marker was added and not shown": the one map read failed, and no refusal was shown.

## Reproduction this session (positive control, not committed)

The VNC-driven GUI harness cannot run on this box: `Xvnc` dies in `GlxExtensionInit` (segfault) before the app starts,
so `gui.py start` fails (`logs/gui-1-start.log`, EXIT=1; the server's own output is the "Fatal server error: Caught
signal 11 ... GlxExtensionInit" trace). Instead I drove the real `SampleClipView` inside `SampleClipWarpEditTest`, with
the sweep's fixture, the sweep's import command and the sweep's row of the clip:

1. `clip.import_file` on `.../m0-train-60/fixtures/audio/stereo-loop.wav` (the sweep's own file),
2. `Warp markers > Edit warp markers` through the clip's real context menu (`triggerInSubmenu`),
3. the clip selected (`setSelected(true)`, as in the run), the clip's cached pixmap settled to "current, no marker",
4. the window system's real sequence sent to the view: press, release, then the double-click press and its release.

`logs/test-3-scratch.log`:

```
QINFO  : SampleClipWarpEditTest::scratchImportedLoopDoubleClick() SCRATCH clip 150 x 31 px 0.666667 px/tick
QINFO  : SampleClipWarpEditTest::scratchImportedLoopDoubleClick() SCRATCH at 75 27 markers 1 amber rows 26 of 31
PASS   : SampleClipWarpEditTest::scratchImportedLoopDoubleClick()
```

That is both halves of the finding's expectation: the marker is in the map (`markers 1`) and the clip paints it
(`amber rows 26 of 31`). Two earlier probes also passed with no product change: driving the same gesture on the
test's own burst clip (`logs/test-1-red.log`), and the same with the clip already selected and the cache settled
(`logs/test-2-red.log`) - both green, which is why this is not a fix but a not-real verdict. The scratch diff is kept at
`logs/scratch-experiment.diff` and was reverted (`git restore`), so the branch carries no test change.
`logs/test-5-clean-verbose.log` is the committed suite on the restored tree: `Totals: 12 passed, 0 failed`.

No product screenshot exists for this job and none is required for a not-real verdict: the proof manifest asks for one
for a change under `src/gui`, and no file under `src/gui` changed. The screenshots that exist are the sweep's own
(`shot-88.png` and later, cited above).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-add-drag-and-remove-warp-markers-4a2f1a27cf19.r1/logs`.

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target SampleClipWarpEditTest -j4` (with the first paint probe) | 0 | `build-1.log` |
| `ctest -R '^SampleClipWarpEditTest$' --output-on-failure` (probe 1, gesture without a settled cache) | 0 | `test-1-red.log` |
| `cmake --build build --target SampleClipWarpEditTest -j4` (probe 2, selected clip + settled cache) | 0 | `build-2.log` |
| `ctest -R '^SampleClipWarpEditTest$' --output-on-failure` (probe 2) | 0 | `test-2-red.log` |
| `cmake --build build --target SampleClipWarpEditTest -j4` (scratch control on the sweep's fixture) | 0 | `build-3-scratch.log` |
| `./SampleClipWarpEditTest scratchImportedLoopDoubleClick` | 0 | `test-3-scratch.log` |
| `git diff tests/src/gui/Warp/SampleClipWarpEditTest.cpp > .../scratch-experiment.diff` | 0 | `scratch-experiment.diff` (103 lines) |
| `git restore tests/src/gui/Warp/SampleClipWarpEditTest.cpp` | 0 | `git status --short` empty afterwards |
| `cmake --build build --target SampleClipWarpEditTest -j4` (restored tree) | 0 | `build-4-clean.log` |
| `./SampleClipWarpEditTest -v1` (restored tree, all slots) | 0 | `test-5-clean-verbose.log` (`Totals: 12 passed, 0 failed, 0 skipped`) |
| `cmake --build build --target SampleClipWarpRefusalTest -j4` | 0 | `build-5-refusal.log` |
| `ctest -R '^SampleClipWarp(Edit\|Refusal)Test$' --output-on-failure` (the area's family) | 0 | `test-6-family.log` (2/2 passed) |
| `ctest -R 'SampleClipWarp' --output-on-failure` (over-broad filter: five warp targets are not built in this tree, they are reported "Not Run") | 8 | `test-4-clean.log` - my filter, not a failing test |
| `gui.py start build/zene --size 1600x1000 --fixtures .../m0-train-60/fixtures` (the VNC harness) | 1 | `gui-1-start.log` (`Xvnc` segfaults in `GlxExtensionInit`; the app exits `-6` before its socket) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8 gates) | `feature-check.log` |
| `python3 .../qwen/submit_check.py <worktree> gui-1202-...` (first run, report uncommitted: its two FAILs are "nothing committed since the base" and "working tree clean", both cleared by committing this report) | 1 | `submit-check.log` |
| the same `submit_check.py` on the committed tree | 0 | `submit-check-final.log` |

## Self-check

The five ASK items of `submit_check.py` (`logs/submit-check.log`), each with the evidence it asks for.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There is no
product change and no regression test: the verdict is FALSE-POSITIVE, so there is nothing to revert. What I ran instead
is the inverse check, and it is the evidence for the verdict: the probe that drives the same gesture adds AND paints the
marker with **no** product change at all - `logs/test-2-red.log` and `logs/test-1-red.log` are both `EXIT=0`, so the
test that would have been the regression test is green before any fix would exist. The committed suite on the restored
tree is green too: `logs/test-5-clean-verbose.log` (`Totals: 12 passed, 0 failed, 0 skipped`, `EXIT=0`) and
`logs/test-6-family.log` (`2/2 passed`, `EXIT=0`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
The probe's seam is the event itself: `QCoreApplication::sendEvent` delivers a hand-built `QMouseEvent` to the
`SampleClipView`, so the order `press -> release -> [paint] -> double-click press -> release` is held by the call order,
not by time; the paint is forced by `QWidget::render` (`widgetImage`), which runs `paintEvent` synchronously. No
`QTest::qWait`, no `QTimer`, no sleep, no second thread.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent."** Nothing in the product changed. The siblings of the two handlers were checked for the same question and
all repaint through the one signal: the drag (`src/gui/clips/SampleClipView.cpp:865-874`, `:879-898`, `:900-915`), the
menu toggle (`:785-791`), the agent surface (`warp.add` / `warp.set` / `warp.remove` -> `SampleClip::setWarpMarkers`
`src/core/SampleClip.cpp:705-719` and `clearWarpMarkers` `:722-728` -> `emit sampleChanged()`), and undo/redo (the
journal checkpoint restores the same clip state, which republishes and emits). No sibling of the gesture can leave a
stale clip.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
hit other callers that legitimately exceed it."** No product file, test file or data file changed: `git status --short`
is empty once this report is committed, and the only path in the commit is
`docs/qwen-fixes-2026-10/cluster-gui-1202-session-add-drag-and-remove-warp-markers-4a2f1a27cf19.md`. Nothing can load
differently.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
The code-evidence table above is this answer; the two load-bearing lines are `src/core/SampleClip.cpp:717`
(`emit sampleChanged()` after every warp-map write) and `src/gui/clips/SampleClipView.cpp:87` (the view connects
`sampleChanged` to `updateSample`, which calls `update()` at `:98` and so invalidates the cached pixmap through
`src/gui/clips/ClipView.cpp:233-241`).

## Other findings

- `SampleClipView::addWarpMarkerAt` (`src/gui/clips/SampleClipView.cpp:918`) and `removeWarpMarkerAt` (`:931`) return
  silently for a locked clip, while a drag in the same mode (`startWarpDrag`, `:865-874`, guard `:867`) falls through to
  `ClipView::mousePressEvent` -> `pressLocked`, which shows the padlock hint. So a locked clip's double-click in
  warp-edit mode currently gives no hint at all. Not this bug: nothing was locked in the sweep.
- A warp map write from the agent surface (`warp.add` / `warp.set` / `warp.remove`) repaints the clip only through
  `sampleChanged` -> `updateSample` (`src/gui/clips/SampleClipView.cpp:87`); undo/redo of a `warp.move` reaches the same
  signal, so it repaints too. Worth knowing for anyone reading the finding's "silently dropped the request" theory.

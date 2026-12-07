FIXED

# cluster gui-1129-session-tempo-lane-d-trn4-34b5e30a245f

Tempo lane stays stale until an unrelated repaint (`src/gui/ArrangerRulerLanes.cpp`, finding line 142: the constructor is there, now 139-144 with the fix).

## Verdict: REAL

The tempo lane draws the song's tempo **when it is painted**, and nothing repainted it when the tempo changed:

- `src/gui/ArrangerRulerTempo.cpp:69-73` - `paintTempo` reads `Engine::getSong()->getTempo()` at paint time, so a paint shows the current tempo and a stale lane is a *missing repaint*, not stale drawn state.
- `src/gui/ArrangerRulerLanes.cpp:139-141` (before this change) - the constructor connected the lanes to `ProjectMarkers::changed`, `SongEditor::pixelsPerBarChanged` and `editor->horizontalScroll()` only. There was no connection for the song tempo.
- The song's one emitter of that signal: `src/core/Song.cpp:410` `emit tempoChanged( tempo );` in `Song::setTempo()`.
- No connection to `Song::tempoChanged` existed anywhere under `src/gui` on this branch (searched the whole tree: the only GUI receiver of a tempo change was `TimeLineWidget`'s `timeSignatureChanged` connection, not the tempo).
- The reason an *unrelated* repaint made the value appear: `src/gui/ArrangerRulerLanes.cpp:210-215` `eventFilter` (installed on the bar ruler, `ArrangerRulerLanes.cpp:138`) forwards the ruler's `QEvent::Paint` to `ArrangerRulerLanes::update()`. The ruler does not follow the tempo (`src/gui/editors/TimeLineWidget.cpp:112-113` connects `timeSignatureChanged` only), so nothing in that chain fired.
- `src/core/Song.cpp` emits from the model's slot on the control/GUI thread, so `QWidget::update()` on the receiver stays on the GUI thread. Nothing is added to an audio path.

## The change

`src/gui/ArrangerRulerLanes.cpp` (one connection, at the cause):

```cpp
connect(Engine::getSong(), &Song::tempoChanged, this, qOverload<>(&QWidget::update));
```

Siblings checked, so nothing else is left stale by this fix:

| what else changes what the lane draws | how it repaints |
|---|---|
| markers | `ProjectMarkers::changed` -> lanes `update()` (`ArrangerRulerLanes.cpp:139`) |
| zoom / scroll | `pixelsPerBarChanged`, `horizontalScroll` -> `update()` (`:140-141`) |
| chord track | 250 ms revision poll -> `followChordTrack()` -> `update()`/`relayout()` (`ArrangerRulerLanes.cpp:145-147`, `:168-173`) |
| time signature (the curve's ticks-per-bar mapping) | covered today by the ruler: `TimeLineWidget.cpp:112-113` repaints the ruler, and the lanes' `eventFilter` forwards that paint to `update()` - left as it is; adding a second path is outside this bug |
| tempo map events (`transport.tempo_map_*`) | not reported by this finding and there is no tempo-map change signal on the branch; see `## Other findings` |

## Regression test

`tests/src/gui/ArrangerTimelineTest.cpp` (`PaintCounter`, `deliverQueuedRepaints`, slot `aTempoChangeRepaintsTheTempoLane`) and its definition in `tests/src/gui/ArrangerTimelineTestParts1.h`. It counts the paint events of the lanes widget and delivers **only** the repaint requests queued for that widget and its window (`QCoreApplication::sendPostedEvents(w, QEvent::UpdateRequest)`): no timer and no other event-loop turn runs, so no sleep, no wall clock and no race decides the result, and the chord lane's poll (the one other thing that asks the lanes to repaint) is drained before the measurement. Two `transport.set_tempo` steps (120, then 144) are driven through the real command registry, and the test fails when nothing queued a repaint after 144.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal: the transport tempo changes while the lane is visible and no tempo map is active | `aTempoChangeRepaintsTheTempoLane` (the "no tempo map" text is the branch this run draws) | PASS with the fix, FAIL without it |
| failure: no repaint is queued | the same test, product change reverted (`proof-4b.log`, `RUN_WITHOUT_FIX_EXIT=1`) | FAIL as expected |
| exhaustion / limits | none added: one `connect`, no limit, no quota, no new command | n/a |
| reconfiguration: the lane hidden, or a tempo map later active | hidden lanes are covered by `theRulerHasALaneEachUnderTheBarRuler`; the test asserts the tempo lane is drawn before it measures, so a hidden lane fails loudly instead of passing empty | unchanged |
| audio thread | no render/process code touched; one GUI-thread connection whose slot is `QWidget::update()`; `Song::setTempo()` (control thread, `Song.cpp:378-411`) is the only emitter; no allocation, free, lock, wait or log added on any audio path | unchanged |
| supported platforms | member-pointer `connect` + `qOverload` (C++14, already used in this file), `QCoreApplication::sendPostedEvents` and `QEvent::UpdateRequest` exist in Qt 5.15 and Qt 6; no Qt-6-only API, no new file, so no CMake/MSVC work | unchanged |

## Commands and EXIT codes (as seen this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-tempo-lane-d-trn4-34b5e30a245f.r1/logs`.

1. Repro in the real binary before the fix: `python3 <logs>/drive_tempo_lane.py <worktree>/build/zene <logs>/repro-before-fix` -> `EXIT=0` (`gui-repro-1.log`): `tempo now: 140`, `set_tempo 144 -> {'tempo': 144}`, `tempo now: 144`, and the crop shows the lane reading `144 BPM (no tempo map)`.
   Limit stated plainly: `window.screenshot` renders through `QWidget::grab()`, which paints unconditionally, so a screenshot cannot show the *absent* repaint - it shows the state after the command. The paint-level regression test is the instrument that separates the two; it fails on the unfixed binary and passes with the fix.
2. RED build: `cmake --build build --target ArrangerTimelineTest -j4` -> `EXIT=0` (`build-red-1.log`).
3. RED run, from `build/tests`: `./ArrangerTimelineTest aTempoChangeRepaintsTheTempoLane` -> `EXIT=1` (`test-red-1.log`):
   `FAIL!  : ArrangerTimelineTest::aTempoChangeRepaintsTheTempoLane() 'painted.count() > 0' returned FALSE. (the tempo lane was not repainted when the song tempo changed to 144: nothing queued a repaint for it)`
4. GREEN build: `cmake --build build --target ArrangerTimelineTest zene -j4` -> `EXIT=0` (`build-green-1.log`).
5. GREEN run: `./ArrangerTimelineTest aTempoChangeRepaintsTheTempoLane` -> `EXIT=0` (`test-green-1.log`, `Totals: 3 passed, 0 failed`).
6. Family: from `build/tests`, `ctest -R ArrangerTimelineTest --output-on-failure` -> `EXIT=0` (`test-family-green-1.log`, `1/1 Test #522: ArrangerTimelineTest ... Passed 4.22 sec`).
7. Step 4b (`proof-4b.log`): `git diff -- src/gui/ArrangerRulerLanes.cpp > <logs>/fix.patch` -> `DIFF_EXIT=0`; `git apply -R <logs>/fix.patch` -> `REVERT_EXIT=0`; `cmake --build build --target ArrangerTimelineTest -j4` -> `BUILD_WITHOUT_FIX_EXIT=0`; `./ArrangerTimelineTest aTempoChangeRepaintsTheTempoLane` -> `RUN_WITHOUT_FIX_EXIT=1` (`Totals: 2 passed, 1 failed`); `git apply <logs>/fix.patch` -> `REAPPLY_EXIT=0`; rebuild -> `BUILD_WITH_FIX_EXIT=0`; run -> `RUN_WITH_FIX_EXIT=0` (`Totals: 3 passed, 0 failed`).
8. GUI harness after the fix: `cmake --build build --target zene -j4` -> `BUILD_ZENE_EXIT=0` (`build-gui-1.log`); `python3 <logs>/drive_tempo_lane.py <worktree>/build/zene <logs>/gui-after-fix` -> `GUI_DRIVE_EXIT=0`, `sha256sum` -> `SHA_EXIT=0` (`gui-after-fix.log`). The driven interaction is `transport.set_tempo {bpm: 144}` over the control socket after `control.ping` until `engine_ready`; the resulting state is `gui-after-fix-after.png` (`2930d0d5990740b1157596a597edbfb0f00e6a78338ccf4f3e8f224d8eeffb3b`, 1600x1000) and its lane crop `gui-after-fix-top-after.png` (`a47a8c743363cb20bd5a63f4bc8164ddeefeace9cb2d9ce71a8b9b39b09fd0c5`): transport `144`, tempo lane `144 BPM (no tempo map)`.
9. Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `FEATURE_CHECK_EXIT=0` (`feature-check-1.log`, before the registration line: 3 changed files; and `feature-check-2.log`, the final tree: 5 changed files, base 34b5e30a2): both `RESULT: PASS`, all 8 rows PASS, complexity and file-length "no new item in your files".

## Registration

- `src/gui/ArrangerRulerLanes.cpp` is a fork file and already listed in `tests/fork-sources.txt` (line 2353 of that file's entries) - no new entry needed, no header changed.
- `tests/src/gui/ArrangerTimelineTest.cpp` is an inherited file and already listed in `tests/upstream-modifications.txt`; this change appends one reason line for this cluster in the same commit.

## Realtime, undo and commands

No audio-thread code touched; the new connection's slot is `QWidget::update()` on the GUI thread. No undo step is added or merged (the test drives the existing `transport.set_tempo`, one honest step as before). No control command was added, so `ControlCommandsSnapshot` is unchanged.

## Self-check

`submit_check.py` (log `submit-check-1.log`, `SUBMIT_CHECK_EXIT=0`) asked five questions; each is answered here with its evidence.

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
`proof-4b.log`, all exit codes read from the log: `git diff -- src/gui/ArrangerRulerLanes.cpp > <logs>/fix.patch` -> `DIFF_EXIT=0`; `git apply -R <logs>/fix.patch` -> `REVERT_EXIT=0`; `cmake --build build --target ArrangerTimelineTest -j4` -> `BUILD_WITHOUT_FIX_EXIT=0`; `./ArrangerTimelineTest aTempoChangeRepaintsTheTempoLane` -> `RUN_WITHOUT_FIX_EXIT=1` with `FAIL!: ... 'painted.count() > 0' returned FALSE`; `git apply <logs>/fix.patch` -> `REAPPLY_EXIT=0`; rebuild -> `BUILD_WITH_FIX_EXIT=0`; the same run -> `RUN_WITH_FIX_EXIT=0` (`PASS: ArrangerTimelineTest::aTempoChangeRepaintsTheTempoLane()`). The same pair also exists as separate logs: `test-red-1.log` (`EXIT=1`) and `test-green-1.log` (`EXIT=0`).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
The seam is `deliverQueuedRepaints` (`tests/src/gui/ArrangerTimelineTest.cpp:172-176`): it delivers *only* the `QEvent::UpdateRequest` events queued for the lanes widget and for its window (`QCoreApplication::sendPostedEvents`), so no timer fires and no event-loop turn runs during the measurement; the queued work of the one other asker (the chord lane's 250 ms revision poll, `ArrangerRulerLanes.cpp:145-147` / `:168-173`) is drained before the count is reset. `PaintCounter` (`tests/src/gui/ArrangerTimelineTest.cpp:150-166`) counts the paint events the widget receives. The test (`tests/src/gui/ArrangerTimelineTestParts1.h:258-277`) contains no `QTRY_*`, no `QTest::qWait`, no `sleep` and no timeout: two injected tempo values (120, then 144) go through the real `transport.set_tempo`, and the assertion is that the second one queued a repaint. It failed on the unfixed binary in both runs this session (`test-red-1.log` and `RUN_WITHOUT_FIX_EXIT=1` in `proof-4b.log`).

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
The cause is the missing connection, and the fix adds it where the other view connections live (`ArrangerRulerLanes.cpp:139-144`). Siblings and callers checked: markers (`:139`), zoom/scroll (`:140-141`), chord track poll (`:145-147`, `:168-173`) - unchanged, still the only other repaint askers; the bar ruler's paint forwarding (`:138`, `:210-215`) stays, which is what covers a time-signature change today (`src/gui/editors/TimeLineWidget.cpp:112-113` repaints the ruler on `timeSignatureChanged`, and the filter forwards it); `Song::tempoChanged` has exactly one emitter, `src/core/Song.cpp:410` in `Song::setTempo()` (`:378-411`), so the new slot only ever runs on the control/GUI thread; the lanes widget is created after the engine's `Song` exists (`src/gui/ArrangerOverlays.cpp:274`) and `Song::clearProject()` keeps the `Song` object ("The Song object survives project replacement", `src/core/Song.cpp:1774`), so a project replacement, load or undo does not leave the connection dangling.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
The change is one `connect` plus a test: no saved field, no project-format byte, no command, no limit, no quota, no validation. Nothing in the load path is touched (`git diff` of the commit: `src/gui/ArrangerRulerLanes.cpp`, the two test files, the registration list and this report). No control command was added, so the `ControlCommandsSnapshot` canary does not move.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable: the verdict is FIXED. The evidence for REAL is above (`ArrangerRulerLanes.cpp:139-141` before the change, `ArrangerRulerTempo.cpp:69-73`, `Song.cpp:410`) and the RED run (`RUN_WITHOUT_FIX_EXIT=1`) shows the defect on this branch.

## Other findings (not fixed here)

- The tempo map has no change signal at all: `transport.tempo_map_add/remove/clear/set_active` mutate `TempoMapPublisher` (`include/TempoMap.h`) without notifying the GUI (`src/core/ControlCommandsTransportMap.cpp` has no repaint/refresh call), so the tempo lane and the tempo-map panel behind it can be stale after a socket edit of an *active* map. This is a different defect from the reported one (it needs a model signal that does not exist on this branch) and was left alone.

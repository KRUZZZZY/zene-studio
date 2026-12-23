FIXED

# Cluster new-p8-220: a queued launch hid the clip that was still playing

new-p8-220: FIXED

## Decision (REAL)

REAL on this branch's base (`f52c148cb`). `SessionScheduler::publishColumns()` packed one
`(phase, scene)` word per column and let a `LaunchPending` slot overwrite a `Playing` one ("the
pending one is what the grid must show"). A column with a clip sounding and another launch
queued behind it therefore published only the queued cell:

- `SessionSceneFollow.cpp:325-344` (base) packed the pending launch as the column reading, so
  `columnState()` returned `{phase=LaunchPending, scene=queued}` instead of the sounding clip.
- `SessionGridView::paintCell` (base `:440-446`) read that one scene, so the audible cell was not
  checked/playing; `stopColumn` (base `:527-532`) sent `session.stop_slot` only for the queued
  scene, leaving the sounding clip playing.
- The new regression tests fail on that base with `state.phase = 1` (`LaunchPending`) instead of
  `SlotPhase::Playing` (`tests/src/core/SessionSceneFollowTest.cpp:128`), and
  `queuedScene(0) = -1` instead of `1` (`tests/src/gui/SessionGridViewTest.cpp:919,970`; logs
  `test-09-red.log`).

## Fix at the cause

- `include/SessionScheduler.h:376-389`: `ColumnState` gains `queuedScene` (-1 when none);
  `phase`/`scene` describe the clip sounding on the column (`Playing` or `StopPending`), else the
  pending launch. `m_columnStates` (`:577-581`) is now `std::atomic<std::uint64_t>`.
- `src/core/SessionSceneFollow.cpp:322-375`: `filePackedSlot()` sorts slots into `sounding` and
  `pending`; `publishColumns()` stores both words in ONE relaxed 64-bit store per column (low =
  sounding word, else pending; high = pending behind a sounding clip); `columnState()` decodes
  both. Audio-thread work is two fixed 256-element stack arrays and one relaxed store per column,
  `noexcept`: no allocation, lock, wait, log or signal.
- `src/core/ControlCommandsSession.cpp:294-308`: `session.get_state` keeps `track/scene/phase`
  and adds `queued_scene` when a launch is queued behind the sounding clip. Registration/schema
  are unchanged, so the command snapshot canary does not move.
- `include/SessionGridView.h:161-163,200-201` and `src/gui/SessionGridView.cpp`:
  - `rebuild` (`:230-231`) sizes `m_queuedScene` for every authored track, matching
    `m_playingScene`, not the capped `m_tracks`.
  - `readColumns` (`:345-359`) resets and reads `queued_scene` for every authored column
    (`track < m_gridTracks`).
  - `cellPhase` (`:435-440`) shows a queued cell as `"launching"`, otherwise its sounding column's
    phase; `paintCell` (`:443-449`) uses it.
  - `paintScenes` (`:507-513`) keeps cluster 5360's whole-grid `sceneState` and
    `sceneHoldsClip` calculation, then applies the `Queued` row override over the whole authored
    `m_queuedScene`.
  - `stopColumn` (`:542-559`) keeps the drawn-track guard (`track < m_tracks`) and
    workspace/tap-target code untouched, and stops BOTH the sounding and queued scene ids when
    distinct, whatever scene row they are in (including outside the drawn 64 rows).

## Regression tests

- `tests/src/core/SessionSceneFollowTest.cpp:117-135`:
  `aQueuedLaunchKeepsThePlayingCellPublished` drives `SessionScheduler::processAudio` with
  injected `SessionClockContext` ticks (`clockAt`/`runTo`) and asserts `columnState` reports the
  sounding clip (`Playing`, scene 0) while scene 1 is `LaunchPending`, then scene 1 after the
  bar line.
- `tests/src/gui/SessionGridViewTest.cpp:896-940`:
  `aQueuedLaunchKeepsThePlayingCellAndTheColumnStopSilencesBoth` includes `AudioDevice.h`,
  `AudioEngine.h`, `SessionScheduler.h`, stops the device and renders periods by hand, checks
  `session.get_state` `queued_scene`, the real grid's checked/playing cell and launching/queued
  cells and row, then clicks the real `stopButton(0)` and checks both slots are stopped and the
  queued clip never starts.
- `tests/src/gui/SessionGridViewTest.cpp:942-1001`:
  `aQueuedLaunchBeyondTheDrawnGridStaysPublishedAndColumnStopReachesBoth` covers the authored
  grid beyond the 64 x 64 cap: a 65-track grid where undrawn track 65 plays/queues and still marks
  the drawn scene rows playing/queued, then a 65-scene grid where a drawn cell queues behind an
  undrawn sounding scene (scene 65) and shows launching; clicking the column Stop stops both
  scene 65 and queued scene 2. Both parts use the same bounded period-rendering seam and RAII
  restorer.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-220-port.r5/logs/`.

| Step | Exact command | EXIT |
|---|---|---:|
| Save product patch | `git diff -- include/SessionGridView.h include/SessionScheduler.h src/core/ControlCommandsSession.cpp src/core/SessionSceneFollow.cpp src/gui/SessionGridView.cpp > .../logs/fix.patch` | `GIT_DIFF_EXIT=0` |
| Reverse product fix (4b) | `git apply -R .../logs/fix.patch` | `APPLY_R_EXIT=0` |
| Build reverted tree | `cmake --build build --target zene SessionSceneFollowTest SessionGridViewTest -j4 > .../logs/build-09-red.log 2>&1; echo EXIT=$?` | `0` |
| Run tests reverted (4b RED) | `cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionGridViewTest)$' --output-on-failure > .../logs/test-09-red.log 2>&1; echo EXIT=$?` | **`8`** |
| Restore product fix (4b) | `git apply .../logs/fix.patch` | `APPLY_EXIT=0` |
| Build restored tree | `cmake --build build --target zene SessionSceneFollowTest SessionGridViewTest -j4 > .../logs/build-10-green.log 2>&1; echo EXIT=$?` | `0` |
| Run tests restored (4b GREEN) | `cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionGridViewTest)$' --output-on-failure > .../logs/test-10-green.log 2>&1; echo EXIT=$?` | **`0`** |
| Rebuild family with final product | `cmake --build build --target zene AccessibilityWalkTest PerformViewTest SessionCellPlaybackMenuTest SessionGridEnterHoldTest SessionGridRecordTest SessionGridViewTest SessionLibrarySaveTest SessionSubSceneGridTest SessionTransportBarTest SessionSyncActionTest SessionTuningMenuTest TouchWorkspaceTest SessionSceneFollowTest SessionSchedulerTest SessionTransitionsTest SessionFollowTest SessionPlaybackTest SessionPlaybackRenderTest SessionSchedulerRenderTest SessionPerformTest SessionAudioRecordTest SessionArrangementRecordTest SessionSubSceneTest ControlSessionRecordLandPatternTest ControlSessionRecordLandPlaybackTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest RecordingPassTest -j4 > .../logs/build-11-family-final.log 2>&1; echo EXIT=$?` | `0` |
| Family tests | `cd build/tests && ctest -R '^(AccessibilityWalkTest\|PerformViewTest\|SessionCellPlaybackMenuTest\|SessionGridEnterHoldTest\|SessionGridRecordTest\|SessionGridViewTest\|SessionLibrarySaveTest\|SessionSubSceneGridTest\|SessionTransportBarTest\|SessionSyncActionTest\|SessionTuningMenuTest\|TouchWorkspaceTest\|SessionSceneFollowTest\|SessionSchedulerTest\|SessionTransitionsTest\|SessionFollowTest\|SessionPlaybackTest\|SessionPlaybackRenderTest\|SessionSchedulerRenderTest\|SessionPerformTest\|SessionAudioRecordTest\|SessionArrangementRecordTest\|SessionSubSceneTest\|ControlSessionRecordLandPatternTest\|ControlSessionRecordLandPlaybackTest\|ControlSessionRecordLandTest\|ControlSessionRecordLandUndoTest\|RecordingPassTest)$' --output-on-failure > .../logs/test-11-family-final.log 2>&1; echo EXIT=$?` | `0` (28/28 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-220-port > .../logs/gate-03.log 2>&1; echo EXIT=$?` | `0` (all 8 rows PASS, `RESULT: PASS`) |
| GUI driver | `cd tests && QT_QPA_PLATFORM=offscreen python3 .../logs/shot_queued.py ../build/zene .../logs/gui > .../logs/gui-02.log 2>&1; echo EXIT=$?` | `0` (all 5 checks `ok`) |

`fix.patch` sha256: `09ba9c091bd74d1d53ee2e7f910fc238c9996845b064c1c6553e4cbaee68bacb`.

### RED failure evidence (`test-09-red.log`)

- `SessionGridViewTest::aQueuedLaunchKeepsThePlayingCellAndTheColumnStopSilencesBoth`:
  `Actual (queuedScene(0)): -1`, `Expected (1): 1`, line 919.
- `SessionGridViewTest::aQueuedLaunchBeyondTheDrawnGridStaysPublishedAndColumnStopReachesBoth`:
  `Actual (queuedScene(DRAWN)): -1`, `Expected (1): 1`, line 970.
- `SessionSceneFollowTest::aQueuedLaunchKeepsThePlayingCellPublished`:
  `Actual (state.phase): 1`, `Expected (SlotPhase::Playing): 2`, line 128.
- Totals: SessionGridViewTest 24 passed, 2 failed; SessionSceneFollowTest 10 passed, 1 failed;
  ctest EXIT 8. Restored: both binaries 100% passed, ctest EXIT 0.

### GUI proof (changed `src/gui` entry point)

The real `build/zene` was started headless over the control socket by
`.../logs/shot_queued.py`, which set 2 x 2 grid, 10 bpm, filled kick (0,0) and snare (0,1),
launched kick unquantised, queued snare at 8 bars, showed the launcher
(`window.toggle {editor: launcher}`), verified `session.get_state` reports
`columns = [{'phase': 'playing', 'queued_scene': 1, 'scene': 0, 'track': 0}]`, and called
`window.screenshot`. Driver log `gui-02.log` EXIT 0. Screenshot
`logs/gui/queued-launch.png` (1600 x 1000) sha256
`a6a4bc68c3657c587f794d54a73bd226614ed2a49414e006c4f3b7864969675a`; I opened the image and it
shows the 2 tracks / 2 scenes launcher with `▶ kick` (playing cell), `▷… snare` (queued cell) and
`▷… Scene 2` (queued row).

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | playing clip plus queued launch on one column | `aQueuedLaunchKeepsThePlayingCellPublished`, `aQueuedLaunchKeepsThePlayingCellAndTheColumnStopSilencesBoth` |
| failure / stop | column Stop silences sounding clip and withdraws queued launch | `aQueuedLaunchKeepsThePlayingCellAndTheColumnStopSilencesBoth` (RED before fix) |
| cap / authored grid | 65 tracks and 65 scenes beyond drawn 64 x 64 cap; undrawn track rows and undrawn sounding scene | `aQueuedLaunchBeyondTheDrawnGridStaysPublishedAndColumnStopReachesBoth` (RED before fix) |
| reconfiguration | grid 65x2 -> 2x65 -> restore 2x2; `m_queuedScene` resized/reset per authored grid | `aQueuedLaunchBeyondTheDrawnGridStaysPublishedAndColumnStopReachesBoth` |
| exhaustion / bounds | out-of-range track/scene columnState defaults idle; authored-grid vectors sized by tracks/scenes | existing `SessionSceneFollowTest`, `aQueuedLaunchBeyondTheDrawnGrid...` |
| audio thread | two fixed 256-element arrays, relaxed 64-bit store per column, `noexcept`, no alloc/lock/wait/log | `src/core/SessionSceneFollow.cpp:322-375` |
| platforms | C++20 standard API and existing Qt 5/6-compatible QJson/QWidget calls, no Qt-6-only API | Linux/Qt 6.12 build of `zene` and tests; no platform-specific code added |

## Gates and registration

`feature_check.py` EXIT 0 (`gate-03.log`): all eight rows PASS:
`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
`no-tautology`, `doc-figures`, `complexity` ("no new item in your files"), `file-length`
("no new item in your files"). No product or test file was added (the two changed headers and
both test files already registered); `ControlCommandsSession.cpp` was kept at its prior code-line
count after the file-length gate first flagged it at 501 lines (`gate-01.log` FAIL, fixed and
`gate-02/03.log` PASS).

## Self-check

- **Regression test FAILS reverted / PASSES restored:** `git apply -R fix.patch` EXIT 0, rebuild
  EXIT 0 (`build-09-red.log`), ctest EXIT 8 (`test-09-red.log`, three new assertions fail at their
  intended lines above). `git apply fix.patch` EXIT 0, rebuild EXIT 0 (`build-10-green.log`),
  ctest EXIT 0 (`test-10-green.log`, 2/2 passed).
- **Deterministic:** no sleeps, timers or wall-clock assertions in the tests. The core test
  injects `SessionClockContext` values with `runTo`/`clockAt`; the GUI tests stop the device with
  `audioDev()->stopProcessing()`, render a bounded number of periods with
  `AudioEngine::renderNextPeriod()`, and use RAII `PeriodRestorer` cleanup. The `PeriodDriver`
  loops are bounded period counts and the state asserted is the engine's own published state.
- **Fix at the cause and complete; callers and siblings checked:** `session.get_state` updated
  (`ControlCommandsSession.cpp:294-308`); `session.capture_scene` sibling
  (`ControlCommandsSessionPerform.cpp:124-130`) reads `columnState` and now captures the sounding
  clip instead of skipping a column with a queued launch; `PerformView::readColumns`/`paintColumns`
  (`PerformView.cpp:281-293,354,370-379`) now shows the sounding clip; `SessionAnnouncements`
  (`SessionAnnouncements.cpp:165-195`) now announces the queued clip when it actually starts; the
  `SessionGridView` and `SessionGridCells` callers use the updated phase/row helpers; a same-cell
  retrigger is one `ActiveSlot`, unchanged. No new command was added; `ControlCommands` snapshot
  canary did not move.
- **Sibling commands in the changed command files:** `session.get_state` is the only changed
  `session.*` registration; `session.stop_slot` (called by `stopColumn`) is unchanged and now
  receives both sounding and queued scene ids; `session.launch_slot`/`launch_scene`/`stop_all`
  and the scene/cell follow command family (`session.set_*`, `session.follow_*`,
  `session.scene_follow_*`, `session.record_slot_*`, `session.capture_scene`) are consistent: they
  all read/write the same model and scheduler, and `capture_scene` benefits from the corrected
  column reading. No command schema or reversibility class changed (all launch/stop commands stay
  `not_mutating`, no undo step added).
- **No collateral damage:** the change is runtime read-back only; no project model, save format,
  grid limit or command schema changed. `columns` JSON only gains an optional `queued_scene` key
  when a queued launch exists. Existing grids <=64x64 and all 28 family tests pass; cluster 5360's
  cap (`MaxVisibleTracks/Scenes = 64`, `sceneHoldsClip`, `readAuthoredClips`, workspace tap
  targets) is retained.
- **Realtime / undo / commands:** the only audio-thread changes are in `publishColumns` and
  `filePackedSlot`: fixed arrays on the stack, `packColumn`, one relaxed atomic store per column
  of 256, no allocation/free/lock/wait/log/signal. `columnState` and all JSON work run on the
  reader thread. No undo step is added (stop/launch commands are `not_mutating`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; verdict FIXED. REAL evidence is the
  base `publishColumns` single-word overwrite and the RED failures cited above.
- **Concurrency:** both words are written in one 64-bit relaxed store and read as one 64-bit
  relaxed load, so a reader never mixes a sounding word from one period with a queued word from
  another; it may be one period old, the existing published-reading contract. Local TSan does not
  run on this box; race-safety is by single atomic store/load and off-thread `noexcept` accessors.

## Other findings

- None affecting this fix. The shared build host was heavily loaded during one intermediate
  ctest run (180 s wall time); the final target and family runs completed in 11 s and 137 s
  respectively with all assertions passing, and no test asserts wall-clock timing.

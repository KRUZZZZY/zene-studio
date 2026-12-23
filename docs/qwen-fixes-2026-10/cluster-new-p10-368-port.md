FIXED

# cluster new-p10-368: Reset leaves an armed audio take attached to the next launch

**Verdict: FIXED.** The scheduler's reset paths were REAL: a reset dropped a pending launch (queued, or
pending its bar line) but left `SessionAudioRecorder` Armed, so the next launch of that cell started the old
take, and an armed `clock_sync` take also left the MIDI clock's capture awaiting. The "next project" wording
is ALREADY-FIXED: `Song::clearProject` calls `m_sessionScheduler.audioRecorder().cancel()` at
`src/core/Song.cpp:2108` before its reset at `src/core/Song.cpp:2125`.

## Evidence and cause

- `SessionScheduler::consumeResetRequest` (`src/core/SessionFollow.cpp:437`) clears `m_active` and all
  launch/follow bookkeeping, including a launch waiting for its grid line. It only called
  `slotStopped()` for slots already Playing/StopPending (`:452-461`, handled by
  `SessionAudioRecorder::slotStopped`, `src/core/SessionAudioRecorder.cpp:160`), which does nothing for an
  Armed take. A launch still in the queue is dropped by its generation (`src/core/SessionScheduler.cpp:354`,
  `:365`), and nothing touched the recorder either.
- `session.record_slot` arms the take and queues its launch together; the take is Armed from then until the
  launch line. A reset in between (the scheduler reset used by `session.stop_all`,
  `session.back_to_arrangement`, the launcher-sync overflow, and `Song::clearProject`) left it Armed, so the
  next launch of the cell recorded into the old take and `record_slot` stayed Busy.
- A `clock_sync` take armed with `captureArm()` makes `MidiClock::m_captureAwaiting` true
  (`src/core/MidiClockCapture.cpp:186-194`). Returning the recorder to Idle without `captureAbort()` left the
  clock sender polling every millisecond for a span that could never open; a later unsynced arm overwrote
  the recorder's synced flag so its cancel no longer cleared the wait.

## Fix (hand-ported onto the target's current recorder and scheduler)

- `include/SessionAudioRecorder.h` / `src/core/SessionAudioRecorder.cpp`:
  - `arm()` bumps the non-zero `m_armSerial` before publishing `Armed` (`SessionAudioRecorder.cpp:80-81,
    :82`).
  - `requestResetDisarm()` (control thread, `SessionAudioRecorder.h:97-100`) stores the current arm serial
    in `m_resetDisarm`.
  - `disarmOnReset()` (audio thread, `SessionAudioRecorder.cpp:174-188`) exchanges the reset serial with 0;
    only if the recorder is still Armed with that same serial does it clear `m_syncClock` and call
    `MidiClock::captureAbort()` (when synced, `:182`), then stores track/scene `-1` and releases Idle
    (`:185-188`). The capture abort is sequenced before the release store of Idle, so a new synced `arm()`
    that reads Idle calls `captureArm()` after it and is not forgotten.
  - `m_syncClock` is now `std::atomic<bool>` (`SessionAudioRecorder.h:155`) and `syncsClock()`
    (`:120`), `arm()` (`SessionAudioRecorder.cpp:75`), `cancel()` (`:89`), `slotStarted()` (`:153`) and
    `slotStopped()` (`:167`) all access it atomically as required for the audio-thread disarm and the
    control-thread status read.
  - No allocation, free, lock, wait or log is added to the audio-thread path; the accumulator stays
    allocated until the next `arm()` or `cancel()` on the control thread. `MidiClock::captureAbort()` is
    `noexcept` and atomic-only (`src/core/MidiClockCapture.cpp:158-164`).
- `src/core/SessionScheduler.cpp:308`: `reset()` calls `m_audioRecorder.requestResetDisarm()` before its
  release increment of `m_resetGeneration`, so the audio thread's acquire load of the generation sees the
  request. Because the serial ties the disarm to the arm, a take armed after the reset request and before
  the audio thread carries it out is kept (its launch carries the new generation).
- `src/core/SessionFollow.cpp:475`: `consumeResetRequest()` calls `m_audioRecorder.disarmOnReset()` after
  clearing the launch/follow tables and before returning.
- `include/MidiClock.h:379`: test seam `captureAwaiting()` beside `captureOutputPending()`.
- `docs/SESSION-AUDIO-RECORD.md:19-23`: documents reset disarm and clock-capture forgetting.
- The target's newer recorder behavior is untouched: `m_targetKnown`, the three-argument
  `framesOfTicks()`/span-known handling, and the zero-span Done/no-take behavior remain exactly as they
  were; `slotStarted`/`slotStopped` only changed their `m_syncClock` access from a plain read to an atomic
  load.

## Regression and test matrix

`tests/src/core/SessionAudioRecorderTest.cpp` (ctest `SessionAudioRecorderTest`) keeps every existing
target case (including zero-span and unusable-rate cases) and adds adapted reset cases driving a real
`SessionScheduler` with injected `SessionClockContext` ticks, no engine, no sleeps and no wall clock.
The "audio thread" is the test thread calling `processAudio`/`push`; the MIDI clock seam is read
synchronously. `cleanup()` calls `MidiClock::instance()->captureAbort()` after each case.

| case | path | without fix | with fix |
|---|---|---|---|
| `aResetDisarmsATakeWhoseLaunchIsPending` | arm, Bar launch pending mid-bar, reset: Idle and cell -1; relaunch does not record; re-arming succeeds | FAIL | PASS |
| `aResetDisarmsATakeWhoseLaunchIsStillQueued` | arm, launch still queued, reset: Idle | FAIL | PASS |
| `aResetForgetsTheClockCaptureOfASyncedArmedTake` | synced arm, Bar launch pending, reset: Idle, `!captureAwaiting()`, `!syncsClock()` | FAIL | PASS |
| `anUnsyncedTakeArmedAfterThatResetCancelsCleanly` | same reset, then unsynced arm has no capture awaiting; cancel returns Idle with none | FAIL | PASS |
| `aTakeArmedAfterTheResetSurvivesIt` | reset, then arm and launch before the period: Recording (reconfiguration) | PASS | PASS |
| `aRecordingTakeIsStillEndedByAReset` | a Recording take still ends as Finishing/Done on reset | PASS | PASS |
| `aSyncedTakeArmedAfterTheResetKeepsItsCapture` | reset, then synced arm before period: Armed, clock still awaiting; cancel clears | PASS | PASS |

Exhaustion/overflow path: the launcher-sync command-queue overflow uses the same `SessionScheduler::reset()`
entry point, covered by the reset request; no new limit or check was added. Platform: the change uses
C++20 atomics only and no Qt-6-only API, so Qt 5/6 hosts keep compiling.

## Commands run (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-368-port.r3/logs`)

Note on 4b: `fix.patch` contains the four behavioural product files. `include/MidiClock.h` adds only the
read-only `captureAwaiting()` test seam, so it is intentionally left in place while proving the test fails
at runtime without the behavioural fix (otherwise the regression cannot compile). The seam changes no
behaviour.

| step | command | EXIT | log |
|---|---|---|---|
| 4b create patch | `git diff -- include/SessionAudioRecorder.h src/core/SessionAudioRecorder.cpp src/core/SessionScheduler.cpp src/core/SessionFollow.cpp > .../logs/fix.patch` | 0 | fix.patch |
| 4b revert | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b RED build | `cmake --build build --target SessionAudioRecorderTest -j4` | 0 | build-1-red.log |
| 4b RED test | `cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure` | 8 (the 4 cases above failed; 14 passed) | test-1-red.log |
| 4b reapply | `git apply .../logs/fix.patch` | 0 | — |
| GREEN build | `cmake --build build --target zene SessionAudioRecorderTest -j4` | 0 | build-2-green.log |
| GREEN test | `cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure` | 0 (16 passed) | test-2-green.log |
| family build | `cmake --build build --target SessionSchedulerTest SessionArrangementRecordTest SessionAudioRecordTest SessionPerformTest SessionPlaybackTest SessionSceneFollowTest SessionSubSceneTest SessionTransitionsTest SessionAudioCellPlaybackTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest ControlSessionRecordLandPlaybackTest SessionFollowTest SessionGridRecordTest MidiClockCaptureOutputTest MidiClockSourceTest MidiClockTest MidiClockMenuTest -j4` | 0 | build-3-family.log |
| family test | `cd build/tests && ctest -R '^(SessionSchedulerTest|SessionArrangementRecordTest|SessionAudioRecorderTest|SessionAudioRecordTest|SessionPerformTest|SessionPlaybackTest|SessionSceneFollowTest|SessionSubSceneTest|SessionTransitionsTest|SessionAudioCellPlaybackTest|ControlSessionRecordLandTest|ControlSessionRecordLandUndoTest|ControlSessionRecordLandPlaybackTest|SessionFollowTest|SessionGridRecordTest|MidiClockCaptureOutputTest|MidiClockSourceTest|MidiClockTest|MidiClockMenuTest)$' --output-on-failure` | 0 (19/19 passed) | test-3-family.log |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-368-port` | 0 (all 8 rows PASS, `RESULT: PASS`) | gates-1.log |

RED failure lines (test-1-red.log): `aResetDisarmsATakeWhoseLaunchIsPending` and
`aResetDisarmsATakeWhoseLaunchIsStillQueued` failed at `recorder.state() == State::Idle`;
`aResetForgetsTheClockCaptureOfASyncedArmedTake` failed at `recorder.state() == State::Idle` and the
`!QTest::currentTestFailed()` propagation; `anUnsyncedTakeArmedAfterThatResetCancelsCleanly` failed at
`recorder.arm(0, 0, 0, 48000, 0, false)` (recorder still Armed, not Idle). Totals: 14 passed, 4 failed,
0 skipped.

## Other findings

None.

## Self-check

- **Fails without the fix, passes with it.** With `fix.patch` reverted (`git apply -R`, EXIT 0), the test
  target rebuilt (EXIT 0) and `ctest -R '^SessionAudioRecorderTest$'` gave EXIT 8 with the four failures
  listed above (test-1-red.log). Re-applying (`git apply`, EXIT 0) and rebuilding `zene` plus the test
  (EXIT 0) gave ctest EXIT 0 (test-2-green.log).
- **Deterministic.** No sleeps, wall-clock or thread races: injected `SessionClockContext` ticks drive
  `SessionScheduler::processAudio` synchronously on the test thread; `captureAwaiting()` reads the atomic
  set/cleared synchronously by `captureArm()`/`captureAbort()`.
- **At the cause and complete.** The reset itself requests and carries out the disarm; every reset caller
  (`session.stop_all`, `session.back_to_arrangement`, launcher-sync overflow, `Song::clearProject`) goes
  through `SessionScheduler::reset()`. The serial prevents disarming a take armed after the request. Both
  the unsynced and clock-synced Armed paths clear their clock wait before Idle; `cancel()` and
  `takeFinished()` remain unchanged in contract.
- **No collateral damage.** Existing target tests (including zero-span, unusable-rate and allocation
  probe) pass; 19/19 family tests pass; no save/load format, project data, command, limit or undo step was
  added or changed; docs updated; registration lists already contain the fork files (`tests/fork-sources.txt`
  lines 1494/2355/2357), so no registration change was needed. Gates: `feature_check.py` EXIT 0, all 8 rows
  PASS.
- **ALREADY-FIXED part.** The finding's "next project" scenario is already handled at `src/core/Song.cpp:2108`
  (`m_sessionScheduler.audioRecorder().cancel()` in `clearProject`, with the engine held) before its reset at
  `src/core/Song.cpp:2125`; the reset fix is still present for the in-project reset callers.
- **Realtime/threading.** `disarmOnReset` runs on the audio thread using atomics plus `captureAbort()`
  (`noexcept`, atomic-only); no allocation, lock, wait or log. Local TSan does not run on this box; the
  release/acquire ordering is reasoned above.
- **Final gates and submit check.** `feature_check.py` after commit including this report: EXIT 0, all 8 rows
  PASS (`gates-2.log`). `submit_check.py <worktree> new-p10-368-port`: EXIT 0, `RESULT: PASS - submit`
  (`submit-1.log`).

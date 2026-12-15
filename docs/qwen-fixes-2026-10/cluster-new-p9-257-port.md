FIXED

# Cluster new-p9-257-port: a dropped fader-touch release can leave motor feedback disabled

Verdict: REAL. `McuSurface` turns touch edges into level state `m_touched[]`
(`include/McuSurface.h:111` before the fix), written from `applyMix` on the UI
thread and read by the feedback pass (`sendStrip`, master block). `processInEvent`
pushed every decoded input - touch release included - through the bounded
256-entry `MpscQueue` and counted overflow as dropped (`events_dropped`). A release
that met a full queue never reached `apply`, so the strip stayed touched forever
and its motor fader was never sent again. The round-2 fix stored touch on the MIDI
thread but still queued a copy: a press still queued when the release was dropped
was replayed on the UI thread after the release, overwriting it and latching the
strip again (reviewer reproduced: feedback count 44 instead of 45). Touch is level
state, not an edge event, so it must never travel through the lossy queue.

## Fix (round 3)

- `src/core/McuSurface.cpp:163-177`: for a valid `Kind::FaderTouch`,
  `processInEvent` stores `m_touched[strip]` on the MIDI thread, increments
  `events_in`, and returns without pushing to `m_inbox` - never counted dropped.
  The MIDI thread is the sole writer for queued input; no queued touch event
  exists to replay stale state. Non-touch inputs keep the queue path unchanged.
- `include/McuSurface.h:111-116`: comment updated to that contract (sole writer,
  never queued; `applyMix` store only for direct public `apply()` callers/tests).
- `src/core/McuSurface.cpp:210-218`: `applyMix`'s `FaderTouch` store kept for
  direct `apply()` callers/tests only (`theFeedbackSendsChangesAndNeverAFaderBeingTouched`
  drives it that way and still passes).
- Readers unchanged from round 2: atomic loads in `sendStrip`
  (`src/core/McuSurface.cpp:296`) and the master block (`:320`). The
  `0..MasterStrip` guard is kept in both writers; an invalid strip stores nothing
  and still counts in (it decodes as a non-`None` input) but queues nothing.
- Siblings re-checked: `MidiSurfaceInput` (`include/MidiSurfaceInput.h:69-75`)
  queues one-shot activations only - no latched level state; `MidiController` has
  no touch state. No `mcu::Input` sequence field added: with touch unqueued there
  is no stale queued writer left to order against.

Realtime: `processInEvent` runs on the MIDI client's thread (a realtime callback on
some backends). Touch handling is one bounds-checked relaxed atomic store plus one
relaxed counter increment and a return - strictly less work than the queue push it
replaces; no allocation, lock, logging or Qt call. Undo/commands: none touched; no
control command added.

## Regression tests

Both in `tests/src/core/McuSurfaceFeedbackTest.cpp`, driven through
`processInEvent` on the test thread with the `settle()` seam
(`McuSurface::sendFeedback()`); no event loop turns inside a slot, so the 40 ms
timer cannot drain the inbox mid-flood. No sleeps in either new slot.

- `aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback` (round 2): press settled,
  then a 300-event flood plus a release that falls off the end; motor resumes.
- `aQueuedTouchPressDoesNotOverwriteADroppedRelease` (round 3): the press is left
  pending in the inbox (no settle) through the 300-event flood and the dropped
  release; draining must apply no touch, and the motor resumes (+1). Covers strip
  0 (note 104) and master strip 8 (note 112); both slots restore the shared song's
  master volume to `maxValue()` for the following slot
  (`theMasterFaderAndTheLedsFollowTheSong` assumes that start).

| Path | Case | Result |
| --- | --- | --- |
| normal | touch press suppresses feedback; release resumes it | pass (existing `theFeedbackSendsChangesAndNeverAFaderBeingTouched`, direct `apply()`) |
| failure / exhaustion | release dropped by a full 256-entry inbox | round-2 slot: fails on pre-fix code, passes now |
| failure / stale replay | press still queued when the release is dropped | round-3 slot: FAIL 44 vs 45 on round-2 code (`test-1-red.log`, `test-5-4b-red.log`), PASS with this fix (`test-2-green-slots.log`, `test-6-4b-green.log`) |
| reconfiguration | master strip 8 (note 112) same paths | covered in both new slots |
| invalid strip | touch for strip -1 / 12 | existing `invalidFaderTouchDoesNotCorruptTheBank` / `...FeedbackState` in `McuSurfaceTest` still pass (`test-4-mcutest.log` EXIT=0); guard kept in both writers |
| audio thread | one relaxed atomic store + counter, then return (less work than the queue push removed) | by construction |
| platform build | `std::atomic<bool>` / `std::array`, no Qt-6-only API | gates pass |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-257-port.r3/logs`
(round-2 logs are under `.r2/logs`). Builds run from the worktree; the test binary
runs from `build/tests`.

| Step | Command | Exit | Log |
| --- | --- | ---: | --- |
| RED build (new slot on round-2 code) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$? >> .../logs/build-1-red.log` | 0 | `build-1-red.log` |
| RED test | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease > .../logs/test-1-red.log 2>&1; echo EXIT=$? >> .../logs/test-1-red.log` | 1 | `test-1-red.log` - FAIL 44 vs 45 |
| GREEN build | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest McuSurfaceTest zene -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$? >> .../logs/build-2-green.log` | 0 | `build-2-green.log` |
| GREEN slots | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback > .../logs/test-2-green-slots.log 2>&1; echo EXIT=$? >> .../logs/test-2-green-slots.log` | 0 | `test-2-green-slots.log` - both PASS |
| GREEN family | `ctest -R '^McuSurfaceFeedbackTest$' --output-on-failure > .../logs/test-3-green-family.log 2>&1; echo EXIT=$? >> .../logs/test-3-green-family.log` | 8 | `test-3-green-family.log` - both new slots PASS; only pre-existing `recArmsTheTracksRecordRoute` FAIL (Other findings) |
| GREEN `McuSurfaceTest` | `ctest -R '^McuSurfaceTest$' --output-on-failure > .../logs/test-4-mcutest.log 2>&1; echo EXIT=$? >> .../logs/test-4-mcutest.log` | 0 | `test-4-mcutest.log` - 100% passed |
| 4b reverse | `git diff -- include/McuSurface.h src/core/McuSurface.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `fix.patch` (49 lines) |
| 4b rebuild (reverted) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-3-4b-reverted.log 2>&1; echo EXIT=$? >> .../logs/build-3-4b-reverted.log` | 0 | `build-3-4b-reverted.log` |
| 4b RED | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease > .../logs/test-5-4b-red.log 2>&1; echo EXIT=$? >> .../logs/test-5-4b-red.log` | 1 | `test-5-4b-red.log` - FAIL 44 vs 45 without the round-3 fix |
| 4b restore | `git apply .../logs/fix.patch` | 0 | |
| 4b rebuild (restored) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-4-4b-restored.log 2>&1; echo EXIT=$? >> .../logs/build-4-4b-restored.log` | 0 | `build-4-4b-restored.log` |
| 4b GREEN | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease > .../logs/test-6-4b-green.log 2>&1; echo EXIT=$? >> .../logs/test-6-4b-green.log` | 0 | `test-6-4b-green.log` - PASS |
| Gates | `timeout 2700 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$? >> .../logs/gates-1.log` | 0 | `gates-1.log` - RESULT: PASS (all 8 gates) |
| Re-verify build (round-4 session, tree at `d060eb01ea`) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest McuSurfaceTest zene -j4 > .../logs/build-5-verify.log 2>&1; echo EXIT=$? >> .../logs/build-5-verify.log` | 0 | `build-5-verify.log` |
| Re-verify slots | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback theFeedbackSendsChangesAndNeverAFaderBeingTouched > .../logs/test-7-verify-slots.log 2>&1; echo EXIT=$? >> .../logs/test-7-verify-slots.log` | 0 | `test-7-verify-slots.log` - all 3 PASS |
| Re-verify family | `ctest -R '^McuSurfaceFeedbackTest$' --output-on-failure > .../logs/test-8-verify-family.log 2>&1; echo EXIT=$? >> .../logs/test-8-verify-family.log` | 8 | `test-8-verify-family.log` - both touch slots PASS; only pre-existing `recArmsTheTracksRecordRoute` FAIL |
| Re-verify `McuSurfaceTest` | `ctest -R '^McuSurfaceTest$' --output-on-failure > .../logs/test-9-verify-mcutest.log 2>&1; echo EXIT=$? >> .../logs/test-9-verify-mcutest.log` | 0 | `test-9-verify-mcutest.log` - 100% passed |
| Re-verify 4b reverse | `git diff 33527e0ec4..d060eb01ea -- include/McuSurface.h src/core/McuSurface.cpp > .../logs/fix-verify.patch && git apply -R .../logs/fix-verify.patch` | 0 | `fix-verify.patch` (49 lines) |
| Re-verify 4b RED | `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease > .../logs/test-10-verify-4b-red.log 2>&1; echo EXIT=$? >> .../logs/test-10-verify-4b-red.log` | 1 | `test-10-verify-4b-red.log` - FAIL 44 vs 45 on round-2 code |
| Re-verify 4b GREEN | `git apply .../logs/fix-verify.patch` then rebuild (`build-7-verify-restored.log` EXIT=0) and `./McuSurfaceFeedbackTest aQueuedTouchPressDoesNotOverwriteADroppedRelease > .../logs/test-11-verify-4b-green.log 2>&1; echo EXIT=$? >> .../logs/test-11-verify-4b-green.log` | 0 | `test-11-verify-4b-green.log` - PASS |
| Re-verify gates | `timeout 2700 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo EXIT=$? >> .../logs/gates-2.log` | 0 | `gates-2.log` - RESULT: PASS |

## Self-check

- **Regression test fails without the fix, passes with it.** Round-3 fix, 4b
  reversal over the round-2 tree: `test-5-4b-red.log` EXIT=1 (slot fails
  `Actual 44 / Expected 45`); `test-6-4b-green.log` EXIT=0 (patch restored). The
  pre-fix RED (`test-1-red.log` EXIT=1) showed the same failure on the submitted
  round-2 code, which is the reviewer's stale-press sequence. The round-2 slot's
  red/green evidence stands in the `.r2` logs (`test-10-4b-red.log` EXIT=1,
  `test-11-4b-green.log` EXIT=0); it still passes with this fix
  (`test-2-green-slots.log`).
- **Deterministic, no wall-clock.** Both slots drive `processInEvent` directly and
  call the `settle()` seam (`McuSurface::sendFeedback()`,
  `tests/src/core/McuSurfaceFeedbackTest.cpp:61-65`) instead of waiting for the
  40 ms timer; no event loop runs inside a slot, so the timer cannot drain the
  inbox mid-flood. No `qWait`, no sleeps in the new slots; overflow forced by a
  300-event loop and asserted via `events_dropped` growing.
- **At the cause, siblings checked.** Cause: level state travelled as an edge
  event through a lossy queue - first lost on overflow, then (round 2) replayed
  stale. Now touch never queues (`src/core/McuSurface.cpp:163-177`), so neither
  loss nor stale replay is possible; the only other writer is `applyMix` for
  direct public `apply()` (`:210-218`), kept deliberately. Both readers (strips
  `:296`, master `:320`) read the atomic. `MidiSurfaceInput`
  (`include/MidiSurfaceInput.h:69-75`) queues one-shot activations only - a drop
  there loses one activation, no latched state; `MidiController`
  (`src/core/midi/MidiController.cpp`) has no touch state. Invalid-strip guard
  kept in both writers.
- **No collateral damage.** No persisted format touched (`m_touched` is runtime
  state); no limit added; non-touch inputs keep the exact queue/drop counting
  they had (`events_in` still counts touch, `events_dropped` now simply never
  counts it because it is never offered - the one intentional counter change,
  and the dropped-release slot asserts the flood's own drops still register).
  `McuSurfaceTest` passes unchanged (`test-4-mcutest.log` EXIT=0); the feedback
  family passes except the pre-existing `recArmsTheTracksRecordRoute` failure
  (`test-3-green-family.log`), identical with and without this fix.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - verdict is FIXED.
- **Realtime / undo / commands.** `processInEvent` runs on the MIDI client's
  thread (a realtime callback on some backends); the touch branch is one
  bounds-checked relaxed atomic store and one relaxed counter increment, then a
  return - less work than the queue push removed. No allocation, lock, logging
  or Qt call added. No control command added; undo untouched. TSan does not run
  on this box (designed single-writer for queued input: MIDI thread writes,
  UI thread only loads; direct `apply()` is a test/harness path on one thread).

## Other findings

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails in this worktree
  with and without this fix (`'recorder.track(route).isArmed()' returned FALSE`,
  `tests/src/core/McuSurfaceFeedbackTest.cpp:147`). Pre-existing, recorded in
  `docs/qwen-fixes-2026-10/cluster-new-p8-150.md`; seen again in
  `test-3-green-family.log` (EXIT=8) with both new slots passing. Unrelated to
  touch state; not fixed here.
- The untracked `Testing/` directory noted in round 2 was preserved untouched.

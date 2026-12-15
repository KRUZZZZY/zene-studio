FIXED

# Cluster new-p9-257-port: a dropped fader-touch release can leave motor feedback disabled

Verdict: REAL. `McuSurface` turns touch edges into level state `m_touched[]`
(`include/McuSurface.h:111`), written only from `applyMix` on the UI thread
(`src/core/McuSurface.cpp:200` before the fix) and read by the feedback pass
(`src/core/McuSurface.cpp:287` and `:311`). `processInEvent` pushed every decoded
input - touch release included - through the bounded 256-entry `MpscQueue`
(`include/McuSurface.h:115`, `src/core/McuSurface.cpp:165`) and simply counted the
overflow as dropped (`events_dropped`, `src/core/McuSurface.cpp:164-165`). A release
that met a full queue never reached `apply`, so `m_touched[strip]` stayed `true`
forever and `sendStrip` never sent that strip's motor fader again. Touch is level
state, not an edge event, so it must not travel through the lossy queue.

## Fix

- `include/McuSurface.h:111-115`: `m_touched` is now
  `std::array<std::atomic<bool>, mcu::MasterStrip + 1>`; the header already included
  `<atomic>` (`include/McuSurface.h:29`).
- `src/core/McuSurface.cpp:163-169`: `processInEvent` stores a valid
  `Kind::FaderTouch` into `m_touched` on the MIDI thread, before the queue push, so a
  dropped release cannot latch the strip. The queued copy is still applied
  harmlessly on the UI thread (`src/core/McuSurface.cpp:203-209`).
- Reads in `sendStrip` (`src/core/McuSurface.cpp:294`) and the master-fader block
  (`src/core/McuSurface.cpp:318`) now `load` the atomic.
- Siblings checked: `MidiSurfaceInput` (`include/MidiSurfaceInput.h:69-75`) carries
  no touch/level state - its items are one-shot activations, so a dropped item loses
  one activation, not a latched state; nothing to fix there. `MidiController`'s soft
  takeover is a different mechanism (no touch state). Both touch readers (strips
  0..7 and master strip 8) were updated together; an out-of-range strip is still
  refused by the existing `0..MasterStrip` guard, now in both writers.

Realtime: `processInEvent` runs on the MIDI client's thread (a realtime callback
on some backends, per the comment at `src/core/McuSurface.cpp:158-160`). The added
work is one bounds-checked atomic store for touch events only - no allocation, no
lock, no logging. Undo/commands: none touched; no control command added.

## Regression test

`tests/src/core/McuSurfaceFeedbackTest.cpp` (`aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback`,
after the existing `theFeedbackSendsChangesAndNeverAFaderBeingTouched` slot):
press touch through `processInEvent`, confirm feedback is suppressed, flood the
inbox on this thread with 300 pitch-bend events (no event loop runs inside the
slot, so the 40 ms timer cannot drain it - the same exactness `settle()` relies
on), send the release as the event that falls off the end, assert
`events_dropped` grew, then assert the motor sends again. The master strip
(note 112 / strip 8) takes the same path and is covered too. The slot restores the
shared song's master volume to `maxValue()` at the end, which the following slot
(`theMasterFaderAndTheLedsFollowTheSong`) assumes as its starting point.

| Path | Case | Result |
| --- | --- | --- |
| normal | touch press suppresses feedback; release resumes it | pass (existing `theFeedbackSendsChangesAndNeverAFaderBeingTouched`) |
| failure / exhaustion | release dropped by a full 256-entry inbox | new slot: fails without the fix (settle stuck at 44 vs expected 45), passes with it |
| reconfiguration | master strip (note 112) same dropped-release path | covered in the new slot |
| invalid strip | touch for strip -1 / 12 | existing `invalidFaderTouchDoesNotCorruptTheBank` / `...FeedbackState` in `McuSurfaceTest` still pass; the new MIDI-thread store keeps the same `0..MasterStrip` guard |
| audio thread | one relaxed atomic store on touch events only | by construction; no allocation/lock/log added |
| platform build | Qt 6 here; `std::atomic<bool>` and `std::array` are Qt-5/MSVC-clean, no Qt-6-only API used | gates pass |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-257-port.r2/logs`.
Builds run from the worktree; ctest runs from `build/tests`.

| Step | Command | Exit | Log |
| --- | --- | ---: | --- |
| RED build (test only) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$? >> .../logs/build-1-red.log` | 0 | `build-1-red.log` |
| RED test | `ctest -R '^McuSurfaceFeedbackTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$? >> .../logs/test-1-red.log` | 8 | `test-1-red.log` - new slot FAIL (44 vs 45 at `McuSurfaceFeedbackTest.cpp:282`); pre-existing `recArmsTheTracksRecordRoute` FAIL (see Other findings) |
| GREEN build | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest McuSurfaceTest zene -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$? >> .../logs/build-2-green.log` | 0 | `build-2-green.log` |
| GREEN test (family) | `ctest -R '^McuSurfaceFeedbackTest$' --output-on-failure > .../logs/test-7-green.log 2>&1; echo EXIT=$? >> .../logs/test-7-green.log` | 8 | `test-7-green.log` - new slot PASS; only the pre-existing `recArmsTheTracksRecordRoute` FAIL remains |
| GREEN `McuSurfaceTest` | `ctest -R '^McuSurfaceTest$' --output-on-failure > .../logs/test-9-mcutest.log 2>&1; echo EXIT=$? >> .../logs/test-9-mcutest.log` | 0 | `test-9-mcutest.log` - 100% passed |
| 4b reverse | `git diff -- include/McuSurface.h src/core/McuSurface.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `fix.patch` |
| 4b rebuild (reverted) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-5-4b-reverted.log 2>&1; echo EXIT=$? >> .../logs/build-5-4b-reverted.log` | 0 | `build-5-4b-reverted.log` |
| 4b RED | `./McuSurfaceFeedbackTest aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback > .../logs/test-10-4b-red.log 2>&1; echo EXIT=$? >> .../logs/test-10-4b-red.log` | 1 | `test-10-4b-red.log` - FAIL 44 vs 45 without the fix |
| 4b restore | `git apply .../logs/fix.patch` | 0 | |
| 4b rebuild (restored) | `timeout 2700 cmake --build build --target McuSurfaceFeedbackTest -j4 > .../logs/build-6-4b-restored.log 2>&1; echo EXIT=$? >> .../logs/build-6-4b-restored.log` | 0 | `build-6-4b-restored.log` |
| 4b GREEN | `./McuSurfaceFeedbackTest aDroppedFaderTouchReleaseDoesNotLatchMotorFeedback > .../logs/test-11-4b-green.log 2>&1; echo EXIT=$? >> .../logs/test-11-4b-green.log` | 0 | `test-11-4b-green.log` - PASS with the fix |
| Gates | `timeout 2700 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$? >> .../logs/gates-1.log` | 0 | `gates-1.log` - RESULT: PASS (all 8 gates) |

Note on intermediate logs: `test-3-master-single.log` and `test-6-pair.log` are
diagnostic runs while placing the master-volume restore in the new slot
(`test-4-green.log` / `test-5-pair.log` show the first restore value was wrong;
`test-6-pair.log` exit 0 with `maxValue()`). `test-8-mcutest.log` holds a `cd`
mistake (exit 97 from the path guard), superseded by `test-9-mcutest.log`.

## Self-check

- **Regression test fails without the fix, passes with it.** 4b reversal:
  `test-10-4b-red.log` EXIT=1 (with `fix.patch` reversed, the slot fails
  `Actual 44 / Expected 45` at `McuSurfaceFeedbackTest.cpp:282`);
  `test-11-4b-green.log` EXIT=0 (patch restored, same slot passes). The first
  RED run (`test-1-red.log`, EXIT=8) showed the same failure before the fix
  existed.
- **Deterministic, no wall-clock.** The new slot drives `processInEvent`
  directly on the test thread and calls the `settle()` seam
  (`McuSurface::sendFeedback()`, `tests/src/core/McuSurfaceFeedbackTest.cpp:61-65`)
  instead of waiting for the 40 ms timer; no event loop turns inside a slot, so
  the timer cannot drain the inbox mid-flood (`settle()`'s own comment states
  this exactness). No `qWait`, no sleeps in the new slot. The overflow is forced
  by flooding 300 events in a loop and asserted via `events_dropped` growing.
- **At the cause, siblings checked.** Root cause: level state (`m_touched`)
  travelled through a lossy queue as an edge event. Fix stores touch on the MIDI
  thread in `processInEvent` (`src/core/McuSurface.cpp:163-169`), keeps the UI
  `applyMix` write (`:203-209`) for direct `apply()` callers, and updates both
  readers (strips `:294`, master `:318`). Sibling surfaces checked:
  `MidiSurfaceInput` (`include/MidiSurfaceInput.h:69-75`) queues one-shot
  activations only - no latched level state, so a drop there loses one
  activation, not feedback forever; `MidiController` (`src/core/midi/MidiController.cpp`)
  has no touch state (soft takeover is a crossing test, unrelated). The
  out-of-range strip guard (`0..MasterStrip`) is kept in both writers.
- **No collateral damage.** No persisted format touched (`m_touched` is runtime
  state; save/load in `McuSurface` is unaffected), no limit added, queued touch
  events are still applied exactly as before. `McuSurfaceTest` passes unchanged
  (`test-9-mcutest.log` EXIT=0); the `McuSurfaceFeedbackTest` family passes
  except the pre-existing `recArmsTheTracksRecordRoute` failure documented in
  `cluster-new-p8-150.md`, which fails identically with and without this fix
  (`test-1-red.log`, `test-7-green.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - verdict is
  FIXED.
- **Realtime / undo / commands.** `processInEvent` runs on the MIDI client's
  thread (a realtime callback on some backends); the change adds one
  bounds-checked relaxed atomic store for `FaderTouch` events only - no
  allocation, lock, logging or Qt call. No control command added; undo untouched.
  TSan does not run on this box (noted as designed: single-writer atomics,
  relaxed ordering only orders the touch flag, which is boolean level state).

## Other findings

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails in this worktree
  with and without this fix (`'recorder.track(route).isArmed()' returned FALSE`,
  `tests/src/core/McuSurfaceFeedbackTest.cpp:147`). It was already recorded as a
  pre-existing failure in `docs/qwen-fixes-2026-10/cluster-new-p8-150.md` ("fails in
  this worktree with and without [the fix]"). Unrelated to touch state; not fixed
  here.

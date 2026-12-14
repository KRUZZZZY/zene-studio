FIXED

# cluster new-p14-428: Carla receives concurrent MIDI events in enqueue order, not time order

## Verdict: REAL

- `plugins/CarlaBase/CarlaMidiHandoff.h:76-100` (before the fix): `processPeriod` staged each drained event at
  `m_events[m_eventCount]` in queue order and passed the array straight to Carla's `process`. `enqueue`
  (`CarlaMidiHandoff.h:47`) is reached from `CarlaInstrument::handleMidiEvent` (`plugins/CarlaBase/Carla.cpp:568-574`),
  which any thread may call, so two callers can queue offsets 20 and 5 in that order.
- Carla expects each array in time order. Every plug-in host walks the array in sequence, and when an event's time is
  before the previous one it logs "Timing error" and plays the event at the previous one's time. For example,
  `plugins/CarlaBase/carla/source/backend/plugin/CarlaPluginLV2.cpp:4021-4029` does this, and so do the
  Native/VST2/VST3/DSSI/FluidSynth/SFZero hosts in the same directory. The event at offset 5 therefore plays at frame 20.
- The sibling host path already orders its events. `drainMidiIntoEventList` (`plugins/Vst3Effect/Vst3MidiEvent.cpp:180-190`)
  uses a stable, bounded insertion sort by frame offset. The Carla path was the only one without it.
  `CarlaMidiHandoff` is the only producer of `NativeMidiEvent` arrays outside the vendored Carla tree. The other
  `NativeMidiEvent` users are `Carla.cpp:107` and `CarlaVst2Rack.cpp:341`, which are host write-back callbacks,
  not inputs.

## Fix (at the cause, one product file)

`plugins/CarlaBase/CarlaMidiHandoff.h`:
- `stageInTimeOrder()` (`:129`) inserts each staged event so that times never decrease. Equal times keep their drain
  order, so the sort is stable. It sorts in place in the fixed `m_events` array, does at most Capacity moves per
  event, and allocates and locks nothing.
- `stageCut()` (`:147`) handles the overflow all-notes-off. A plain sort by offset would have moved the cut, which is
  staged at offset 0, ahead of the events queued before its refusal. Those events include the note whose refused
  note-off the cut stands in for, so that note would hang. The `drainMidi` contract (`include/MidiHandoffQueue.h:648-650`)
  says a cut follows the events queued before its refusal and precedes those queued after it. To keep that:
  - The cut takes the latest staged time. Carla already played a cut at time 0 placed after those events at that
    time, through the clamp above.
  - It becomes an ordering floor (`m_orderFloor`, `m_floorTime`, `:166`, `:168`). A later event is never moved
    ahead of it. An earlier offset after a cut is raised to the cut's time, so it plays late rather than being
    silenced by the cut.
- A period with no cut (normal playback) is only sorted. Events that already arrive in order are not moved.
- `processPeriod` (`:78`) resets the floor each period. Its signature and the `enqueue` path are unchanged, and the
  caller `Carla.cpp:554` is untouched.

## Regression test

There is a new file, `tests/src/plugins/CarlaMidiHandoffOrderTest.cpp`. `CarlaMidiHandoffTest.cpp` is already 541
lines, past the file-length ratchet, so the test is a separate file. It is registered in `tests/CMakeLists.txt`
(source list next to `CarlaMidiHandoffTest.cpp`, and the Carla include-directory condition),
`tests/fork-sources.txt` and `tests/all-sources.txt`. It is deterministic: one thread, injected offsets, and no
clock, sleep or skip.
- `descendingOffsetsReachCarlaInTimeOrder` (`:81`): enqueue offset 20, then offset 5. Carla must see 5 and then 20.
- `equalOffsetsKeepEnqueueOrder` (`:94`): a note-on and note-off at the same offset keep their order, and both sort
  after an earlier offset.
- `cutStaysBetweenEventsQueuedAroundTheRefusal` (`:109`): this drives the overflow path across three periods. It
  covers exhaustion (the queue fills, enqueue is refused), the emitted-event cap carrying a cut to the next period,
  and a period where the cut sits between an event queued before its refusal (offset 20) and two queued after it
  (offsets 2 and 1). It checks that the cut stays in place, all times are 20 and the array is in time order.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-428.r1/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED (test first, before the fix) | `cmake --build build --target rebuild_cache`, then `cmake --build build --target CarlaMidiHandoffOrderTest -- -j4` | `cmake-2.log`, `build-2.log` | 0, 0 |
| RED | `cd build/tests && ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` ("Totals: 2 passed, 3 failed"; "0% tests passed, 1 tests failed out of 1") | `test-1.log` | 8 (reported by the Sonnet subagent; the log itself shows the failures; the exit codes from the 4b run below are mine) |
| GREEN build | `cmake --build build --target zene carlabase CarlaMidiHandoffOrderTest CarlaMidiHandoffTest MidiHandoffQueueTest CarlaRenderBuffersTest -- -j4` | `build-3.log` | 0 |
| GREEN family | `cd build/tests && ctest -R '^(CarlaMidiHandoffOrderTest\|CarlaMidiHandoffTest\|MidiHandoffQueueTest\|CarlaRenderBuffersTest)$' --output-on-failure` ("100% tests passed out of 4") | `test-2.log` | 0 |
| 4b revert | `git diff -- plugins/CarlaBase/CarlaMidiHandoff.h > $L/fix.patch && git apply -R $L/fix.patch` | `fix.patch` | 0 |
| 4b red build | `cmake --build build --target CarlaMidiHandoffOrderTest -- -j4` | `build-red.log` | 0 |
| 4b red run | `cd build/tests && ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` ("Totals: 2 passed, 3 failed"; all three slots FAIL) | `test-red.log` | 8 |
| 4b reapply | `git apply $L/fix.patch` | | 0 |
| 4b green build | `cmake --build build --target CarlaMidiHandoffOrderTest -- -j4` | `build-green.log` | 0 |
| 4b green run | `cd build/tests && ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` ("100% tests passed out of 1") | `test-green.log` | 0 |
| RT sweep (the header is in `tests/rt-safety-scope.txt`) | `cd build/tests && ctest -R 'RtSafety' --output-on-failure` ("100% tests passed out of 2") | `test-3.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (RESULT: PASS, all 8 rows PASS) | `gates-1.log` | 0 |

## Realtime, compatibility, concurrency

- The only new audio-thread code is the in-place insertion sort and two scalar members. It does not allocate, lock,
  wait or log. A `NativeMidiEvent` (a few bytes) is a local on the stack.
- Saved data, commands, undo and the ControlCommandsSnapshot are untouched. The queue, the overflow accounting and
  the producer side (`enqueue`) are unchanged. Only the order and, after a cut, the time of the events already
  staged in one period change.
- Concurrency: the new state (`m_orderFloor`, `m_floorTime`, `m_events`) belongs to the single consumer and is
  touched only inside `processPeriod` on the render thread. Producers never read it. Local TSan does not run on this
  machine. This is reasoned from the design: the producer/consumer split of `MidiHandoffQueue` is unchanged.

## Self-check

- REAL verdict evidence: `CarlaMidiHandoff.h:76-100` (pre-fix staging in drain order) and `CarlaPluginLV2.cpp:4024-4029` (Carla clamps an out-of-order event late).
- Test fails without the fix and passes with it: `test-red.log` EXIT 8 and `test-green.log` EXIT 0, from the 4b commands above.
- The test is deterministic. It runs one thread, and the offsets are injected through `CarlaMidiHandoff::enqueue(event, offset)`. Queue exhaustion comes from a small fixed `Capacity` (4) and refused enqueues, not from contention. The `process` seam is a capturing lambda. There are no clocks, sleeps, threads or races.
- The fix is at the cause and complete:
  - The ordering is fixed where the staged array is built (`CarlaMidiHandoff.h:129`, `:147`).
  - The only consumer is `Carla.cpp:554`, which is unchanged. The only producer is `Carla.cpp:573` (`enqueue`), which is unchanged.
  - The overflow cut path is a sibling inside the same function, and I changed it consistently (`stageCut`).
  - The VST3 sibling already sorts (`Vst3MidiEvent.cpp:180-190`).
  - No other code builds `NativeMidiEvent` input arrays. A search for `NativeMidiEvent` outside the vendored Carla tree found only the handoff and two host write-back callbacks.
  - `drainMidi` and the other hosts that use it are not changed.
- No collateral damage: no saved data, project format, command or undo path is touched. No limit or check was added, and the capacity and caps are unchanged. Periods whose events already arrive in time order and contain no cut pass through unchanged, because the sort moves nothing. The existing `CarlaMidiHandoffTest`, `MidiHandoffQueueTest` and `CarlaRenderBuffersTest` pass (`test-2.log`, 4/4).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable, the verdict is REAL/FIXED.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-428` gave `RESULT: PASS - submit` with exit 0 (`submit-1.log`).
- No skips: the new test has no `QSKIP` or `QEXPECT_FAIL`.
- Every function has CCN <= 10, and every file is under 500 lines: the gates report complexity and file-length PASS with "no new item in your files". The new test file is about 140 lines.
- Registration: the new test file is in `tests/fork-sources.txt` and `tests/all-sources.txt`, and both gates pass. `CarlaMidiHandoff.h` is already a fork file (`tests/fork-sources.txt:1561`). `tests/CMakeLists.txt` is already listed in `tests/upstream-modifications.txt`.
- Every target that includes the changed header was rebuilt: `carlabase` (Carla.cpp), `CarlaMidiHandoffTest`, `CarlaMidiHandoffOrderTest`, and `zene` (`build-3.log`).
- No src/gui or src/core change, so no screenshot or state-sequence is needed.

Delegation: Sonnet wrote the regression test and its registration and ran the RED build and test. DeepSeek ran the GREEN, 4b and gate commands, but it wrote its logs to a /tmp directory that is not visible from this session. I therefore re-ran every GREEN, 4b and gate command myself into the run's log folder, and only those logs are cited above. Haiku was unavailable this session. I wrote the product fix myself because it is a single-file change of about 40 lines that follows the design.

## Other findings

- `CarlaMidiHandoffTest.cpp` is 541 lines, over the 500-line limit. It was already that long before this change and was not touched.

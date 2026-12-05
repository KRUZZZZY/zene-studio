FIXED

# Cluster 1786 — MIDI events left in the queue keep offsets from the previous block

Verdict: **FIXED** (`plugins/Vst3Effect/Vst3MidiQueue.h`, `plugins/Vst3Effect/Vst3MidiEvent.{h,cpp}`,
regression test `Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart`).

## 1. The finding, checked against the code

REAL. The drain takes at most `capacity = min(scratch.size(), maxEvents)` events per request and
simply stops, leaving the rest in the ring:

- `plugins/Vst3Effect/Vst3MidiEvent.cpp:173-175` — the capacity;
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:178-191` — `while (count < capacity && queue.pop(&midi))`;
  the loop ends with events still queued and nothing rebases them;
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:212-213` — each taken event is delivered at
  `std::clamp(scratch[i].frameOffset, 0, frames)`, i.e. the `frameOffset` it carries;
- `plugins/Vst3Effect/Vst3MidiQueue.h:45` — `frameOffset` is documented as "frames from the start
  of the block", so it is block-relative data that outlives its block;
- `plugins/Vst3Effect/Vst3Host.cpp:651-653` — the single caller drains once per request with
  `kMaxMidiEventsPerBlock - deferred` (< 256 when boundary events are carried);
- `plugins/Vst3Effect/Vst3MidiQueue.h:59,64` — a request takes at most 256 events while the ring
  holds 1024, so "more MIDI queued for one block than the event list takes" is exactly the case
  that leaves leftovers;
- the producer sets the offset from the period position of the note
  (`plugins/Vst3Instrument/Vst3Instrument.cpp:331`, `handleMidiEvent(event, pos, offset)`), so
  a leftover's old offset names a *different* instant one block later: an event pushed at 200 in
  block N reached the plug-in at 200 of block N+1 — a whole block late — and, worse, a note-off
  the next block pushes for the same key at 100 sorted *before* it, so the note never released.
  Both were reproduced: see the RED run in §4 (`Actual (carried.sampleOffset): 100`,
  `Expected (0)`), where the carried note-on is delivered behind the next block's note-off.

## 2. Test matrix (procedure step 3)

| Path | What is driven | Where |
| --- | --- | --- |
| normal | 256 events fit; every event its own block had room for keeps its `frameOffset` (asserted: 10) | same test, `first.getEvent(0, own).sampleOffset == 10` |
| failure | a 257th event, a note-on at 200, is left queued; the next block's note-off for the same key at 100 | same test, `second` list: carried note-on at **0**, fresh note-off at 100 |
| exhaustion | the ring's own bound: 4096 pushes, 3072 refused and counted | `Vst3InstrumentTest::testTheQueueIsBoundedAndCountsWhatItDrops` (passes, §5) |
| reconfiguration | `HostedPlugin::release()` → `MidiQueue::reset()` clears the carried mark | `Vst3MidiQueue.h:228-234`; `Vst3HostTest::testPrepareRejectsInvalidRequests`, `Vst3InstrumentTest::testStateRoundTripsIntoAFreshInstance` (pass) |
| audio thread | one relaxed atomic store per overflowing drain, one relaxed atomic load per pop: no allocation, lock, wait, I/O or log | `Vst3InstrumentTest::testProcessAllocatesNothing` (passes) |
| platform | header-only C++20, no Qt API added, no POSIX path; built here with GCC/Qt 6 (`build-3-family.log`) | this build tree |

## 3. The fix (at the cause)

The queue owns the offsets, so the queue rebases what its own drain could not take:

- `plugins/Vst3Effect/Vst3MidiQueue.h:258` — `std::atomic<std::uint32_t> m_carriedUntil{0}`: the
  ring positions that were still queued when a drain ran out of room.
- `plugins/Vst3Effect/Vst3MidiQueue.h:211-214` — `carryRemainingToNextBlock()` marks them (one
  relaxed store of `m_enqueue`, no lock, no allocation, consumer side only).
- `plugins/Vst3Effect/Vst3MidiQueue.h:186-187` — `pop()` gives a carried event `frameOffset = 0`,
  so it reaches the plug-in at the first frame of the block that finally has room for it (the
  earliest instant that still exists), and stays in FIFO order with the events queued behind it.
- `plugins/Vst3Effect/Vst3MidiQueue.h:237-242` — `isCarried()`, a signed difference so the
  comparison survives the position counter wrapping.
- `plugins/Vst3Effect/Vst3MidiQueue.h:232` — `reset()` clears the mark with the rest.
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:192-196` — the drain marks the queue when it stopped at
  its capacity. A drain that emptied the queue marks an empty range (`m_carriedUntil ==
  m_dequeue`), so nothing is rebased on the ordinary path.
- `plugins/Vst3Effect/Vst3MidiEvent.h:69-78` — the drain's contract now says *where* leftovers
  arrive.

Why this and not a dropped-event counter: a leftover note-off must not be dropped (stuck note) and
its true time no longer exists, so the earliest remaining instant is the next block's first frame.
A block-identity stamp on every event would need the producers to know the block serial and would
misclassify an event pushed while the drain runs; marking only when the drain actually overflowed
needs no cross-thread protocol.

## 4. Commands and exit codes (all logs in the run's log folder)

RED — product patch reversed:

```
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1786
git diff -- plugins/Vst3Effect/Vst3MidiQueue.h plugins/Vst3Effect/Vst3MidiEvent.cpp plugins/Vst3Effect/Vst3MidiEvent.h > /home/kruzzzzy/.config/kads/zene/state/runs/1786.r1/logs/fix.patch   # DIFF_EXIT=0 (110 lines)
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/1786.r1/logs/fix.patch                                     # APPLY_R_EXIT=0
cmake --build build --target Vst3HostTest -j4 > .../logs/build-1-red.log 2>&1                                       # EXIT=0
cd build/tests && ctest -R Vst3HostTest --output-on-failure > .../logs/test-1-red.log 2>&1                          # EXIT=8
```

`test-1-red.log`:

```
FAIL!  : lmms::vst3::Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart() Compared values are not the same
   Actual   (carried.sampleOffset): 100
   Expected (0)                   : 0
   Loc: [../../tests/src/plugins/Vst3HostTest.cpp(632)]
Totals: 25 passed, 1 failed, 0 skipped, 0 blacklisted, 70ms
```

GREEN — patch restored:

```
git apply .../logs/fix.patch                                                                                        # APPLY_EXIT=0
cmake --build build --target Vst3HostTest -j4 > .../logs/build-2-green.log 2>&1                                     # EXIT=0
cd build/tests && ctest -R Vst3HostTest --output-on-failure > .../logs/test-2-green.log 2>&1                        # EXIT=0
```

`test-2-green.log`: `1/1 Test #888: Vst3HostTest ... Passed`, `100% tests passed out of 1`.

Family (the header is included by `Vst3HostInternals.h`, `Vst3MidiEvent.h`, `Vst3MidiMapping.h`,
so every target that compiles them was rebuilt):

```
cmake --build build --target zene Vst3BusMapTest Vst3ChunkProbeTest Vst3EditorTest Vst3EffectIntegrationTest \
  Vst3HostTest Vst3InstrumentFixtureProbe Vst3InstrumentIntegrationTest Vst3InstrumentTest -j4 > .../logs/build-3-family.log 2>&1   # EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure > .../logs/test-3-family.log 2>&1                               # EXIT=0
```

`test-3-family.log`: 8/8 passed (`Vst3BusMapTest`, `Vst3HostTest`, `Vst3ChunkProbeTest`,
`Vst3EffectIntegrationTest`, `Vst3EditorTest`, `Vst3InstrumentFixtureProbe`, `Vst3InstrumentTest`,
`Vst3InstrumentIntegrationTest`).

Gates (procedure step 5):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1786 > .../logs/feature-check-1.log 2>&1   # EXIT=0
```

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## 5. Self-check

ASK — *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
Answered in §4: reversed patch → `ctest -R Vst3HostTest` **EXIT=8** with
`Actual (carried.sampleOffset): 100 / Expected (0)`; restored patch → **EXIT=0**. Both runs are in
`test-1-red.log` / `test-2-green.log`, with their builds in `build-1-red.log` /
`build-2-green.log` (both EXIT=0).

ASK — *The test is deterministic: no wall-clock timing, sleeps or races.*
`tests/src/plugins/Vst3HostTest.cpp:601-639` builds a `MidiQueue` on one thread, pushes a fixed
257 events with fixed frame offsets (10 and 200), calls `drainMidiIntoEventList` twice with
`Frames = TestFrames` (256) and compares returned counts and `Event::sampleOffset` values. No
thread, no clock, no sleep, no random, no plugin process: the same input always gives the same
events. The seam is the drain's own arguments — the frames value and the queued offsets are
injected by the test.

ASK — *The fix is at the cause and complete: every caller and sibling checked.*
Callers of `drainMidiIntoEventList`: one, `plugins/Vst3Effect/Vst3Host.cpp:651`. Callers of
`MidiQueue::pop`: `Vst3MidiEvent.cpp:178` (the drain) and `plugins/AuEffect/AuHost.cpp:225-228`,
which drains the queue with no capacity bound and therefore never calls
`carryRemainingToNextBlock()` — it is untouched by the change (and is macOS-only, not built here).
Callers of `MidiQueue::reset`: `HostedPlugin::release()` (`Vst3Host.cpp:577`), which clears the new
mark. The CLAP lane has an analogous queue but a different class
(`plugins/ClapEffect/ClapNoteQueue.h`) and its own drain
(`plugins/ClapEffect/ClapHostNotes.cpp:300-309`): not this file, listed under Other findings.

ASK — *No collateral damage: old projects load as before, and no limit hits other callers.*
Nothing in save or load changed (no serialization, no model, no command, no undo). The rebase
happens only for events that were still queued when a drain reached its capacity; a drain that
emptied the queue marks an empty range. The test asserts both sides: events its own block had room
for keep their frame (10), the fresh next-block event keeps its frame (100), only the leftover is
rebased (0). The ring's own full-queue limit (`kMidiQueueCapacity`, 1024) is unchanged, and its
test (`Vst3InstrumentTest::testTheQueueIsBoundedAndCountsWhatItDrops`) passes. `Vst3EffectIntegrationTest`
and `Vst3InstrumentIntegrationTest`, which render through the whole product, pass.

ASK — *If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.*
Not applicable: the verdict is FIXED and the defect is reproduced in §4.

Realtime and undo (DoD item 5): the only work added to the audio path is one relaxed atomic store
in an overflowing drain and one relaxed atomic load per pop; no allocation, free, lock, wait or
log, and `Vst3InstrumentTest::testProcessAllocatesNothing` passes. No undo step, no control
command, no `ControlCommandsSnapshot` change.

## Other findings

- `plugins/ClapEffect/ClapHostNotes.cpp:300-309` (`drainNoteQueue`) has the same shape: it stops at
  `kMaxNoteEventsPerBlock` and leaves the rest queued with block-relative offsets. Different queue
  class, different lane — not changed here.
- `plugins/Vst3Effect/Vst3Host.cpp:650-653` already subtracts carried boundary events from the
  drain's room; with a sustained supply above 256 events per block, the carried events can no
  longer fit the event list and stay carried — bounded and lossless, but a block of overflow now
  costs a block of latency for the excess. Counted nowhere; no control surface exposes it.

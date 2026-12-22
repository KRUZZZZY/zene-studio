FALSE-POSITIVE

# Cluster new-p15-121 - a late producer's event cannot be ordered ahead of a JACK buffer already written

## Finding and decision

The finding says `drainByFrame` (`include/MidiJackOutSchedule.h:63`) only sorts the batch it pops, so a producer that reads an earlier cycle number, pauses, and enqueues after a later-cycle message was drained and sent can put older-cycle MIDI after newer-cycle MIDI on the wire.

Half of that is a true description of the code and no defect: the sort is over the batch **by construction** - the queue pops in insertion order (`include/MpscQueue.h:75-85`), the port buffer is cleared at the top of each callback (`src/core/midi/MidiJack.cpp:263`), and a message that is not yet in the queue cannot be placed in a buffer that was already handed to JACK. The other half - an event that lands after its cycle's buffer was written - is the documented contract (`include/MidiJackOutSchedule.h:34-35`: "If an event is deferred past its cycle, it is written at frame 0 of the current cycle") and is delivery lateness of a producer that missed its realtime deadline, not an ordering defect this code can fix. Both suggested fixes are wrong or cost every user a period of latency, see below.

Verdict: **FALSE-POSITIVE**. No product file is changed by this unit.

## What the code does (evidence seen this session)

| Where | What it shows |
|---|---|
| `include/MidiJackOutSchedule.h:34-35` | The intended contract: a deferred event "is written at frame 0 of the current cycle". |
| `include/MidiJackOutSchedule.h:44-50` | `OutMessage` carries `frame` **and** the source `cycle` (`:49`). |
| `include/MidiJackOutSchedule.h:59-77` | `drainByFrame` insertion-sorts the batch by `(cycle, frame)` (`:66-72`), stably, so an older-cycle message is never written after a newer-cycle one **in the same buffer**. |
| `include/MidiJackOutSchedule.h:86-90` | `cycleFrame(message, cycle, nframes)` puts an overdue message at frame 0 - the earliest position the buffer has. |
| `src/core/midi/MidiJack.cpp:240` then `:242` | The source cycle is read three statements before `m_outQueue.push(message)`; there is no earlier read to make the stamp stale. |
| `src/core/midi/MidiJack.cpp:252-276` | One drain per callback (`:264`), messages written in list order (`:265-273`), then the cycle counter advances (`:275`). |
| `include/MidiJack.h:121-128` | Bounded queue (1024), the atomic cycle counter (`:126`), the 256-entry batch (`:128`). |
| `tests/src/core/MidiJackOutScheduleTest.cpp:106-122` | Senders on several threads legitimately queue a frame-300 event before a frame-20 one; the frame sort is what keeps `jack_midi_event_write` monotonic. |
| `tests/src/core/MidiJackOutScheduleTest.cpp:139-155` | `deferredMessagesKeepTheirCycleOrder`: an overdue cycle-4 event is written **before** a cycle-5 event that is in the same batch. |
| `tests/src/core/MidiJackOutScheduleTest.cpp:124-137` | `aFullCycleLeavesTheRestQueued`: the batch limit and its leftovers are intended behaviour. |

## Reproduction (product header unchanged, injected cycles and frames)

`logs/repro-1.cpp` compiles the real `include/MidiJackOutSchedule.h` against a fixed FIFO and replays the finding's sequence; no threads, no sleeps, no wall clock.

```
--- Scenario 1: the finding (stamp read in cycle 5, enqueue after cycle 6 was written)
cycle 6 (callback cycle 6, nframes 256) drained 1 message(s)
    wire: key 61, stamped cycle 6 frame 40, written at frame 40
cycle 7 (callback cycle 7, nframes 256) drained 1 message(s)
    wire: key 60, stamped cycle 5 frame 200, written at frame 0
cycle 8 (queue must be empty) (callback cycle 8, nframes 256) drained 0 message(s)
--- Scenario 2: both messages queued before the callback (one batch)
cycle 6 (callback cycle 6, nframes 256) drained 2 message(s)
    wire: key 60, stamped cycle 5 frame 200, written at frame 0
    wire: key 61, stamped cycle 6 frame 40, written at frame 40
--- Scenario 3: capacity split (MaxOutPerCycle), older cycle behind a newer one
cycle 6 capacity 1 drained 1: key 61 written at frame 40
cycle 7 capacity 1 drained 1: key 60 written at frame 0
```

Scenario 1 is exactly the finding's sequence, and it is what the code intends: the cycle-5 message did not exist in any queue when cycle 6's buffer was written, so it goes out in the next buffer at frame 0 - the first slot of that buffer, before every other event of it. Scenario 2, where both are visible to one callback, is ordered by source cycle regardless of insertion order (`key 60` first), which is what `deferredMessagesKeepTheirCycleOrder` pins. Scenario 3 is the bounded batch, discussed below.

## Why the surviving case is not a defect

1. **Nothing is reordered among visible messages.** Every buffer is written non-decreasing in `(cycle, frame)`, so no buffer can carry an older-cycle event after a newer-cycle one; the sort key is stable, so a note-off/note-on pair at one frame keeps its order.
2. **The window is three statements, not a design gap.** `MidiJack::processOutEventAt` loads `m_outCycleId` at `src/core/midi/MidiJack.cpp:240` and pushes at `:242`. For the reported order the producer thread must be descheduled for a whole JACK callback period (>5 ms at 48 kHz/256) inside that window. That is a missed realtime deadline on the producer, and the event is then late by the same amount; the port sends it as soon as it exists.
3. **A written buffer cannot be rewritten.** Once `jack_midi_event_write` has filled cycle 6's buffer, no ordering key, sort or stamp can put the cycle-5 event before it. The only way to "fix" the reported sequence is to delay cycle 6's buffer until every producer has certainly finished - see 5.
4. **The finding's first fix is wrong here.** "Make the event ordering key consistent with queue insertion order" contradicts JACK's own contract: `src/3rdparty/jack2/common/jack/midiport.h:160-162` - "Events must be written in order, sorted by their sample offsets. JACK will not sort the events for you, and will refuse to store out-of-order events." Ordering a cycle's messages by insertion order would let a frame-300 event precede a frame-20 one and JACK would refuse it, dropping the message (`src/core/midi/MidiJack.cpp:269-272` counts the drop). The frame order is why the sort exists (`include/MidiJackOutSchedule.h:36-37`).
5. **The second fix is a product trade-off, not a repair.** Holding each cycle's messages for one callback would make the reported case land in one buffer and close it - at the cost of one whole period of extra latency on **every** JACK MIDI-out message (5.8 ms at 48 kHz/256, 11.6 ms at 44.1 kHz/512), and it does not close the class: a producer preempted for two periods still lands after a newer-cycle buffer. Whether live MIDI out should pay a period of latency to narrow a preemption window of a few instructions is an owner decision; it is not something this fix may choose silently, and the documented contract already answers it the other way.
6. **The bounded batch is a separate, intended limit.** When more than `MaxOutPerCycle` (256, `include/MidiJackOutSchedule.h:53`) messages are queued, the batch takes the first 256 in insertion order, so an older-cycle message behind a newer one can go out a cycle later (scenario 3). That is inherent to fixed storage - the consumer cannot re-sort across a pop boundary without unbounded buffering or a lock - it is capped by the queue (1024 entries, `include/MidiJack.h:123`), and it is pinned by `aFullCycleLeavesTheRestQueued` (`tests/src/core/MidiJackOutScheduleTest.cpp:124-137`). It also needs a burst of more than 256 messages in one cycle, not a late producer.

## Not ALREADY-FIXED, and why

`git show cdfab75a5a` (cluster new-p10-233, EXIT 0) added the source-cycle field, the cycle-then-frame sort and the frame-0 rule; that is what makes scenario 2 correct. The finding's own sentence about the batch boundary is still true of the current code, so claiming "already fixed" would credit that commit with more than it did. The verdict here is about the defect: the remaining case is not one.

## Callers and siblings checked

- `drainByFrame` has one product caller: `src/core/midi/MidiJack.cpp:264`. No other call site, no other template instantiation in product code (the tests instantiate it with `MpscQueue`).
- The queue's producers both reach `MidiJack::processOutEventAt`: the render/audio thread through `MidiPort::processOutEvent` (`src/core/midi/MidiPort.cpp:222`) and the off-audio sender through `MidiClient::sendFromNonAudioThread` (`src/core/MidiClient.cpp:50`). Both are covered by the stamp/push pair above; neither adds an earlier cycle read.
- Sibling midi clients with their own out path, checked for the same pattern: `MidiAlsaSeq::processOutEventAt` (`src/core/midi/MidiAlsaSeq.cpp:348-362`) schedules by absolute due time on the ALSA sequencer queue and has no batch sort; `MidiAlsaRaw::processOutEvent` (`src/core/midi/MidiAlsaRaw.cpp:256-278`) writes in queue order with no timestamps; `MidiApple::processOutEvent` (`src/core/midi/MidiApple.cpp:67-69`) is macOS-only. There is no shared cycle/ordering key to keep consistent across them, and none of them can reorder an event that arrives after its due time either.

## Test matrix (nothing edited: this records what the behaviour is and what covers it)

| Path | Covered by | State |
|---|---|---|
| Normal: messages of one cycle in frame order | `messagesAreOrderedByFrameStably` (`MidiJackOutScheduleTest.cpp:106-122`) | passes |
| Failure/late: overdue event combined with a newer cycle in one batch | `deferredMessagesKeepTheirCycleOrder` (`:139-155`) | passes |
| Exhaustion: more than one batch queued | `aFullCycleLeavesTheRestQueued` (`:124-137`) | passes |
| Reconfiguration: none exists - the queue, batch and counter live with the client (`include/MidiJack.h:121-128`), no setting | - | n/a |
| Audio thread: no allocation, lock, wait or log added (no code changed) | `src/core/midi/MidiJack.cpp:252-276` unchanged | n/a |
| Platforms: JACK only (`LMMS_HAVE_JACK`); `MidiJackOutSchedule.h` is included by `MidiJack.cpp` and its test only, nothing Windows/macOS-specific is touched | build of the four tests below | passes |

## Commands and exit codes (this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-121.r1/logs/`.

| Step | Exact command | EXIT | Evidence |
|---|---|---:|---|
| Build the reproduction | `g++ -std=c++20 -Wall -Wextra -I include -o $TMPDIR/repro-new-p15-121/repro <logs>/repro-1.cpp` | 0 | `logs/repro-build-1.log` |
| Run it | `$TMPDIR/repro-new-p15-121/repro` | 0 (RUN_EXIT) | `logs/repro-1.log`, quoted above |
| Earlier fix, for the record | `git show cdfab75a5a -- include/MidiJackOutSchedule.h src/core/midi/MidiJack.cpp include/MidiJack.h` | 0 | cycle field + cycle-then-frame sort |
| Build the test family | `cmake --build build -j4 --target MidiJackOutScheduleTest MidiOutQueueTest MidiOutTimingTest MpscQueueTest` | 0 | `logs/build-2.log` (`logs/build-1.log` is the same build first run) |
| Run the family, from `build/tests` | `ctest -R 'MidiJackOutScheduleTest\|MidiOutQueueTest\|MpscQueueTest\|MidiOutTimingTest' --output-on-failure` | 0 | `logs/test-2.log`: 4/4 passed. `logs/test-1.log` is an earlier run in which the four binaries were not built yet ("Not Run") - that is why they were built |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log`: every row PASS |

## Self-check

- **Regression test fails without the product change and passes with it.** There is no product change: this unit's verdict is FALSE-POSITIVE, so a red/green pair cannot exist. What was run: the four-test family above (EXIT 0) and the replay harness, which shows the code doing what its contract says. A test asserting the opposite (that a message arriving after its cycle's buffer was written is placed in that buffer) cannot be written against this design.
- **Deterministic test.** The replay harness injects the cycles (5, 6, 7) and frames (200, 40) into a fixed FIFO; one thread, no sleeps, no clock. The product tests use fixed `MpscQueue` values the same way.
- **Fix at the cause and complete.** No fix was made and no caller changed. Checked: the single `drainByFrame` caller (`MidiJack.cpp:264`), both producers of the queue (`MidiPort.cpp:222`, `MidiClient.cpp:50`), and the sibling clients (`MidiAlsaSeq.cpp:348-362`, `MidiAlsaRaw.cpp:256-278`, `MidiApple.cpp:67-69`) - none of them can order an event ahead of a buffer already written either.
- **No collateral damage.** The branch's product code is byte-identical to its base; only this report is added, so no project, save file, limit or check changes behaviour. `feature_check.py` reports "0 changed files" for product paths (EXIT 0).
- **FALSE-POSITIVE evidence.** `include/MidiJackOutSchedule.h:34-35` (contract), `:59-77` (cycle-then-frame, stable), `:86-90` (overdue at frame 0), `src/core/midi/MidiJack.cpp:240-242` (stamp taken immediately before the push), `:252-276` (one drain per callback, then the counter advances), and `src/3rdparty/jack2/common/jack/midiport.h:160-162` (JACK refuses out-of-order sample offsets, so insertion order cannot be the key).

## Other findings

- `drainByFrame` is an insertion sort, so a full batch of 256 messages costs up to ~32k moves on the JACK callback thread (`include/MidiJackOutSchedule.h:59-77`). Pre-existing, unrelated to this finding, not touched; a patrol item if the realtime budget of the callback is ever measured.
- The bounded batch can split one cycle's messages (scenario 3 above). Bounded by the 256-message batch and the 1024-entry queue, and pinned by `aFullCycleLeavesTheRestQueued`; not changed.
- `MidiApple::processOutEvent` (`src/core/midi/MidiApple.cpp:67-69`) calls `qDebug` per event on the send path, which is fed from the audio thread. macOS-only code that cannot be built or verified on this Linux box; listed for the patrol, not changed here.
- `MidiJackOutScheduleTest.cpp:97-104` (`quitFlagIsAtomic`) already contained a `QSKIP` for a build without JACK before this unit; it was not touched.
- TSan does not run on this box, so the race reasoning above is by inspection of the load/push window, as the brief instructs.

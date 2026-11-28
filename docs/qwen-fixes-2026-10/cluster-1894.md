FIXED

# Cluster 1894 — Preparing can race with the live MIDI producer while resetting the queue

## Decision: REAL

- `plugins/ClapEffect/ClapNoteQueue.h:121-136` documents the note queue as multi-producer: the audio
  thread (a NotePlayHandle's events) and the MIDI/GUI thread (live input).
- The old `NoteQueue::reset()` (`ClapNoteQueue.h:179-193` before this change) stored a fresh sequence into
  every cell and zeroed `m_enqueue`/`m_dequeue` with plain relaxed stores. Its contract excluded only the
  consumer ("only while the audio thread cannot be popping").
- `HostedPlugin::prepare()` (`plugins/ClapEffect/ClapHostLifecycle.cpp:81-86`) calls it. The re-prepare paths
  `ClapInstrument::reprepare()` (`plugins/ClapInstrument/ClapInstrument.cpp:216-245`) and
  `ClapEffect::reprepare()` (`plugins/ClapEffect/ClapEffect.cpp:153-166`) hold only
  `AudioEngine::requestChangeInModel()` (`src/core/AudioEngine.cpp:1983-1996`, a mutex the render thread
  takes). That stops the consumer.
- Live MIDI does not take that mutex. `InstrumentTrack::processInEvent` (`src/tracks/InstrumentTrack.cpp:585-593`
  key pressure through `NotePlayHandle::setVolume`, and `:657-663` the default case for channel pressure and
  other events) calls `ClapInstrument::handleMidiEvent` (`plugins/ClapInstrument/ClapInstrument.cpp:255-299`,
  whose comment says "the MIDI/GUI thread for live input"). That reaches `HostedPlugin::pushNote`
  (`plugins/ClapEffect/ClapHostNotes.cpp:126-145`), then `noteQueue.push()`, from the MIDI thread at the
  same time as `reset()`.
- The bad interleaving: a producer claims slot p (CAS on `m_enqueue`), then `reset()` rewrites the cells
  and indices, then the producer publishes `sequence = p+1`. Slot p is then a lap out of step with the
  indices:
  - A later push lands in front of the in-flight event, so the order is wrong.
  - Once the consumer passes slot p, the next push at that position sees `sequence - position > 0` forever.
    `claim()` re-reads `m_enqueue` in an unbounded loop, so the producer spins on the audio or MIDI thread.
- The VST3 sibling already handles this. `plugins/Vst3Effect/Vst3Host.cpp:574-577` turns `midiEnabled` off
  and waits for `midiProducers` to reach 0 before `midiQueue.reset()`. The CLAP host had no equivalent.


## Round 2 (reviewer send-back)

The reviewer showed that the round-1 `reset()` could leave a completed push queued:
- Producer 1 has reserved slot 0 but not yet published it.
- Producer 2's push completes in slot 1.
- `reset()` drains, but stops at the unpublished slot 0.
- Producer 1 publishes, and the re-prepared plug-in gets the pre-reset event in slot 1
  (`build/qa1894_gap`: `Pre-reset completed event delivered: key=62`).

That is a real gap, and round 2 closes it.

## Fix (at the cause)

The cause is that `NoteQueue::reset()` (`plugins/ClapEffect/ClapNoteQueue.h`) has to forget queued events
while producers may still be writing to the ring. Round 1 made it drain through `pop()` instead of rewriting
the cells. Round 2 adds a **horizon**:
- `reset()` snapshots `m_enqueue` into `m_discardEnd`, the end of every position claimed so far, and sets
  `m_discarding` while `m_dequeue` has not reached it.
- `pop()` dequeues as before. While `m_discarding` is set, each slot it takes (all of them lie before the
  horizon) is thrown away, and discarding stops the moment `m_dequeue` reaches `m_discardEnd`.
- So every push that claimed its slot before `reset()` is forgotten, whenever it publishes. That covers a
  completed push behind a reserved slot (the reviewer's case) and the reserved slot's own late event.
- A push that claims after the snapshot is not held back. The one exception is a push that lands while
  `reset()`'s own drain loop runs: the drain may take it, which is allowed because it overlaps the reset.

Ring integrity:
- The consumer still follows the per-slot protocol exactly.
- It never skips a slot and never writes a producer's slot or index, so the round-1 problem cannot come
  back (a slot a lap out of step, a producer spinning forever).
- `m_discardEnd` and `m_discarding` are consumer-only plain fields. Like `m_handedOut`, they pass between
  `reset()` (main thread, consumer excluded) and the audio thread through the engine change mutex.

Realtime:
- `pop()` gains one branch on a plain bool and one relaxed load of the consumer's own index.
- Its loop is bounded: at most a ring's worth (1024) of claimed positions lie behind the horizon.
- No allocation, lock, wait or log. `push()` is unchanged.

The `prepare()` comment (`ClapHostLifecycle.cpp:81-86`, round 1) names the live producer. The test seam
from round 1 is unchanged: `claim()`/`publish()` and `friend struct NoteQueueTestAccess`.

## Regression tests (`tests/src/plugins/ClapNoteQueueTest.cpp`)

Both are deterministic, with no threads or timing. The seam calls a producer's claim and publish
separately, so `reset()` lands between them every run.
- **New: `resetForgetsACompletedPushBehindAReservedSlot`** (the reviewer's sequence).
  1. Claim slot 0.
  2. Push key 62, which completes in slot 1.
  3. `reset()`.
  4. Publish key 61 into slot 0.
  5. Push key 63.

  Expected: 62 and 61 are never delivered, delivered == [63], and the ring is then an ordinary FIFO again.
  With the round-1 code it fails at `ClapNoteQueueTest.cpp:301` (`countOf(..., 62)`: Actual 1, Expected 0).
- **Kept: `resetWithAPushInFlightKeepsTheRing`** (round 1). The scenario and the ring-integrity checks are
  unchanged.
  - One expectation changed. The in-flight event (key 61) claimed its slot before the reset, so under the
    horizon contract it is forgotten. The expected delivery is now [62] instead of [61, 62].
  - Its push overlaps the reset, so either outcome is valid. "Every push claimed before the reset is
    forgotten" is the one rule that also satisfies the reviewer's case, because a slot-order consumer cannot
    keep slot 0 and drop slot 1 without recording per-slot state.
  - It still fails on the original bug ([62, 61]) and on the round-1 code (`:272`, size Actual 2, Expected 1).

## Commands and EXIT codes, round 2 (logs in /home/kruzzzzy/.config/kads/zene/state/runs/1894.r2/logs)

RED: the round-1 product code at HEAD, with the new and updated tests:
```
cmake --build build --target ClapNoteQueueTest -j4 > logs/01-build-red.log 2>&1      EXIT=0
(build/tests) ctest -R ClapNoteQueueTest --output-on-failure > logs/02-ctest-red.log 2>&1    EXIT=8  (8 passed, 2 failed)
(build/tests) ./ClapNoteQueueTest resetForgetsACompletedPushBehindAReservedSlot > logs/03-test-red-new.log 2>&1   EXIT=1
   Actual (countOf(delivered, kNoteOn, 0, 62)): 1   Expected (0): 0   Loc: ClapNoteQueueTest.cpp(301)
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/04-test-red-old.log 2>&1   EXIT=1
   Actual (delivered.size()): 2   Expected (std::size_t{1}): 1   Loc: ClapNoteQueueTest.cpp(272)
```
GREEN, rebuilding every target that includes `ClapNoteQueue.h`:
```
cmake --build build -j4 --target zene ClapBusMapTest ClapEffectIntegrationTest ClapHostTest ClapInstrumentViewTest ClapLoaderErrorTest ClapNoteQueueTest ClapTestInstrumentUnitTest clap-test-* clapeffect clapinstrument fake_host_clapeffect > logs/05-build-green.log 2>&1   EXIT=0
(build/tests) ./ClapNoteQueueTest > logs/06-test-green-all-functions.log 2>&1      EXIT=0  (Totals: 10 passed, 0 failed)
(build/tests) ctest -R Clap --output-on-failure > logs/07-ctest-clap-green.log 2>&1   EXIT=0  (100% tests passed out of 9)
```
Step 4b. The tests were staged first, so `fix.patch` is only the round-2 `ClapNoteQueue.h` change:
```
git diff -- plugins/ClapEffect/ClapNoteQueue.h > logs/fix.patch      EXIT=0 (67 lines)
git apply -R logs/fix.patch                                          EXIT=0
cmake --build build -j4 --target ClapNoteQueueTest clapeffect clapinstrument > logs/08-build-reverted.log 2>&1   EXIT=0
(build/tests) ./ClapNoteQueueTest resetForgetsACompletedPushBehindAReservedSlot > logs/09-test-reverted-new.log 2>&1   EXIT=1  (Actual 1, Expected 0 at :301)
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/10-test-reverted-old.log 2>&1   EXIT=1  (Actual 2, Expected 1 at :272)
git apply logs/fix.patch                                             EXIT=0
cmake --build build -j4 --target ClapNoteQueueTest clapeffect clapinstrument > logs/11-build-reapplied.log 2>&1  EXIT=0
(build/tests) ./ClapNoteQueueTest resetForgetsACompletedPushBehindAReservedSlot > logs/12-test-reapplied-new.log 2>&1   EXIT=0  (Totals: 3 passed, 0 failed)
(build/tests) ./ClapNoteQueueTest resetWithAPushInFlightKeepsTheRing > logs/13-test-reapplied-old.log 2>&1   EXIT=0  (Totals: 3 passed, 0 failed)
```
The round-1 red/green record (logs in `runs/1894.r1/logs`, files 01-13) stays valid for the original bug.
Round 1's test failed on the pre-fix code with delivered [62, 61].

## Gates

The one-command gate script is refused by the lane guard before it prints its table. This is an
environment limit, not caused by this change:
```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/14-feature-check.log 2>&1   EXIT=1
  bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
```
I did not work around the guard. Instead I ran each gate the script wraps on its own, from the worktree,
unpiped, with the round-2 code and this report in place:
```
bash tests/fork-sources-gate.sh            > logs/15-gate-fork-sources.log 2>&1            EXIT=0
bash tests/all-sources-reproduce.sh        > logs/16-gate-all-sources.log 2>&1             EXIT=0
bash tests/no-upstream-regression-gate.sh  > logs/17-gate-no-upstream-regression.log 2>&1  EXIT=0
tests/scripted/check-namespace             > logs/18-gate-check-namespace.log 2>&1         EXIT=0
python3 tests/doc-figures-gate.py          > logs/20-gate-doc-figures.log 2>&1             EXIT=0
bash tests/no-tautology-gate.sh            > logs/19-gate-no-tautology.log 2>&1            EXIT=0
bash tests/file-length-gate.sh --check     > logs/22-gate-file-length.log 2>&1             EXIT=0  ("PASS (check mode: no regressions; baseline not written)")
bash tests/complexity-gate.sh --check      > logs/21-gate-complexity.log 2>&1              EXIT=2  ("complexity-gate: lizard is not installed")
```
The complexity gate measures nothing on this machine because lizard is not installed, and I did not install
it, so that row is unverified. A hand count of the CCN of each new or changed function:
- `pop` is 3 (while, if).
- `reset` is 3 (for with `&&`).
- `claim` is 5 (round 1, the old `enqueue` loop), `publish` 1 and `enqueue` 2.
- Both test functions have no branches; lizard treats QVERIFY/QCOMPARE as calls.

All are at most 10. File lengths are well under 500: `ClapNoteQueue.h` is 379 lines and
`ClapNoteQueueTest.cpp` is 319, and the file-length gate lists neither.

## Registration

All three changed files are fork files that are already registered. `tests/fork-sources.txt:1525` lists
`ClapHostLifecycle.cpp`, `:1531` lists `ClapNoteQueue.h` and `:4139` lists `ClapNoteQueueTest.cpp`. No
inherited file changed, so `tests/upstream-modifications.txt` is untouched.


## Concurrency note

TSan does not run on this machine. The argument is from the design:
- `reset()` and `pop()` both act as the single consumer, never at the same time: the engine change mutex
  excludes the audio thread during a re-prepare, and the play handle does not exist yet at construction.
- Producers only run `claim()`/`publish()`, which the consumer side never overrides.
- The horizon is read from `m_enqueue` with acquire. A push whose CAS happens-before `reset()` is therefore
  below the horizon (atomic coherence on `m_enqueue`).
- A push concurrent with `reset()` may land on either side, which is linearizable either way.

Delegation: Haiku ran the round-2 RED build and tests (01-04), then the GREEN build of all CLAP targets,
`ctest -R Clap` and the 4b revert/reapply sequence (05-13). I re-ran `feature_check.py` and the individual gates myself (logs 14-22), because each is a single short command.
I wrote the fix (about 20 lines in one header) and the test (about 40 lines, next to the round-1 test, with
the files already open) myself, because briefing Sonnet would have cost about as much. I used no Sonnet
start this session.

## Self-check

- **The test fails with the product change reverted and passes with it.** Yes, both tests. With
  `git apply -R logs/fix.patch` (EXIT=0) and a rebuild (EXIT=0),
  `resetForgetsACompletedPushBehindAReservedSlot` gives EXIT=1 (log 09) and
  `resetWithAPushInFlightKeepsTheRing` gives EXIT=1 (log 10). After `git apply logs/fix.patch` (EXIT=0) and a
  rebuild (EXIT=0), they give EXIT=0 and EXIT=0 (logs 12 and 13).
- **The tests are deterministic.** They use no threads, sleeps or timing. The seam is
  `friend struct NoteQueueTestAccess` (`ClapNoteQueue.h`, defined in the test), which calls a producer's
  private `claim()` and `publish()` one at a time, so the reserved slot, the completed push and the reset
  happen in a fixed order.
- **The fix is at the cause and complete.** The change is inside `NoteQueue::reset()` and `pop()`, so it
  covers every caller:
  - `noteQueue.reset()` has one caller, `HostedPlugin::prepare()` (`ClapHostLifecycle.cpp:86`).
  - `prepare()` is reached from the `ClapInstrument`/`ClapEffect` constructors (before any play handle) and
    from both `reprepare()` paths under `requestChangeInModel()`.
  - `pop()` has one caller, `Impl::drainNoteQueue` (`ClapHostNotes.cpp:299-311`, audio thread). Its bounded
    `count < kMaxNoteEventsPerBlock` loop is unaffected, because discarded events do not count toward a block.
  - Producers (`pushNote`, `ClapHostNotes.cpp:126-145`) are unchanged.
  - Sibling: the VST3 queue quiesces its producers before `midiQueue.reset()` (`Vst3Host.cpp:574-577`), so
    it has no equivalent gap.
  - Deferred releases set before the reset are handed out and discarded by `reset()`'s drain, as before.
    The existing `resetForgetsDeferredRelease` passes (log 06, 10/10).
- **No collateral damage.** The note queue is runtime-only and never saved, so project loading cannot
  change.
  - Without a `reset()`, `m_discarding` stays false and `pop()` behaves exactly as before. All 8 older
    ClapNoteQueueTest functions pass, and so does the CLAP family (9/9, log 07).
  - `kResetDrainBound` limits only the main-thread drain and rejects nothing.
  - The horizon never drops an event claimed after the reset finished.
- **ALREADY-FIXED or FALSE-POSITIVE.** Not applicable; the verdict is FIXED (REAL, see "Decision").
- **Gates (the feature_check.py row).** See "Gates". The script is refused by the lane guard before it
  prints its table, so I ran each gate it wraps on its own.

## Other findings

- `feature_check.py` cannot complete in this lane. Its baseline step runs
  `git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach <base>`, and the
  lane's bunny-guard refuses it (round 1: `runs/1894.r1/logs/12` and `13`; round 2:
  `runs/1894.r2/logs/14-feature-check.log`; EXIT=1, exit status 97). This affects every lane whose base has no cached listing.

FIXED

# Cluster 1786 — MIDI events left in the queue keep offsets from the previous block

Verdict: **FIXED**. Product: `plugins/Vst3Effect/Vst3MidiQueue.h`, `plugins/Vst3Effect/Vst3MidiEvent.{h,cpp}`.
Regression tests: `Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart` (the
overflow) and `Vst3HostTest::testMidiCarryIsConsumedExactlyOverManyQueuePositions` (round 2: the
mark is a count that cannot go stale or wrap, and a never-marked queue keeps its offsets).

## 1. The finding, checked against the code

REAL. The drain takes at most `capacity = min(scratch.size(), maxEvents)` events per request and
stops, leaving the rest in the ring:

- `plugins/Vst3Effect/Vst3MidiEvent.cpp:182-184` — the capacity;
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:186-200` — `while (count < capacity && queue.pop(&midi))`;
  the loop ends with events still queued and nothing rebases them;
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:219` — a taken event is delivered at
  `std::clamp(scratch[i].frameOffset, 0, frames)`, i.e. the `frameOffset` it carries;
- `plugins/Vst3Effect/Vst3MidiQueue.h:45` — `frameOffset` is "frames from the start of the block",
  so it is block-relative data that outlives its block;
- `plugins/Vst3Effect/Vst3Host.cpp:651-653` — the only caller drains once per request with
  `kMaxMidiEventsPerBlock - deferred` (< 256 when boundary events are carried);
- `plugins/Vst3Effect/Vst3MidiQueue.h:59,64` — a request takes at most 256 events while the ring
  holds 1024, so "more MIDI queued for one block than the event list takes" is exactly the case
  that leaves leftovers;
- the producer writes the offset from the period position of the note
  (`plugins/Vst3Instrument/Vst3Instrument.cpp:331`) — so a leftover's old offset names a different
  instant one block later: an event pushed at 200 in block N reached the plug-in at 200 of block
  N+1, a whole block late, and a note-off the next block pushed for the same key at 100 sorted
  *before* it, so the note never released. Reproduced in §4 (`Actual (carried.sampleOffset): 100`,
  `Expected (0)`).

## 2. Test matrix (procedure step 3)

| Path | What is driven | Where |
| --- | --- | --- |
| normal | 256 events fit; each keeps its own `frameOffset` (10); a fresh next-block event keeps 100 | `testMidiLeftOver…`, first/second list assertions |
| failure | a 257th event (note-on at 200) is left queued; the next block's note-off for the same key at 100 | same test: carried note-on at **0**, fresh note-off at 100 |
| exhaustion | the ring's own bound: 4096 pushes, 3072 refused and counted | `Vst3InstrumentTest::testTheQueueIsBoundedAndCountsWhatItDrops` (passes, §4) |
| mark lifetime (round 2) | one carried event is spent by exactly one pop; 4 ring laps (4096 events) afterwards keep their frames; a never-marked queue (the Audio Unit host's) keeps them too; a 300-event burst re-marks only the 44 left | `testMidiCarryIsConsumedExactlyOverManyQueuePositions` |
| reconfiguration | `HostedPlugin::release()` → `MidiQueue::reset()` clears the count | `Vst3MidiQueue.h:242`; `Vst3HostTest::testPrepareRejectsInvalidRequests`, `Vst3InstrumentTest::testStateRoundTripsIntoAFreshInstance` (pass) |
| audio thread | one relaxed atomic store per overflowing drain, one relaxed load + store per pop: no allocation, lock, wait, I/O or log | `Vst3InstrumentTest::testProcessAllocatesNothing` (passes) |
| platform | header-only C++20, no Qt API added, no POSIX path; built here with GCC/Qt 6 (`build-7-family.log`) | this build tree |

## 3. The fix

**3a. Carry what a full block could not take.** The queue owns the offsets, so the queue rebases
what its own drain could not take:

- `plugins/Vst3Effect/Vst3MidiQueue.h:274` — `std::atomic<std::uint32_t> m_carried{0}`: how many of
  the queued events are carried.
- `plugins/Vst3Effect/Vst3MidiQueue.h:220-223` — `carryRemainingToNextBlock()` records
  `m_enqueue - m_dequeue`, i.e. exactly the events still queued (one relaxed load each, no lock, no
  allocation, consumer side only).
- `plugins/Vst3Effect/Vst3MidiQueue.h:250-255` — `consumeCarried()` takes one off that count and
  answers whether the event being popped is carried; `:189-190` then sets its `frameOffset = 0`, the
  first frame of the block that finally has room for it.
- `plugins/Vst3Effect/Vst3MidiQueue.h:242` — `reset()` clears it.
- `plugins/Vst3Effect/Vst3MidiEvent.cpp:167-174` — `carryWhatTheBlockCouldNotTake()` calls the mark
  when the drain stopped at its capacity (CCN 2, so `drainMidiIntoEventList` stays at its CCN 10),
  called from `:203`. A drain that emptied the queue marks 0, so nothing is rebased on the ordinary
  path.
- `plugins/Vst3Effect/Vst3MidiEvent.h:69-78` — the drain's contract says where leftovers arrive.

**3b. Round-2 correction: a count, not a queue position.** The first version remembered the
`m_enqueue` position at the mark and compared each pop against it with a signed difference
(`static_cast<std::int32_t>(m_carriedUntil - position) > 0`). That comparison wraps: with the marker
at 0 (a queue nobody ever marked) and position `0x80000001`, the difference is `0x7fffffff` and a
fresh event was rebased. `plugins/AuEffect/AuHost.cpp:225-228` pops the same `MidiQueue` and never
marks it, so the Audio Unit host was exposed to it too.

The mark is now a **count of carried events**, consumed one pop at a time:

- pops are FIFO, so the carried events are exactly the next `m_carried` pops; the count is spent by
  them and reaches 0 with the last one, then stays 0 — it cannot outlive its events;
- it is bounded by `kMidiQueueCapacity` and only ever decremented under `if (remaining == 0)`, so
  there is no arithmetic that can wrap, and no position is remembered at all;
- a queue that is never marked is a queue whose count is 0, forever, so `AuHost` keeps every offset
  it is given (and pays one relaxed load plus one compare per pop);
- a second overflow re-marks only what is still queued, because `m_enqueue - m_dequeue` covers the
  remaining carried events plus the ones this block queued.

Why not carry the block identity on every event instead: the producers would have to know the block
serial, and an event pushed while the drain runs would be misclassified; the count needs no
cross-thread protocol beyond the two indices the ring already has.
What I did not run: a 2^31-pop case (that is minutes of pushes and pops and is not in the suite).
It is not needed for the corrected design — the comparison it would exercise no longer exists —
and the tests below drive the mark's whole lifetime instead. Say so plainly: that specific scenario
is covered by construction, not by a test.

## 4. Commands and exit codes (logs in the run 1786.r2 log folder)

GREEN (current code), focused tests — both must run, none may skip:

```
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1786
cmake --build build --target Vst3HostTest -j4 > .../logs/build-1-green.log 2>&1        # BUILD_EXIT=0
cd build/tests && ctest -R Vst3HostTest --output-on-failure > .../logs/test-1-green.log 2>&1   # TEST_EXIT=0
cd build/tests && ./Vst3HostTest testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart \
  testMidiCarryIsConsumedExactlyOverManyQueuePositions > .../logs/test-2-focused.log 2>&1      # EXIT=0
```

`test-2-focused.log`:

```
PASS   : lmms::vst3::Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart()
PASS   : lmms::vst3::Vst3HostTest::testMidiCarryIsConsumedExactlyOverManyQueuePositions()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 2ms
```

RED — the whole product change against the base commit reversed:

```
git diff 8e48d6bd35 -- plugins/Vst3Effect/Vst3MidiQueue.h plugins/Vst3Effect/Vst3MidiEvent.cpp \
  plugins/Vst3Effect/Vst3MidiEvent.h > .../logs/fix.patch          # DIFF_EXIT=0
git apply -R .../logs/fix.patch                                   # APPLY_R_EXIT=0
cmake --build build --target Vst3HostTest -j4 > .../logs/build-3-red.log 2>&1     # BUILD_EXIT=0
cd build/tests && ctest -R Vst3HostTest --output-on-failure > .../logs/test-3-red.log 2>&1   # TEST_EXIT=8
cd build/tests && ./Vst3HostTest testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart \
  testMidiCarryIsConsumedExactlyOverManyQueuePositions > .../logs/test-4-red-focused.log 2>&1 # FOCUSED_EXIT=2
```

`test-3-red.log`:

```
FAIL!  : Vst3HostTest::testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart() Compared values are not the same
   Actual   (carried.sampleOffset): 100
   Expected (0)                   : 0
   Loc: [../../tests/src/plugins/Vst3HostTest.cpp(659)]
FAIL!  : Vst3HostTest::testMidiCarryIsConsumedExactlyOverManyQueuePositions() Compared values are not the same
   Actual   (drainAllAtFrame(*queue, scratch, 0)): -1
   Expected (1)                                  : 1
   Loc: [../../tests/src/plugins/Vst3HostTest.cpp(689)]
Totals: 25 passed, 2 failed, 0 skipped, 0 blacklisted, 17ms
```

GREEN — patch restored:

```
git apply .../logs/fix.patch                                      # APPLY_EXIT=0
cmake --build build --target Vst3HostTest -j4 > .../logs/build-5-green.log 2>&1  # BUILD2_EXIT=0
cd build/tests && ctest -R Vst3HostTest --output-on-failure > .../logs/test-5-green.log 2>&1  # TEST2_EXIT=0
cd build/tests && ./Vst3HostTest testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart \
  testMidiCarryIsConsumedExactlyOverManyQueuePositions > .../logs/test-6-green-focused.log 2>&1 # FOCUSED2_EXIT=0
```

`test-6-green-focused.log`: `Totals: 4 passed, 0 failed, 0 skipped`.

Family (the header is included by `Vst3HostInternals.h`, `Vst3MidiEvent.h`, `Vst3MidiMapping.h`, so
every target that compiles them was rebuilt):

```
cmake --build build --target zene Vst3BusMapTest Vst3ChunkProbeTest Vst3EditorTest Vst3EffectIntegrationTest \
  Vst3HostTest Vst3InstrumentFixtureProbe Vst3InstrumentIntegrationTest Vst3InstrumentTest -j4 > .../logs/build-7-family.log 2>&1   # BUILD_EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure > .../logs/test-7-family.log 2>&1     # TEST_EXIT=0
```

`test-7-family.log`: 8/8 passed.

Gates (procedure step 5), run before and after the commit:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1786 > .../logs/feature-check-1.log 2>&1   # GATES_EXIT=0
  ... same command > .../logs/feature-check-2.log                                                                     # GATES_EXIT=0 (after the commit)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 1786 > .../logs/submit-check-1.log 2>&1   # SUBMIT_EXIT=0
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

`submit-check-1.log`:

```
PRE-SUBMIT CHECK for 1786
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-1786.md
  PASS  tests added or changed - tests/src/plugins/Vst3HostTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

## 5. Self-check

ASK — *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
§4: product change reversed → `ctest -R Vst3HostTest` **TEST_EXIT=8** (both new tests fail, lines 659
and 689) and the focused binary run **FOCUSED_EXIT=2**; restored → **TEST2_EXIT=0** and
**FOCUSED2_EXIT=0** with `4 passed, 0 failed, 0 skipped`.

ASK — *The test is deterministic: no wall-clock timing, sleeps or races.*
Both tests push fixed events with fixed frame offsets into a `MidiQueue` on one thread and call
`drainMidiIntoEventList` with `TestFrames` (256); they assert returned counts and `Event::sampleOffset`
values. No thread, no clock, no sleep, no random, no plug-in `process()`. The second test loops a
fixed 16 chunks (4 laps of the 1024-slot ring) plus a 300-event burst — the loop count is a constant,
not a timeout. The seam is the drain's own arguments: frames and queued offsets are injected.

ASK — *The fix is at the cause and complete: every caller and sibling checked.*
Callers of `drainMidiIntoEventList`: one, `Vst3Host.cpp:651`. Consumers of `MidiQueue::pop`: the
drain (`Vst3MidiEvent.cpp:187`) and `plugins/AuEffect/AuHost.cpp:225-228`, which drains with no
capacity bound and never marks the queue — with the count it never rebases anything, and that is
asserted directly by the `unmarked` phase of the second test. Callers of `MidiQueue::reset`:
`HostedPlugin::release()` (`Vst3Host.cpp:577`), which clears the count. The CLAP lane has an
analogous but separate queue (`plugins/ClapEffect/ClapNoteQueue.h`, drained at
`plugins/ClapEffect/ClapHostNotes.cpp:300-309`): not this file, listed under Other findings.

ASK — *No collateral damage: old projects and saved data load as before, and no limit hits other
callers.* Nothing in save or load changed (no serialization, model, command or undo touched). The
rebase happens only for events still queued when a drain reached its capacity; a drain that emptied
the queue marks 0. Both tests assert the other side: events their own block had room for keep their
frames (10, 100, 17, 23). The ring's own limit (`kMidiQueueCapacity`, 1024) is unchanged and its
test passes. `Vst3EffectIntegrationTest` and `Vst3InstrumentIntegrationTest` render through the
whole product and pass.

ASK — *If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.*
Not applicable: the verdict is FIXED and both defects (the overflow and the round-1 marker) are
reproduced in §4 and §3b.

Reviewer points, one by one:
- *Stale carry marker / wrap past 2^31, fresh events rebased to 0, Audio Unit affected* — fixed as
  in §3b: the position comparison is gone (`Vst3MidiQueue.h:250-255` is a bounded count), a
  never-marked queue carries 0 forever, and the `unmarked` phase plus the 4-lap loop assert that
  fresh events keep their offsets over 4096 queue positions.
- *Overflow regression demonstrated and passing* — retained as
  `testMidiLeftOverFromAFullBlockArrivesAtTheNextBlocksStart`; green in §4, red without the fix.
- *Deterministic coverage for stale-marker and counter-wrap cases* — the stale-marker case is the
  `unmarked` queue and the post-carry laps, which fail if any mark outlives its events; the wrap
  case cannot occur because no position is compared (2^31 pops are not driven: stated above).
- *Audio thread* — one relaxed atomic load and one store per pop, plus one relaxed pair per
  overflowing drain: no allocation, free, lock, wait or log; `testProcessAllocatesNothing` passes.
- *Untracked `Testing/` directory, read-only proof folder* — `git status --short` before this round
  showed a clean tree (no `Testing/`); every log in this round is written under
  `/home/kruzzzzy/.config/kads/zene/state/runs/1786.r2/logs`, which this session can write.

## 6. Round 4 (logs in the run 1786.r4 log folder, `/home/kruzzzzy/.config/kads/zene/state/runs/1786.r4/logs`)

Round 3 produced no commit. This round applied the saved leftover patch (friend `MidiQueueTestAccess`
in `plugins/Vst3Effect/Vst3MidiQueue.h:125`, five seeded-boundary tests in
`tests/src/plugins/Vst3HostTest.cpp`) on top of the count-based product code, which is unchanged.

**Product hardening (one small change).** `push()` and `pop()` now subtract the ring sequence numbers as
`uint32_t` and cast the difference to `int32_t` (`Vst3MidiQueue.h:150-152` and `:182-183`), instead of
casting both operands first. The old form was signed overflow (undefined) when a counter sits at
`0x7fffffff` / `0x80000000`; the wrapped unsigned difference is defined and yields the same value on
every position the ring uses. Reachability: a position reaches 2^31 only after 2^31 queued events, so this
is hardening, not an observed failure; no test can fail on it without a UBSan build, and the UBSan
red-proof was dropped as instructed. The boundary tests `testMidiEmptyAtCounterSignBoundary` and
`testMidiFullAtCounterSignBoundary` are therefore guards (they pass red and green), not red proofs.

**New tests** (all single-threaded, seeded counters through the test-only friend, no clock, no sleep):
`testMidiFreshOffsetAfterConsumedCarryAndHalfCycle`, `testMidiUnmarkedQueueKeepsFreshOffsetsAtCounterBoundaries`,
`testMidiCarryAcrossCounterWrap`, `testMidiEmptyAtCounterSignBoundary`, `testMidiFullAtCounterSignBoundary`.

**Red** — header at round 1 (`git show 37edaf6acb:plugins/Vst3Effect/Vst3MidiQueue.h`, position-based
marker) plus the `friend struct MidiQueueTestAccess;` line, current tests:

```
cmake --build build --target zene Vst3HostTest -j4 > .../build-11-red.log 2>&1      EXIT=0
cd build/tests && ctest -R Vst3Host --output-on-failure > .../test-11-red.log 2>&1  EXIT=8
```
`Totals: 29 passed, 3 failed` (test-11-red.log). Failures: `testMidiFreshOffsetAfterConsumedCarryAndHalfCycle`
(`Vst3HostTest.cpp:746`, Actual -1, Expected 1), `testMidiUnmarkedQueueKeepsFreshOffsetsAtCounterBoundaries`
(`:760`, Actual 0, Expected 19: a fresh offset rebased to 0) and `testMidiCarryAcrossCounterWrap`
(`:773`, Actual -1, Expected 256).

**Green** — HEAD header plus the uint32 hardening (`header-green-r4.h`, `fix-product-r4.patch`):

```
cmake --build build --target zene Vst3HostTest -j4 > .../build-12-green.log 2>&1   EXIT=0
cd build/tests && ctest -R Vst3Host --output-on-failure > .../test-12-green.log 2>&1   EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure > .../test-13-family.log 2>&1       EXIT=0  (8 of 8 passed)
```
`Vst3HostTest`: `Totals: 32 passed, 0 failed, 0 skipped` (test-12-green-verbose.log). An earlier green run
of the same tree is `build-10-green.log` / `test-10-green.log` (both EXIT=0).

Not verified: UBSan/TSan (not run, by instruction and because local TSan does not run here); the Apple
Audio Unit module (`plugins/AuEffect`, a `MidiQueue::pop` consumer) and Qt 5 / MSVC builds cannot be built
on this Linux box. The change is plain fixed-width unsigned arithmetic.

Realtime: the hardening removes one cast pair per loop turn; no allocation, lock, wait or log is added.

Delegation: Haiku ran the three build-and-ctest rounds (green, red, green plus the Vst3 family) and
reported exit codes; I swapped the header myself, read the logs and verified the numbers above.

### Self-check, round 4

- *Fails with the product change reverted, passes with it:* red = round-1 header (position marker) →
  `ctest -R Vst3Host` EXIT=8, 3 failed; green = HEAD → EXIT=0, 32 passed, family 8 of 8 EXIT=0 (§6).
  The uint32 subtraction itself has no behavioural red (it removes undefined behaviour only); said so in §6.
- *Deterministic:* counters are seeded through `MidiQueueTestAccess::seedEmpty`, frame offsets are injected,
  one thread, no clock, sleep or random.
- *Complete:* `push` and `pop` are the only two ring-difference sites; both changed; `AuHost.cpp` consumes through
  `pop()` and gets the same arithmetic.
- *No collateral damage:* no save/load, command or undo code touched; for every position below 2^31 the
  new difference equals the old one; capacity unchanged.
- *ALREADY-FIXED / FALSE-POSITIVE:* not applicable, verdict FIXED.

## Other findings

- `plugins/ClapEffect/ClapHostNotes.cpp:300-309` (`drainNoteQueue`) has the same shape as the VST3
  drain: it stops at `kMaxNoteEventsPerBlock` and leaves the rest queued with block-relative
  offsets. Different queue class, different lane — not changed here.
- With a sustained supply above 256 events per block, the excess now always arrives at the start of
  the next block, so a block of overflow costs up to a block of latency for the excess (bounded and
  lossless). Nothing counts it and no control surface exposes it.

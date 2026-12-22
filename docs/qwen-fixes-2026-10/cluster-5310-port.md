FIXED

# Cluster 5310-port — Ring-buffer `available()` can underflow during concurrent reads and writes

## Verdict and evidence

REAL on this branch, fixed by porting cluster 5310 (`bugs/qwen-5310`:
b951c4bf10 seam + 86054ba6e0 fix). The port target
(`bugs/qwen-5310-port-port`, HEAD 98c29e1e28 at session start) did **not**
contain the fix: `git merge-base --is-ancestor 86054ba6e0 HEAD` reported
"fix-ancestor-no", and the cherry check (`git cherry -v HEAD bugs/qwen-5310`)
listed b951c4bf10, 86054ba6e0 and a7727078d0 as `+` (missing). All three
SPSC rings sampled the write position first and the read position second:

- `include/SampleFrameRingBuffer.h` (pre-fix :119-123): `writePos` load,
  `readPos` load, `return writePos - readPos;`
- `include/RecordRingBuffer.h` (pre-fix :136-140): same order.
- `include/InputChannelRing.h` (pre-fix :171-175): same order.

With that order a producer/consumer step landing between the loads makes the
unsigned subtraction wrap. The new regression tests replay exactly that step
through the `availableObserving()` seam and observed `18446744073709551606`
(= 2^64 - 10) instead of 0 on the unfixed code (RED logs 03/04/05 below).
Verdict therefore FIXED (ported), not ALREADY-FIXED — the fix existed only on
the sibling branch `bugs/qwen-5310`, never on this train base.

## Port

The upstream two-commit fix was ported by hand, mirroring its structure:

- Seam commit `30d79d94a` on this branch: `availableObserving()` added to all
  three headers with the original write-first load order (byte-identical to
  b951c4bf10). This split matters for step 4b: reverting the whole fix would
  remove the seam the tests call, so the RED/GREEN proof reverts only the
  `availableObserving()` body added by the fix commit.
- Fix commit (this report's commit): `availableObserving()` takes a bounded,
  validated snapshot — `include/SampleFrameRingBuffer.h:135-154`,
  `include/RecordRingBuffer.h:152-171`, `include/InputChannelRing.h:187-206`:
  1. Load `m_readPos` first. Both indices only move forward, so a write
     position sampled afterwards cannot be older than the sampled read
     position — the subtraction can no longer wrap.
  2. Load `m_writePos`, then load `m_readPos` again. If the read position did
     not move, the difference was the exact available count at the write load.
  3. If the consumer moved, pair a fresh write load with the newest read
     position. Both branches return `std::min(count, m_capacity)`, so the
     result can never exceed the ring capacity. Bounded work: at most four
     atomic acquire loads, no allocation, no locking, no logging — safe for
     the audio/render thread paths that call `available()`.

One adaptation was needed versus the source branch: `InputChannelRing::read()`
gained a capacity argument (`read(dst, dstFloats, frames, ...)`,
cluster new-p18-35) after the 5310 fix was written. The ported hook therefore
calls `ring.read(scratch.data(), scratch.size(), frames)` instead of the old
`ring.read(scratch.data(), frames)`. The header hunks applied cleanly
(`git apply --check` failed only on the test file, whose context moved;
headers and the other two tests applied unchanged).

## Siblings and callers checked

- Producer paths (`writeBlock()`/`writeStrided()`/`write()` in all three
  rings) load their own write index, then the read index: the consumer can
  never read past the producer's own published index, so
  `writePos - readPos` there cannot underflow. Consumer `read()` loads its
  own read index, then the write index, which is likewise already >= the
  read index. No change needed there.
- Other rings checked and not affected: `RetroAudioRing::bufferedCount()`
  (`include/RetroAudioRing.h:253-257`) and `RetroMidiRing::bufferedCount()`
  (`include/RetroMidiRing.h:229-233`) each take a single head load clamped to
  capacity; `RingBuffer` is single-threaded with no `available()`;
  `LocklessRingBuffer` delegates to the third-party ringbuffer. No control
  commands were added (the ControlCommandsSnapshot canary is untouched).

## Regression tests (deterministic, no timing/sleeps/races)

Each test replays producer/consumer steps between the snapshot loads via the
`availableObserving(betweenLoads)` seam:

- `RecordingRealtimeTest::ringBufferAvailableDoesNotUnderflowBetweenItsLoads`
  (`tests/src/core/RecordingRealtimeTest.cpp:335`) and
  `::ringBufferAvailableStaysWithinCapacityBetweenItsLoads` (`:362`): one step
  (write 10 more, drain 20 — observed must be exactly 0), several cycles
  (observed <= capacity and exactly 0 after drains), plus exact quiescent
  counts (7 staged, then 0).
- `RecordRingBufferTest::availableDoesNotUnderflowBetweenItsLoads`
  (`tests/src/core/RecordRingBufferTest.cpp:528`) and
  `::availableStaysWithinCapacityBetweenItsLoads` (`:555`): same scenarios for
  `RecordRingBuffer`.
- `InputChannelRingTest::availableDoesNotUnderflowBetweenItsLoads`
  (`tests/src/core/InputChannelRingTest.cpp:170`) and
  `::availableStaysWithinCapacityBetweenItsLoads` (`:195`): same scenarios
  (2-channel interleaved frames, capacity-aware `read()`) for
  `InputChannelRing`.

Test matrix: normal path (quiescent exact counts, including pre-existing
full-ring capacity and drain checks in the same suites), failure path (one
producer+consumer step between the loads), exhaustion/several-cycles path
(five write/drain cycles between the loads, result must stay within
capacity), audio-thread constraints (fix is at most four atomic loads; the
suites' existing no-allocation checks still pass), supported platforms
(standard C++20 `<atomic>` only; built and run on this Linux/Qt6 box —
MSVC/Qt5 hosted CI was not run here).

## Commands run, with EXIT codes (logs in the run's log folder)

RED (seam + tests written first, product body unfixed):

- `cmake --build build --target RecordingRealtimeTest RecordRingBufferTest InputChannelRingTest -j4 > .../logs/02-build-red.log 2>&1` — EXIT=0
- `ctest -R InputChannelRingTest --output-on-failure > .../logs/03-test-red-inputchannel.log 2>&1` (from `build/tests`) — EXIT=8. New tests fail: observed `18446744073709551606`, expected 0; `observed <= ring.capacity()` FALSE. Totals: 7 passed, 2 failed.
- `ctest -R RecordRingBufferTest --output-on-failure > .../logs/04-test-red-recordring.log 2>&1` — EXIT=8. Same two failures. Totals: 20 passed, 2 failed.
- `ctest -R RecordingRealtimeTest --output-on-failure > .../logs/05-test-red-recordingrealtime.log 2>&1` — EXIT=8. Same two failures; all 63 other tests pass.

GREEN (after the validated-snapshot fix):

- `cmake --build build --target RecordingRealtimeTest RecordRingBufferTest InputChannelRingTest -j4 > .../logs/06-build-green.log 2>&1` — EXIT=0
- `ctest -R InputChannelRingTest --output-on-failure > .../logs/07-test-green-inputchannel.log 2>&1` — EXIT=0
- `ctest -R RecordRingBufferTest --output-on-failure > .../logs/08-test-green-recordring.log 2>&1` — EXIT=0
- `ctest -R RecordingRealtimeTest --output-on-failure > .../logs/09-test-green-recordingrealtime.log 2>&1` — EXIT=0

Step 4b proof. First attempt reverted the whole seam+fix
(`git apply -R logs/fix.patch`, EXIT=0) and the rebuild failed to compile
(log 10, EXIT=2): the tests call `availableObserving()`, which the revert
removed (`'class lmms::SampleFrameRingBuffer' has no member named
'availableObserving'`). That is the reason upstream split seam and fix into
separate commits, so the seam was committed first (`30d79d94a`) and the 4b
cycle reverts only the fix body:

- `git diff -- include/SampleFrameRingBuffer.h include/RecordRingBuffer.h include/InputChannelRing.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` — EXIT=0 (DIFFEXIT=0, REVERTEXIT=0)
- `cmake --build build --target RecordingRealtimeTest -j4 > .../logs/11-build-revertred.log 2>&1` — EXIT=0
- `ctest -R RecordingRealtimeTest --output-on-failure > .../logs/12-test-revertred.log 2>&1` — EXIT=8 (the new tests fail again without the fix)
- `git apply .../logs/fix.patch` — EXIT=0
- `cmake --build build --target RecordingRealtimeTest RecordRingBufferTest InputChannelRingTest zene -j4 > .../logs/13-build-green-zene.log 2>&1` — EXIT=0 (the `zene` binary rebuilt against the changed headers)
- `ctest -R RecordingRealtimeTest` (log 14), `ctest -R RecordRingBufferTest` (log 15), `ctest -R InputChannelRingTest` (log 16) — all EXIT=0

Collateral / family:

- `ctest -R Ring` first run (log 17) EXIT=8 solely because `RetroMidiRingTest`
  and `RingBufferCursorTest` binaries were not built in this tree
  ("Could not find executable"); after building them
  (`cmake --build build --target RetroMidiRingTest RingBufferCursorTest -j4`,
  log 19, EXIT=0) the rerun (log 20) EXIT=0 — InputChannelRingTest,
  RecordRingBufferTest, RetroMidiRingTest and RingBufferCursorTest all pass.
- `cmake --build build --target CapturePublisherTest -j4` (log 18) EXIT=0;
  `ctest -R CapturePublisherTest` (log 21) EXIT=0 (exercises the wide input
  stage / `adoptWidth()` paths over `InputChannelRing`).

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5310-port > .../logs/22-feature-check.log 2>&1` — EXIT=0. Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item). RESULT: PASS.

Note on concurrency evidence: local TSan does not run on this box, so the
race is proven by the deterministic seam interleavings above (observed
2^64-10 without the fix, exact/within-capacity with it), not by a thread
stress run.

## Self-check

Answers to the `submit_check.py` ASK items (log 23, RESULT: PASS — submit):

- `?` The regression test FAILS with the product change reverted and PASSES
  with it: RED (seam only, fix body absent) logs 03/04/05 EXIT=8 with
  observed 18446744073709551606; GREEN logs 07/08/09 EXIT=0; independent
  revert/re-apply cycle logs 11 (build EXIT=0) / 12 (ctest EXIT=8) without
  the fix body, logs 13 (build EXIT=0) / 14/15/16 (ctest EXIT=0) with it.
- `?` The test is deterministic: no wall-clock timing, sleeps or races. The
  producer/consumer step is injected through the `availableObserving()`
  seam (the hook runs between the snapshot's first two index loads), so the
  interleaving is replayed exactly, on one thread.
- `?` The fix is at the cause and complete: snapshot order fixed in all
  three sibling rings sharing the two-index `available()`; producer/consumer
  own-index-first paths analysed (cannot underflow); Retro rings use a single
  clamped load; quiescent counts stay exact so all callers are consistent.
- `?` No collateral damage: old projects/saved data untouched (ring indices
  only, no persistence); the capacity clamp uses `std::min`, so a
  legitimately full ring still reports exactly capacity and no legitimate
  caller is rejected.
- `?` ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict is
  FIXED via port (see Decision bullet below).

- Decision with evidence: REAL and ported, not ALREADY-FIXED on this branch.
  Pre-fix write-first load order cited above (SampleFrameRingBuffer.h :119-123
  pre-fix, RecordRingBuffer.h :136-140, InputChannelRing.h :171-175);
  `git merge-base HEAD bugs/qwen-5310` = 8e48d6bd35, so the fix commits
  b951c4bf10/86054ba6e0 were never ancestors of this branch (two `git
  merge-base --is-ancestor` checks both "no"); RED logs 03/04/05 show the
  wrapped value 18446744073709551606 from the exact interleaving in the
  finding (write position sampled, producer+consumer step, read position
  sampled past it).
- Deterministic regression test, fails without / passes with: yes — RED logs
  03/04/05 (EXIT=8) before the fix, GREEN logs 07/08/09 (EXIT=0) after, plus
  the independent revert/re-apply cycle (logs 11/12 EXIT=8 without the fix
  body, logs 13/14/15/16 EXIT=0 with it). No sleeps, wall-clock timing, or
  racing threads in the new tests; the step is injected through
  `availableObserving()`. The first 4b attempt (log 10, EXIT=2 compile
  failure) is itself evidence the split into seam commit + fix commit is
  required; it is recorded above rather than hidden.
- Fix at the cause, complete across siblings/callers: the snapshot order is
  fixed in all three rings sharing it (`SampleFrameRingBuffer`,
  `RecordRingBuffer`, `InputChannelRing`); producer/consumer paths that load
  their own index first were analysed and cannot underflow; other rings use a
  single clamped load. Quiescent behaviour is unchanged: counts are exact
  (empty, partial, full = capacity — the `std::min` clamp never reduces a
  legitimate full ring), so callers such as `AudioEngine` capture draining,
  `InputChannelRing::adoptWidth()`'s `available() != 0` gate and
  `AudioWideInputStage::stagedFrames()` see identical results outside the
  race window.
- No collateral damage: all pre-existing suite tests pass (63+2 in
  RecordingRealtimeTest, 20+2 in RecordRingBufferTest, 7+2 in
  InputChannelRingTest; Ring family and CapturePublisherTest green, logs
  20/21); no save/load, undo, or command surface is touched; `zene` rebuilt
  cleanly (log 13).
- Realtime/undo/commands: the fix adds at most two extra atomic acquire
  loads on the `available()` path — no allocation, free, lock, wait, or log
  anywhere; `available()` is `noexcept` as before. No control commands added
  (ControlCommandsSnapshot canary untouched, feature_check PASS). No undo
  surface involved (ring indices only).
- Registration and gates: the three headers are already registered fork-new
  files (`tests/fork-sources.txt` lines 1270, 1434, 1464); no new product
  files were created, so no registration change was needed.
  `feature_check.py` passes (log 22, EXIT=0). `submit_check.py` was run
  after committing (log 23): all PASS, RESULT: PASS — submit, with the five
  ASK items answered by the first five bullets of this section.
- ALREADY-FIXED / FALSE-POSITIVE evidence item: not applicable — verdict is
  FIXED via port; the pre-branch absence of the fix is proven by the two
  `git merge-base --is-ancestor` "no" results and the `git cherry` `+` lines
  cited above, and the wrapped RED value (18446744073709551606) on this
  branch proves the defect was live here.

## Other findings

- The `Ring` ctest family initially reported EXIT=8 (log 17) only because
  `RetroMidiRingTest`/`RingBufferCursorTest` binaries were absent from this
  build tree; both built and passed on rerun (logs 19/20). Not a product
  defect.
- The upstream source patch (`logs/01-source-fix.patch`,
  `git diff 8e48d6bd35..86054ba6e0`) did not apply verbatim
  (`git apply --check` EXIT=1 on `tests/src/core/InputChannelRingTest.cpp:29`)
  because `InputChannelRing::read()` changed signature in the meantime; the
  header hunks were unaffected. Recorded here so the queue can see why the
  port was applied by hand rather than cherry-picked (cherry-pick is also
  refused by the lane guard).

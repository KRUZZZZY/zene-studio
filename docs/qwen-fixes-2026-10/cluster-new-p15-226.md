FIXED

# cluster new-p15-226: rejected frozen-voice registration

## Verdict and evidence

The finding is half right. Two things are claimed; I checked each.

- **Active-voice count leak: not real.** `AudioEngine::addPlayHandle` (src/core/AudioEngine.cpp:1792) calls `disposePlayHandle` on every rejected handle. For a pooled voice that is `recyclePooledSampleVoice` (AudioEngine.cpp:459 -> :422), which calls `Track::frozenVoiceFinished()` (src/core/Track.cpp:371) and so releases the reservation. Releasing it again in `playFrozenTake` would be a double release, and `delete`-ing the handle would be a double-free.
- **Pass latch stuck: REAL.** `playFrozenTake` sets `m_frozenTakePlaying` (Track.cpp:1581) and, when `addPlayHandle` returned false (overload shed by `criticalXRuns()`, AudioEngine.cpp:1778, or a full new-handle queue), returned without clearing it. Every later block returned at the latch, so the frozen take stayed silent until a stop, seek or mute cleared it.

## Fix (src/core/Track.cpp, `Track::playFrozenTake`)

The bare `return audio->addPlayHandle(handle);` became: if `addPlayHandle` fails, store `false` into `m_frozenTakePlaying` and return false. The next block retries and recomputes `sourceIn` from the current position. A comment says `addPlayHandle` owns and has already disposed the rejected handle, so a second delete would be a double-free. No handle is deleted and no counter is touched. The audio-thread path gains one relaxed atomic store, with no allocation, lock or log. No control command was added. `tests/upstream-modifications.txt` has a line for the change.

## Regression test

`FrozenTakeHandoffTest::rejectedFrozenVoiceReleasesThePassLatch` (tests/src/core/FrozenTakeHandoffTest.cpp). It turns the overload shed on and drives the profiler's smoothed load to the shed threshold with `profiler().finishPeriod(1000000, 1)` (a 1 us budget), then checks `criticalXRuns()` is true. A pass at tick 100 is refused. It then turns the shed off, and a pass at tick 150 must be accepted and queue exactly one frozen voice. There is no timing or sleep in the assertions.

## Commands (copied from the logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-226.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target FrozenTakeHandoffTest -j4 > build-red.log` | 0 |
| RED test | `cd build/tests && ctest -R FrozenTakeHandoffTest --output-on-failure > test-red.log` | 8 (FAIL at `track->play(TimePos(150),...)` returned FALSE, test.cpp:585) |
| GREEN build | `... > build-green.log` | 0 |
| GREEN test | `ctest -R FrozenTakeHandoffTest > test-green.log` | 0 |
| Family build | `cmake --build build --target BounceInPlaceTest FrozenTakeRoundTwoTest FrozenTakeHandoffTest -j4 > build-family.log` | 0 |
| Family test | `ctest -R 'FrozenTakeHandoffTest\|BounceInPlaceTest\|FrozenTakeRoundTwoTest' > test-family2.log` | 0 (3/3 passed) |
| 4b revert | `git diff -- src/core/Track.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b reverted build | `... > build-reverted.log` | 0 |
| 4b reverted test | `ctest -R FrozenTakeHandoffTest > test-reverted.log` | 8 (FAIL: `rejectedFrozenVoiceReleasesThePassLatch`, test.cpp:585) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b reapplied build / test | `... > build-reapplied.log` / `test-reapplied.log` | 0 / 0 |
| Gates | `feature_check.py <worktree> > gates.log` | 0 (RESULT: PASS, all 8 rows) |

An earlier run, `ctest -R 'Frozen|FreezeTake|BounceInPlace'` (test-family.log, EXIT=8), had BounceInPlaceTest and FrozenTakeRoundTwoTest "Not Run" because those targets were not built yet. The family build above fixed that.

## Not verified

TSan does not run on this box. The race reasoning: the latch is a relaxed atomic already written by the render thread and by the Song/mute signals (Track.cpp:363-366), so the new store adds no new writer class.

## Other findings

- `SampleTrack::play` and `InstrumentTrack::play` ignore a false return from `playFrozenTake` when the take silences the source. A shed block therefore drops that block's take audio instead of falling back to the source. That is the intended overload shed, but it is unchanged here.

Delegation: Haiku ran the RED build and test, then the GREEN build/test, the sibling-test build and run, and the revert/reapply proof. I read the logs and the diff.

## Self-check

- **Fails reverted, passes fixed:** reverted tree, `ctest -R FrozenTakeHandoffTest` EXIT=8 (test-reverted.log, FAIL at FrozenTakeHandoffTest.cpp:585). Fixed tree, EXIT=0 (test-green.log, test-reapplied.log). The earlier RED run before the fix gave the same EXIT=8 (test-red.log).
- **Deterministic:** no sleeps or wall-clock waits in the test. It uses the public `AudioEngine::setOverloadSheddingEnabled` seam and `profiler().finishPeriod(1000000, 1)`, which makes every period read as over budget. The loop ends on `criticalXRuns()` becoming true, and the test `QVERIFY`s that. The transport ticks (100, 150) are injected values, and the retry is checked through the queued handle count after a `renderNextPeriod()`.
- **Cause and completeness:** the cause is the latch set at Track.cpp:1581 and never released on the `addPlayHandle` failure return. The two callers of `playFrozenTake` (SampleTrack.cpp:160, InstrumentTrack.cpp:994) only consume the bool, so they are unchanged. The sibling failure exits inside `playFrozenTake` already release the latch (Track.cpp:1561, 1573, 1600, 1618), or release the reservation with `frozenVoiceFinished()` on a null acquire (:1642). The capacity-overflow exit (:1628-1632) returns with the latch still set and is outside this finding (see below). The reservation on `addPlayHandle` rejection is released by the engine (AudioEngine.cpp:1792 -> 459 -> 422), so the finding's count half is a false positive and nothing was added for it.
- **Collateral damage:** no saved-data, format or schema change; no limit added. The only behaviour change is on the rejection path: the latch is released, so a retry can happen on the next block. Accepted passes behave as before (returns true). The test hook adds no new product API.
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE:** n/a for the latch half. For the count half see the file:line evidence above (AudioEngine.cpp:422/459/1792, Track.cpp:371).

## Other findings (addendum)

- The voice-capacity overflow return (Track.cpp:1628-1632) leaves `m_frozenTakePlaying` set after `recordSampleVoiceOverflow()`, so that pass also stays silent until the next stop, seek or mute. It is the same class of latch problem but a different exit, so I left it unchanged.

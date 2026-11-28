ALREADY-FIXED

# Cluster 5417 - seeking into a tempo-mapped take computes the wrong source frame

Finding: `Track::playFrozenTake` computed the source frame as elapsed ticks times the current `framesPerTick`.

## Evidence (code, this branch at 23cd3568d9)

- The old expression existed before commit a91d7317ce (Q050-008): `git show a91d7317ce^:src/core/Track.cpp` has
  `sourceIn = llround((position - m_frozen.startTicks) * framesPerTick)`. That is the reported bug.
- `git merge-base --is-ancestor a91d7317ce HEAD` prints `ancestor`, so the fix is on this branch.
- `src/core/Track.cpp:1605` now computes `sourceIn = frozenTakeSourceFrame(m_frozenLastMap, globalTempo, m_frozen.startTicks, position, bufferRate, oneRate)`.
  `src/core/Track.cpp:1544-1549` forwards to `BounceInPlace::framesBetweenTicks`.
- `src/core/BounceInPlace.cpp:339`: with a tempo map in force the result is
  `(map.secondsAtTick(to) - map.secondsAtTick(from)) * sampleRate`, which is the fix the finding asks for (difference of the map's positions at the current tick and the take start). Without a map it takes the one-rate span, widened to qint64 (`:337`).
- The map is read pinned on the audio thread (`Track.cpp:1591`, `TempoMapPublisher::withRealtimeMap`), so nothing new was added there.

## Existing regression test covering it

`tests/src/core/FreezeRegionRepairTest.cpp:282` `takeFramesMatchTheRenderedRegionAtBothEnds`: take 24..120, tempo event at tick 48 (70 BPM),
seeks to tick 96 (after the tempo change) and asserts the voice length equals `renderLength - renderOffset(96)` taken from the tempo map
(`:349`). The fixture asserts the one-rate arithmetic would be off by more than 1000 frames (`:317`), so a constant-rate seek fails it.
I did not run it against the old code (it predates this branch's history), so "fails without the fix" rests on that assertion, not on a run.

## Commands

- `cmake --build build --target zene FreezeRegionRepairTest FrozenTakeRoundTwoTest -j4 > logs/build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R "FreezeRegionRepair|FrozenTakeRoundTwo" --output-on-failure > logs/test-1.log 2>&1` EXIT=0
  (2/2 passed; verbose run `logs/test-1-verbose.log`: `PASS : FreezeRegionRepairTest::takeFramesMatchTheRenderedRegionAtBothEnds()`, totals 12 + 14 passed, 0 failed)

No product code changed.

Delegation: Haiku ran the build and the ctest runs (one start); I checked the verbose log for the test's PASS line myself.

## Gates

`python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` EXIT=1. It did not produce a table: the script's baseline step runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and bunny-guard refused it ("not allowed in a Bunny lane").
This is a tooling refusal, not a gate failure. I did not work around it. No product file changed, so no complexity, length or registration item can be new.

## Self-check

- Regression test fails with the product change reverted and passes with it: not run. There is no product change to revert; the fix predates this branch's work (a91d7317ce, an ancestor of HEAD). The existing test passes with the code as it stands (ctest EXIT=0, `logs/test-1.log`). Its fixture asserts that one-rate arithmetic differs by more than 1000 frames (`FreezeRegionRepairTest.cpp:317`), so the constant-rate form would fail the check at `:349`. That is reasoning, not a run.
- Deterministic: yes. The test uses fixed ticks (24, 48, 96, 120), a fixed tempo event and an explicit `renderNextPeriod()`. One `QTest::qWait(130)` at `:338` is in the test's playback helper; it is existing code that I did not touch and did not judge.
- Cause and siblings: `playFrozenTake` maps both `sourceIn` (`Track.cpp:1605`) and `sourceOut` (`:1613`) through `frozenTakeSourceFrame`. The render side uses the same `BounceInPlace::framesBetweenTicks` (`BounceInPlace.cpp:389-391`). Callers of `playFrozenTake` are `InstrumentTrack.cpp:945` and `SampleTrack.cpp:160`; both go through the one function.
- Collateral damage: none, since I changed no code.
- Verdict evidence: `src/core/Track.cpp:1605`, `src/core/Track.cpp:1544-1549`, `src/core/BounceInPlace.cpp:331-340`.

## Other findings

None.

## Round 2

Review point: the round-1 manifest named `23cd3568d9`, the merge base, which is not a commit of this branch's own work. The manifest now names a commit made on this branch (`c12dca9269`). No product file differs between `23cd3568d9` and it (the branch's two commits touch only this report).

Rerun this round (logs in `5417.r2/logs`):
- `cmake --build build --target zene FreezeRegionRepairTest FrozenTakeRoundTwoTest -j4 > build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R "FreezeRegionRepair|FrozenTakeRoundTwo" --output-on-failure > test-1.log 2>&1` EXIT=0 (2/2 passed)
- `ctest -V -R FreezeRegionRepair > test-1-verbose.log 2>&1` EXIT=0: `PASS : FreezeRegionRepairTest::takeFramesMatchTheRenderedRegionAtBothEnds()`
- `python3 .../feature_check.py <worktree> > gates-1.log 2>&1` EXIT=1: same refusal as round 1 (bunny-guard blocks the baseline `git checkout --detach 23cd3568d9...`). Not worked around; the gates have not run, so BLOCKED for that step only. No product code changed.

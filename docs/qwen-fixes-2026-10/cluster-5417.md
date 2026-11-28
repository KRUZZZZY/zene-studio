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

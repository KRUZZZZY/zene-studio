FIXED

# cluster new-p10-12 - pre-fade tick arithmetic overflowed signed ticks

## Verdict: REAL
`src/core/ClipPreFades.cpp` added and subtracted `tick_t` (int32, `include/LmmsTypes.h:35`) values in `int`:
`start + startTimeOffset` (the origin), `endPosition - origin`, `at - origin`, `start - lead` and `end + tail`.
A project whose start and offset sum past INT_MAX (offsets load unclamped, `Clip::setStartTimeOffset` at `src/core/Clip.cpp:395`)
wrapped the origin, so `prefades::window` placed the source window on the wrong side of the sample; a clip ending near INT_MAX
had a `spanEnd` that wrapped to a negative tick.

## Fix (`src/core/ClipPreFades.cpp`)
- `originOf()` widens start + offset to int64; `endFrame()` and `window()` subtract in int64.
- `clampedTick()` holds `spanStart` / `spanEnd` inside the tick range instead of wrapping.
- Normal-range results are identical (the arithmetic is the same, only wider). No header, no audio-thread allocation, no command change.

## Regression tests (`tests/src/core/ClipOffsetFadePairTest.cpp`)
- `aPreFadeWindowDoesNotWrapWhenStartPlusOffsetPassesTheTickRange`
- `aPreFadeSpanEdgeStaysInTheTickRangeNearItsLimit`
(Put here, not in W3EngineTest, which the file-length gate showed would go over 500 code lines.)

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-12.r1/logs)
- RED (fix reverted with `git apply -R fix.patch`): `cmake --build build --target ClipOffsetFadePairTest -j4` EXIT=0 (build-red-2.log);
  `cd build/tests && ctest -R ClipOffsetFadePairTest --output-on-failure` EXIT=8 (test-red-2.log):
  `early.sourceIn` actual 176400 expected 0; `spanEnd` actual -2147483630 expected 2147483647.
- GREEN (`git apply fix.patch`): same build EXIT=0 (build-green-3.log), ctest EXIT=0 (test-green-3.log).
- Family: `ctest -R 'ClipOffsetFade|ClipFadesRender|SampleClipWindowRemainder|W3EngineTest'` EXIT=0, 5/5 passed (test-green-4.log).
- Gates: `feature_check.py <worktree>` EXIT=0, all 8 gates PASS (gates.log).

## Self-check
- No audio-thread change in cost: only integer widening in the same functions; no allocation, lock or log.
- No new control command; no registration needed (ClipPreFades.cpp is already in tests/fork-sources.txt; the test file is existing).
- No skip/QEXPECT_FAIL added. Local TSan not run (no concurrency change).
- Not verified: behaviour with a real saved project file at the extremes; only the two unit scenarios above.

## Other findings
- `include/Clip.h:133` `Clip::endPosition()` adds `m_startPosition + m_length` in int and can itself wrap near INT_MAX; `Clip::sourceFrameAt` (`Clip.h:448`) and `timelinePosAt` (`Clip.h:455`) also add ticks in int. Not changed here (shared by every clip type).
- `SampleClip::setStartTimeOffset` (`src/core/SampleClip.cpp:603`) converts ticks to an int frame count without a range check (noted by `ClipConsolidateTest.cpp:414`).

Delegation: Haiku was started once to build and run W3EngineTest; it stopped while the build was still running, so I finished the build and test runs myself.

### ASK answers
- Red/green: with the fix reverted ctest EXIT=8 (both new tests FAIL, values above); with it EXIT=0 (test-red-2.log, test-green-3.log).
- Deterministic: the tests inject fixed tick values (`TimePos(0)`, `INT_MAX` offset, a start at `INT_MAX - 5 - length`) and read pure functions of the clip; no timers, sleeps or threads.
- Complete: every tick add/sub in `ClipPreFades.cpp` was widened (origin, endFrame, window `from`, spanStart, spanEnd); `leadTicks`/`tailTicks` only clamp bounded values. Callers of `prefades::*` (SampleTrack scheduling, SamplePlayHandle) take the same `TimePos`/`SampleWindow` types, unchanged. Siblings in `Clip.h` are listed under Other findings.
- Collateral: results for in-range values are identical (same arithmetic, wider type); the existing W3EngineTest, ClipOffsetFade, ClipOffsetFadePair, ClipFadesRender and SampleClipWindowRemainder tests pass. No saved-data format or limit changed.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE reference is needed.

FALSE-POSITIVE

# Cluster 5416: "A frozen take can miss its first frames when a block crosses its start"

## Verdict

The finding assumes a render block can begin before the take's `startTicks` and end after it. The
render loop never builds such a block, so `Track::playFrozenTake` has no "crossing" case to handle.
No product code was changed.

## Evidence (file:line)

- `src/core/Song.cpp:636` - `framesToPlay = min(framesUntilNextPeriod, framesUntilNextTick)`.
  `framesUntilNextTick` is `ceil(framesPerTick - frameOffsetInTick)` (`Song.cpp:633`). A block
  handed to a track therefore ends at the next tick boundary and never spans two ticks.
- `src/core/Song.cpp:648-687` - tracks are played only at the first frame of a tick
  (`static_cast<f_cnt_t>(frameOffsetInTick) == 0`), with `getPlayPos()` as the start,
  `framesToPlay` and `frameOffsetInPeriod` as the offset. Every tick start gets exactly one
  `track->play` call, and this is the only call site in `src/` and `include/` outside the pattern
  store (`PatternStore.cpp:62`, `PatternTrack.cpp:126,158`), which always passes a clip number >= 0.
  A frozen take is skipped for those (`InstrumentTrack.cpp:941`, `SampleTrack.cpp:156`).
- `src/core/Song.cpp:594-599` - after a tick boundary the sub-tick remainder is below one frame,
  so the first frame of the new tick still takes the `== 0` branch and is not skipped.
- `src/core/Track.cpp:1568-1575` - the "return when `position < startTicks`" check applies to the
  tick before the take. The next tick, `position == startTicks`, gets its own call in the same
  period (or the next). The take starts there with `offset` equal to the frame offset inside the
  period (`Track.cpp:1638-1639`), so it starts on its own tick's first frame.
- A seek or jump into the middle of the take: `position > startTicks`, and the source start comes
  from `frozenTakeSourceFrame(...)` (`Track.cpp:1605`), so the take starts at the right source frame.
  This path is not affected either.
- The finding's suggested fix (offset the handle to the first in-range frame within a block)
  would be a no-op: `frames` is bounded by the tick, so no block holds frames of two ticks.
  `playFrozenTake` leaving `frames` unused (`Track.cpp:1552`) is deliberate.

## Commands

I did not build or run tests: no product or test file changed, so there is no red/green pair, and
`feature_check.py` has no product file to check. The verdict rests on reading the code above.
This is unverified by a running test.

## Delegation

Haiku was unavailable this session (usage limit); DeepSeek was not used. Nothing here was build or
test work, only code reading, which I did myself.

## Other findings

None.

## Self-check

- Regression test fails without / passes with the change: not applicable. The verdict is
  FALSE-POSITIVE and no product code changed. The manifest carries a `code-reference` instead.
- Deterministic test: no test was added.
- Fix at the cause, every caller and sibling checked: there is no fix. Callers checked: the only
  per-tick caller is `Song.cpp:687`, and the pattern-store paths pass a clip number >= 0, so they
  skip the take.
- No collateral damage: no product, save-format or command file was touched.
- Verdict evidence: `src/core/Song.cpp:633-636` and `Song.cpp:648-687`, as above.

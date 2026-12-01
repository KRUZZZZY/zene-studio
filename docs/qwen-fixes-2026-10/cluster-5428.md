FIXED

# Cluster 5428 - replacing a freeze lost the previous freeze's muted-clip record

## Verdict and evidence

REAL at the `Track::freezeTo` level. `src/core/Track.cpp` `Track::freezeTo()` muted the new take's clips and then
overwrote `m_frozen.mutedClips` (`m_frozen.mutedClips = mutedClips;`) without releasing the clips named by the take it
replaced. `Track::unfreeze()` (`src/core/Track.cpp`, restores only `m_frozen.mutedClips`) could then never unmute them.

Reach: every control-surface caller already refuses a second freeze (`src/core/ControlCommandsFreeze.cpp:185`
`track->isFrozen()` refusal, `src/core/BatchFreeze.cpp:92`, `src/core/ControlCommandsRenderBounce.cpp:424`, and the async
bounce re-checks a track-XML fingerprint that includes the frozen attributes, `ControlCommandsRenderBounce.cpp:93-98,173`).
So the loss is reachable only through the `Track::freezeTo` API itself; the fix is defence at the cause, not a behaviour
change for those callers.

## Fix

`src/core/Track.cpp` `Track::freezeTo()`: after the take file opened successfully and under the render lock, call the
existing helper `unmuteFrozenClips(m_frozen.mutedClips, m_clips)` before muting the new list and overwriting the record.
A failed freeze (unopenable file, bad region) returns earlier and leaves the previous freeze untouched. The first
freeze (empty record) is a no-op, so nothing else changes. No audio-thread code, no new command, no header change.
Registered in `tests/upstream-modifications.txt`.

## Regression test

`tests/src/core/FreezeRegionRepairTest.cpp` `replacingAFreezeReleasesTheClipsTheOldOneMuted`: freeze region A (one clip
muted), freeze B over it, assert no clip is muted, `unfreeze()`, assert no clip is muted. Deterministic, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5428.r1/logs)

- 4b: `git diff -- src/core/Track.cpp > fix.patch && git apply -R fix.patch` EXIT=0 (fix removed)
- RED build: `cmake --build build --target zene FreezeRegionRepairTest -j4` (build-1-red.log) EXIT=0
- RED test: `cd build/tests && ctest -R FreezeRegionRepairTest --output-on-failure` (test-1-red.log) EXIT=8;
  `FAIL! replacingAFreezeReleasesTheClipsTheOldOneMuted() 'noClipMuted(track)' returned FALSE`
  (FreezeRegionRepairTest.cpp:298), 14 other tests passed.
- `git apply fix.patch` EXIT=0 (fix restored)
- GREEN build: same build command (build-2-green.log) EXIT=0
- GREEN test: `ctest -R FreezeRegionRepairTest` (test-2-green.log) EXIT=0, 100% passed (1/1 ctest, all 15 functions)
- Family: named-target build of BounceInPlaceTest BatchFreezeTest FrozenTakeHandoffTest FrozenTakeRoundTwoTest
  MixerBusFreezeTest MixerBusFreezeMenuTest EXIT=0 (build-3-family.log; the guard refuses a bare full build, EXIT=97
  in build-3-all.log). `ctest -R "Freeze|FrozenTake|BatchFreeze|BounceInPlace|RenderBounce"` (test-3-family.log)
  EXIT=8: 7 passed, 2 skipped, 1 failed: `ControlFreezeCommandsTranscript` (#899).

## Unverified / not clean

- `ControlFreezeCommandsTranscript` fails here with its own message "no audible instrument in this build: Skipped, never
  Passed" right after `plugin.list` returned `loadable_count:0`, before any freeze command ran (test-3-family.log). The
  same environmental failure is documented in `docs/qwen-fixes-2026-10/cluster-5415-port.md:115` and
  `cluster-new-p14-353.md:35,40` (exits 77 when no instrument, `tests/control-freeze-commands-transcript.py:488-489`).
  I did not run it against the unfixed binary, so "pre-existing" rests on that documentation and the log, not a
  before/after run.
- Gates: `python3 .../qwen/feature_check.py <worktree>` EXIT=1 with NO table (gates-1.log): the script's baseline step runs
  `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the bunny-guard refused it ("not allowed in a
  Bunny lane"). I did not work around the guard. So complexity / file-length / registration gates were NOT run by me.
  By hand: the change adds one line plus comment to an existing function (no new function, CCN unchanged), no new file,
  the test file grows by one short function, and the Track.cpp registration line was added.
- TSan not available; race reasoning: the new unmute runs inside the same `requestChangesGuard()` render-lock scope as
  the existing clip muting and take overwrite, so the render thread sees either the old or the new state.

## Other findings

None.

Delegation: Haiku ran the RED build+test, the GREEN build+test+family runs and the (blocked) gate run; I wrote the fix,
the test and this report and checked each result against the logs.

## Self-check

- Red/green: with `src/core/Track.cpp` reverted (`git apply -R fix.patch`) the new test fails, ctest EXIT=8
  (test-1-red.log, FreezeRegionRepairTest.cpp:298); with the fix re-applied it passes, EXIT=0 (test-2-green.log).
- Deterministic: the test uses a `QTemporaryDir`, a generated WAV (`taketest::writeToneWav`) and
  `arrangement::isolateRegion` tick positions only; it calls `freezeTo`/`unfreeze` directly and never plays audio, so there
  is no timing, sleep or thread race.
- Complete: callers of `freezeTo` are `ControlCommandsFreeze.cpp:224`, `ControlCommandsRenderBounce.cpp:201`,
  `BatchFreeze.cpp:126`; each already refuses an already-frozen track first (lines cited above), so none changes behaviour.
  Siblings `unfreeze()` and `clearFrozenTake()` already release/clear correctly; project load
  (`loadFrozenTake`, Track.cpp ~995-1007) does not go through `freezeTo`.
- No collateral damage: the new call is a no-op when no earlier take exists (empty record), so first freezes, saved files
  and loads are unchanged; no limit or check was added; a failed freeze returns before the new call and leaves the old take
  intact. No audio-thread code, no new control command, no header change.
- Gate step: BLOCKED in this lane (see Unverified). `feature_check.py` could not run its baseline checkout under the
  bunny-guard, so the submit check's "gates" row stays FAIL for that reason, not for a gate finding.

FIXED

# Cluster 5088 - Link phase is wrong outside 4/4

## Verdict: REAL

`LinkSyncEngine::enginePhaseBeats()` (src/core/LinkSync.cpp, was :472-485) took
`(ticks % song->ticksPerBar()) / ticksPerBar * link::BeatsPerBar(4)`. `Song::ticksPerBar()`
is `DefaultTicksPerBar * num / den` (include/TimePos.h:149), so in 3/4 it is 144 and
tick 48 gave 48/144*4 = 1.333 beats. A Link beat is a quarter note =
`DefaultTicksPerBar / 4` = 48 ticks (the same constant `AbletonLinkBridge.cpp:44`,
`LinkPhaseLock.cpp:45` and `LinkAudioFollower.cpp:46` use; `AbletonLinkBridge::enginePhase`,
AbletonLinkBridge.cpp:233, already counted quarter-note ticks, so only the zene-link-style
path was wrong). The same bar-modulo also wrapped the phase at the song bar rather than at
the quantum (5/4, quantum 4, tick 192 gave 3.2 instead of 0).

## Fix

src/core/LinkSync.cpp `enginePhaseBeats()`: `beats = playPosTicks / (DefaultTicksPerBar / 4.0)`,
then `wrapPhase(beats, quantum)`. In 4/4 with the default quantum the result is identical to
before. In 4/4 with a quantum above 4 the phase now runs over the whole quantum (before it
reset every bar, which disagreed with `phaseOf()` that wraps at the quantum). No header,
audio-thread, command or save-format change (UI-thread read only).

## Regression test

tests/src/core/LinkEnginePhaseTest.cpp (new; registered in tests/CMakeLists.txt and
tests/fork-sources.txt). No timing: it sets the playhead and time signature directly and
reads `enginePhaseBeats()` through a friend accessor. Slots: threeFourPhaseCountsQuarterNotes,
sixEightPhaseCountsQuarterNotes, fourFourPhaseIsUnchanged, phaseWrapsAtTheQuantumNotTheBar.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5088.r1/logs)

- RED, fix reversed (`git diff -- src/core/LinkSync.cpp > fix.patch && git apply -R fix.patch`,
  build-5.log EXIT=0, then `ctest -R LinkEnginePhaseTest` in build/tests, test-3.log): EXIT=8,
  3 of 6 slot checks fail on behaviour, e.g. `Actual phaseAt(3, 4, TicksPerQuarter): 1.3333 / Expected 1`
  (also first RED before the fix, test-1.log: EXIT=8).
- GREEN, `git apply fix.patch`, rebuild (build-6.log EXIT=0), `ctest -R LinkEnginePhaseTest`
  (test-4.log): EXIT=0.
- Family: `ctest -R 'LinkEnginePhaseTest|ControlLinkCommandsTest|LinkPhaseLockTest'` (test-2.log): EXIT=0, 3/3 passed.
- Gates: `feature_check.py` (gates-N.log, see Self-check).

## Other findings

- `link::BeatsPerBar` (include/LinkSync.h:79) is no longer used by enginePhaseBeats; left in place (not removed in this fix).

## Gates

`python3 .../feature_check.py <worktree>` (gates-3.log): EXIT=0, all eight rows PASS (an earlier run, gates-1/2.log,
failed fork-sources / all-sources-reproduce because tests/all-sources.txt did not yet list the new test; added it).
`submit_check.py <worktree> 5088` (submit-1.log): EXIT=0, RESULT PASS.

## Self-check

- Red/green: with src/core/LinkSync.cpp reverted via `git apply -R fix.patch`, `ctest -R LinkEnginePhaseTest` EXIT=8
  (3 behavioural failures, `Actual 1.3333 / Expected 1`); with the patch re-applied EXIT=0. The test builds in both states
  (it only uses code on the base branch: friend accessor, Song/Timeline setters).
- Deterministic: no clocks, sleeps or threads. It injects the time signature (`MeterModel::setNumerator/Denominator`) and the
  playhead (`Song::setPlayPos`) and reads `enginePhaseBeats()` through the existing `friend struct LinkSyncEngineTestAccess`.
- Complete: `enginePhaseBeats()` is called only from `LinkSyncEngine::report()` (LinkSyncWire.cpp:210), which feeds
  `phaseErrorBeats` and `link.get_state`'s `engine_phase_beats` (ControlCommandsLink.cpp:155). The sibling
  `AbletonLinkBridge::enginePhase` (AbletonLinkBridge.cpp:233) already used quarter-note ticks, as do LinkPhaseLock.cpp:45 and
  LinkAudioFollower.cpp:46; the fix makes the fallback agree. ControlLinkCommandsTest and LinkPhaseLockTest still pass.
- No collateral: read-only UI-thread computation; no saved-data, wire-format, command, header or audio-thread change. 4/4 with the
  default quantum gives the same values as before; only the wrong results (non-4/4, or 4/4 with a quantum above 4, which reset
  every bar) change. No limit or check added. The python two-instance test `ControlLinkSync` was not run here (unverified).
- Verdict is REAL, not ALREADY-FIXED / FALSE-POSITIVE: n/a.

Delegation: Haiku was started once to build and run the new test; it hit the configure guard (`bunny-guard`, cmake EXIT 97) and
reported the target missing, so I ran the builds and test runs myself after a `--target zene` build regenerated the tree.

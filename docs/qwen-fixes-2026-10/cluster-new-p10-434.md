FIXED

# cluster new-p10-434: large frozen audio files overflow the frame-index casts

## Verdict and evidence
REAL. The finding's `src/core/Track.cpp:~1185` has moved; the code is `Track::playFrozenTake`.
Before the fix it handed `static_cast<int>(sourceIn)` and `static_cast<int>(sourceOut)` (both `qint64`) to
`AudioEngine::acquirePooledSampleVoice`, which feeds `Sample::setStartFrame/setEndFrame(int)`
(`include/Sample.h:127-128`, `std::atomic<int>` members). `sourceOut` starts at `m_frozenBuffer->size()`, so a take
over INT_MAX frames wrapped negative; a pass whose `sourceIn` is past INT_MAX wrapped to a wrong region. The
sibling casts in `src/core/SampleClip.cpp:923-924` and `src/core/ClipPreFades.cpp:136-137` are clip windows, not the
frozen-take path named by the finding; they are listed under Other findings.

## Fix
`Track::frozenTakeSampleWindow(qint64 in, qint64 out, int& windowIn, int& windowOut)` (`include/Track.h`,
`src/core/Track.cpp`, next to `frozenTakeSourceFrame`): the end is cut to INT_MAX (the playable part of a very long
take); a start that is negative or at/after the cut end is refused. `playFrozenTake` calls it where it previously
compared `sourceIn >= sourceOut`, before a voice slot is claimed, and passes the narrowed ints to
`acquirePooledSampleVoice`. A refused pass resets `m_frozenTakePlaying` exactly as the old empty-window return did.
Pure arithmetic: nothing new allocates, locks or logs on the audio thread. No control command added. Wider
`Sample` indices were not chosen: they would change a shared realtime class and every caller.
Normal windows (< INT_MAX) are returned unchanged, so saved projects and existing playback are unaffected.

## Regression test
`tests/src/core/FreezeRegionRepairTest.cpp`, `FreezeRegionRepairTest::frozenTakeSampleWindowNeverWraps`
(deterministic, pure function; a real >2 GiB-frame buffer is not practical in a unit test).
Cases: normal window unchanged; end INT_MAX+5000 is cut to INT_MAX; start INT_MAX, INT_MAX+1 and 2^32+10 refused;
empty and negative starts refused.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-434.r1/logs)
- RED (helper present with the old plain-cast behaviour): `cmake --build build --target zene FreezeRegionRepairTest -j4`
  EXIT=0 (build-red.log); `cd build/tests && ctest -R FreezeRegionRepairTest --output-on-failure` EXIT=8
  (test-red.log): `FAIL! frozenTakeSampleWindowNeverWraps ... Actual (out): -2147478649 Expected: 2147483647`,
  FreezeRegionRepairTest.cpp:374.
- GREEN: build EXIT=0 (build-green.log); `ctest -R FreezeRegionRepairTest` EXIT=0 (test-green.log).
- 4b: `git apply -R helper-fix.patch` EXIT=0 (a patch of only the narrowing body of the helper; reversing the whole
  `fix.patch` would also remove the helper and give a compile error, not a test failure); build EXIT=0
  (build-4b-reverted.log); `ctest -R FreezeRegionRepairTest` EXIT=8 (test-4b-reverted.log), same FAIL line
  (-2147478649). `git apply helper-fix.patch` EXIT=0; build EXIT=0 (build-4b-restored.log); ctest EXIT=0
  (test-4b-restored.log).
- Family: `ctest -R "Frozen|Freeze"` EXIT=8 (test-family.log): FrozenTakeHandoffTest, FrozenTakeRoundTwoTest,
  FreezeRegionRepairTest pass; ControlFreezeTracksTranscript and ControlBusFreezeTranscript skipped ("no audible
  instrument in this build"); BatchFreezeTest, MixerBusFreezeTest, MixerBusFreezeMenuTest "Not Run" (executables
  not built in this tree; I did not build them); ControlFreezeCommandsTranscript "Failed". Its log ends with
  `PASS: no audible instrument in this build: Skipped, never Passed` right after `plugin.list` returned no loadable
  instrument, i.e. the script exits at its skip point before any freeze/playback. Its CMake entry
  (`tests/CMakeLists.txt:7422-7425`) has no SKIP_RETURN_CODE 77 unlike the sibling transcripts. I believe this is
  environmental and unrelated to this change, but I did not rerun it on the unfixed tree to prove that.
- Gate: `python3 .../feature_check.py <worktree>` EXIT=0, all 8 rows PASS (gate-final.log).

Registration: `include/Track.h`, `src/core/Track.cpp` and the test file are already in
`tests/upstream-modifications.txt` / existing; no new product file.

## Other findings
- `src/core/SampleClip.cpp:923-924` and `src/core/ClipPreFades.cpp:136-137` also cast `qint64` window bounds to
  `int` for `Sample`. Not changed here (clip windows, outside this finding).
- `ControlFreezeCommandsTranscript` is reported Failed instead of Skipped when no instrument is loadable (see above).

Delegation: Haiku ran the RED build+test, and the GREEN build, family ctest and 4b revert/restore sequence; I
read the logs/exit codes it reported and wrote the code, test, patch and this report myself.

## Self-check
- Test fails reverted / passes with the fix: with `helper-fix.patch` reverted `ctest -R FreezeRegionRepairTest` EXIT=8
  (FAIL at FreezeRegionRepairTest.cpp:374, out=-2147478649); with it applied EXIT=0 (see Commands above; logs
  test-4b-reverted.log / test-4b-restored.log).
- Deterministic: the test calls the pure static helper with fixed qint64 values (INT_MAX+5000, INT_MAX, INT_MAX+1,
  2^32+10, 0/negative); no clocks, sleeps, threads or engine state. The helper is the seam, because a >2 GiB-frame
  buffer cannot be built in a unit test.
- Complete / siblings: the only caller of `acquirePooledSampleVoice` that narrows a `qint64` from a take is
  `Track::playFrozenTake` (`src/core/Track.cpp:1652`); the other callers (MetronomeOptions.cpp:171,
  FrozenTakeRoundTwoTest/FrozenTakeHandoffTest) pass small or already-int values. The two other `Sample` window
  casts (SampleClip.cpp:923, ClipPreFades.cpp:136) are clip-window paths outside this finding, listed above.
- No collateral damage: windows below INT_MAX return identically (cases 1 of the test); nothing is saved or loaded
  differently (no XML change); the only new refusal is a start >= INT_MAX frames (~13.5 hours at 44.1 kHz), which
  `Sample`'s int indices could never have played correctly. Audio thread: pure arithmetic, no allocation/lock/log.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED).

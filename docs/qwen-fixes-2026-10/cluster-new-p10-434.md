FIXED

# cluster new-p10-434: large frozen audio files overflow the frame-index casts

## Verdict and evidence
REAL. The finding's `src/core/Track.cpp:~1185` has moved; the code is `Track::playFrozenTake`.
Before the fix it handed `static_cast<int>(sourceIn)` and `static_cast<int>(sourceOut)` (both `qint64`) to
`AudioEngine::acquirePooledSampleVoice` (`src/core/AudioEngine.cpp:267`, `int` bounds), which feeds
`Sample::setStartFrame/setEndFrame(int)` (`include/Sample.h:127-128`). `sourceOut` starts at
`m_frozenBuffer->size()`, so a take over INT_MAX frames wrapped negative and the pool refused it
(`AudioEngine.cpp:270`); a pass whose `sourceIn` is past INT_MAX wrapped to a low frame and played the wrong region
of the take (2^32+10 became frame 10, which the regression test now observes).

## Fix (round 1, unchanged)
`Track::frozenTakeSampleWindow(qint64 in, qint64 out, int& windowIn, int& windowOut)` (`src/core/Track.cpp:1560`,
declared in `include/Track.h`): the end is cut to INT_MAX (the playable part of a very long take); a start that is
negative or at/after the cut end is refused. `playFrozenTake` calls it (`src/core/Track.cpp:1641`) where it
previously compared `sourceIn >= sourceOut`, before a voice slot is claimed, and passes the narrowed ints to
`acquirePooledSampleVoice` (`src/core/Track.cpp:1663`). A refused pass resets `m_frozenTakePlaying` exactly as
the old empty-window return did. Pure arithmetic: nothing new allocates, locks or logs on the audio thread. No
control command added. Windows below INT_MAX are returned unchanged, so saved projects and existing playback are
unaffected.

## Round 2: the regression now covers the production path
The reviewer showed that round 1's test called only the helper and still passed with the original caller restored.
Changes in this round:
- Test seam, LMMS_TESTING only, with no header change: `s_frozenTakeWindowProbeForTest` (`src/core/Track.cpp:108`),
  the free function `lmms::setFrozenTakeWindowProbeForTest` (`src/core/Track.cpp:276-280`), and the probe call in
  `playFrozenTake` (`src/core/Track.cpp:1635-1637`). The probe call sits after `sourceIn`/`sourceOut` are computed
  and before they are narrowed. `sourceIn` lost its `const` so the probe can rewrite it. In product builds the code
  is unchanged.
- New test file `tests/src/core/FrozenTakeWindowBoundsTest.cpp`, registered in `tests/CMakeLists.txt`,
  `tests/fork-sources.txt` and `tests/all-sources.txt`. Round 1's `frozenTakeSampleWindowNeverWraps` moved here from
  `FreezeRegionRepairTest.cpp`, which is back to its base content, because the extra tests pushed that file past the
  500-code-line gate (gate-1: `NEW: new file over 500 lines: FreezeRegionRepairTest.cpp (582)`).
  `tests/upstream-modifications.txt` gained a line for the Track.cpp seam.
- `frozenPassCutsAnEndBeyondIntMax` freezes a whole-track take from a 2 s, 44.1 kHz tone and injects
  [0, INT_MAX+5000). It then calls `track->play(TimePos(10), framesPerPeriod, 0, -1)` (the production
  `playFrozenTake`) and renders one period with the song stopped, which moves the queued handle into
  `audio->playHandles()`. It counts the track's frozen pool voices and their `totalFrames()`, then removes them.
  Expected: played, exactly one voice, length within 256 frames of INT_MAX (scaled by the output/take rate).
- `frozenPassBeyondIntMaxIsRefusedAndReleasesItsLatch` runs three passes on the same track. Injecting
  [2^32+10, 2^32+500) must queue no voice and `play()` must return false. [INT_MAX+1, INT_MAX+9000) must also queue
  no voice. Then [10, 500) must give exactly one 490-frame voice, which proves the refusals released the pass latch.
- The one render is safe with the injected windows. `SamplePlayHandle::play` (`src/core/SamplePlayHandle.cpp:624-748`)
  renders at most one period from the window start through a fixed 256-frame stage (`src/core/Sample.cpp:211-251`).
  The voice does not loop and no allocation is sized by the window, so only frames near the window start (0 or 10)
  are read. Those frames are inside the 88200-frame buffer. Every voice is removed with
  `removePlayHandlesOfTypes` before the next pass. That call disposes synchronously and calls
  `frozenVoiceFinished` (`AudioEngine.cpp:422`), so no wait is needed. The test has no sleeps, clocks or threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-434.r2/logs)
`fix.patch` restores only the original caller hunk (the three `frozenTakeSampleWindow` lines become
`static_cast<int>(sourceIn)` / `static_cast<int>(sourceOut)` / `if (sourceIn >= sourceOut)`) and keeps the helper and
the seam. Reversing the whole product diff would delete the seam and the helper and give a link error, not a test
failure. The red control is therefore exactly the caller behaviour the reviewer restored.
- `cmake --build build --target zene FrozenTakeWindowBoundsTest FreezeRegionRepairTest -j4` EXIT=0 (build-6.log).
  Two earlier attempts failed and are recorded: build-4.log EXIT=2 (the new target was not yet in the top-level
  Makefile) and build-5.log EXIT=2 (a missing `}` in the new file, which I then fixed).
- Green, `cd build/tests && ctest -R "FrozenTakeWindowBoundsTest|FreezeRegionRepairTest|FrozenTakeHandoffTest|FrozenTakeRoundTwoTest" --output-on-failure`:
  EXIT=0, `100% tests passed out of 4` (test-green-7.log).
- RED: `git apply -R logs/fix.patch` EXIT=0. `cmake --build build --target zene FrozenTakeWindowBoundsTest -j4` EXIT=0
  (build-red-8.log). `cd build/tests && ctest -R FrozenTakeWindowBoundsTest --output-on-failure` EXIT=8
  (test-red-8.log):
  - `FAIL! : FrozenTakeWindowBoundsTest::frozenPassCutsAnEndBeyondIntMax() 'pass.played' returned FALSE. (a window ending past INT_MAX was refused instead of cut)`
  - `FAIL! : FrozenTakeWindowBoundsTest::frozenPassBeyondIntMaxIsRefusedAndReleasesItsLatch() 'refusedPass(playInjectedPass(track, wrapOffset + 10, wrapOffset + 500))' returned FALSE. (a window at 2^32 + 10 wrapped to frame 10 and queued a voice)`
  - `Totals: 3 passed, 2 failed`
- GREEN: `git apply logs/fix.patch` EXIT=0. Build EXIT=0 (build-green-9.log).
  `ctest -R FrozenTakeWindowBoundsTest --output-on-failure -V` EXIT=0, `Totals: 5 passed, 0 failed` (test-green-9.log).
- The same red/green ran earlier with the tests inside FreezeRegionRepairTest: test-red-2.log EXIT=8 (the same two
  FAILs, `Totals: 15 passed, 2 failed`) and test-green-2.log EXIT=0.
- Gate: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, all 8 rows PASS
  (gate-3.log). This ran after `git add` of the new file. gate-2.log (EXIT=1, fork-sources / all-sources-reproduce)
  ran before it was tracked, because the manifest recipe derives its entries from tracked files.

## Other findings
- `src/core/SampleClip.cpp:923-924` and `src/core/ClipPreFades.cpp:136-137` also cast `qint64` window bounds to
  `int` for `Sample`. Not changed here (clip windows, outside this finding).
- `ControlFreezeCommandsTranscript` is reported Failed instead of Skipped when no instrument is loadable (round 1).
- In a fresh tree, a new test target named on the top-level `cmake --build` is not found until a second
  invocation, because make reads the top-level Makefile before the reconfigure (build-4.log).

Delegation: Sonnet wrote the two production-path tests to my design and checked that the one-period render is safe
(file:line above). Haiku ran the red/green build and ctest cycles (twice) and the first gate run. DeepSeek built
FrozenTakeHandoffTest/FrozenTakeRoundTwoTest, ran the family ctest (EXIT=0, 3/3) and found the file-length gate
failure. Its log directory was read-only, so it wrote those logs to its own sandbox /tmp, which does not
exist on this host; the same family result is in test-green-7.log (4/4) and the gate result in gate-3.log. I added the seam, moved the
tests into the new file, fixed its brace, did the registrations, ran build-5/build-6 and gate-3, and wrote this report.

## Self-check
- Test fails without the fix and passes with it: with the original caller restored (`git apply -R fix.patch`),
  `ctest -R FrozenTakeWindowBoundsTest` EXIT=8, failing cases (a) and (b) (test-red-8.log). With the fix,
  EXIT=0 (test-green-9.log). It drives `Track::play` -> `playFrozenTake` and observes the pooled voice it queues, not
  the helper alone.
- Deterministic: the windows are injected through the LMMS_TESTING probe, rendering is deterministic
  (`AudioEngineWorkerThread::setDeterministicProcessing(true)`, audio device stopped), and there is no
  `QTest::qWait`, sleep, clock or thread. No QSKIP or QEXPECT_FAIL.
- Complete / siblings: `playFrozenTake` is the only caller that narrows a take's `qint64` window into
  `acquirePooledSampleVoice`. MetronomeOptions.cpp:171 passes `int(buffer->size())` of a small click, and the other
  callers are tests. Both narrowing bounds go through the one helper.
- No collateral damage: windows below INT_MAX pass unchanged (`frozenTakeSampleWindowNeverWraps` case 1, and the
  [10, 500) pass gives a 490-frame voice). The existing FreezeRegionRepair/FrozenTake tests pass (test-green-7.log),
  and no save/load format changed. The seam compiles only under LMMS_TESTING and is a null-pointer check on a
  test-only path. Nothing new allocates, locks or logs on the audio thread.
- Complexity / file length: the gate's complexity and file-length rows PASS ("no new item in your files"). The new
  file has 208 lines.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED).

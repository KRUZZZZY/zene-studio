FIXED

# cluster new-p10-181: controller lanes from unselected comp lanes

## Verdict
FIXED in round 2. Round 1 found the unselected-lane gate already present (commit `ca5b5f5a10`) and returned ALREADY-FIXED; the reviewer showed the gate alone is incomplete: with the comp going lane A -> lane B -> lane A, A's cached `ControllerLane::lastSent` (include/MidiClipControllers.h:94) still equals A's value when A returns, so `playClipControllers` (src/tracks/InstrumentTrackNotes.cpp:180, `value == lane.lastSent` -> skip) sends nothing and B's value stays on the instrument.

## Cause and fix
`src/tracks/InstrumentTrack.cpp:1039-1049` (InstrumentTrack::play): a clip with controller lanes that the comp does not select (`compPlays` false, `_clip_num < 0`) now resets its lanes' `lastSent` to -1 each pass, the same reset the existing clip-unmute path uses (`controllerResumed`). When the comp selects the lane again, its held value goes out again. Selected lanes behave exactly as before; unselected lanes still send nothing.
- Realtime: only int stores to `mutable` audio-thread-owned fields (the fields `playClipControllers` already writes under play()'s tryLock); no allocation, lock, wait or log. Single writer (the audio thread), so no new race; TSan not run (unavailable locally).
- Siblings: the only caller of `playClipControllers` is InstrumentTrack.cpp (the edited block). Notes use the same `compPlays` at ~InstrumentTrack.cpp:1083 and have no cached send state. Tracks with no comp/audition get `compPlays` == true (InstrumentTrack.cpp:905), so nothing changes for old projects; `_clip_num >= 0` (clip editor play) still bypasses the comp.
- Complexity: play()'s branch count in that block is unchanged (if, ||, if, if, for before and after); no new function.

## Regression test
`tests/src/tracks/TakeLaneCompPlaybackTest.cpp`, slot `controllerValueIsRestoredWhenTheCompReturnsToALane`: two overlapping clips (lane 0 CC7=64, lane 1 CC7=100), segments A[0,96) B[96,192) A[192,384); `track->play` at injected ticks 0, 96, 192; asserts `MidiPort::outputEventsWritten()` goes +1, +1, +1. Deterministic: injected positions and event counters only, no timing. The existing `controllerLanesFollowTheComposite` (unselected lane sends nothing; audition sends) is kept unchanged.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-181.r2/logs)
- RED (test added, no fix): `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` EXIT=0 (build-1-red.log); `cd build/tests && ctest -R TakeLaneCompPlayback --output-on-failure` EXIT=8 (test-1-red.log): `FAIL! controllerValueIsRestoredWhenTheCompReturnsToALane() Actual (port->outputEventsWritten()): 2 Expected (written + 3): 3, Loc TakeLaneCompPlaybackTest.cpp(755)`.
- GREEN (fix): build EXIT=0 (build-2-green.log); ctest EXIT=0, 1/1 passed (test-2-green.log).
- 4b: `git diff -- src/tracks/InstrumentTrack.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build EXIT=0 (build-3-red.log); ctest EXIT=8, 20 passed 1 failed, same FAIL (Actual 2, Expected 3, line 755) (test-3-red.log); `git apply fix.patch` EXIT=0; build EXIT=0 (build-4-green.log); ctest EXIT=0 (test-4-green.log).
- Family: `ctest -R 'NoteEditingCommands|InstrumentRouting|NotePlayback|TakeLane' --output-on-failure` EXIT=0, 7/7 passed: InstrumentRoutingTest, TakeLaneCompTest, TakeLaneTest, NoteEditingCommandsTest, NotePlaybackTest, TakeLanesPanelTest, TakeLaneCompPlaybackTest (test-5-family.log; builds build-5-family.log, build-5-family-takelane.log EXIT=0). A first family ctest run exited 8 only because three TakeLane executables were not yet built; after building them it passed.
- Gates: `feature_check.py` EXIT=1 (gates-1.log): crashed before printing a table, because its own baseline step `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` was refused by bunny-guard. Tooling block, not worked around; no gate result was established. Registration: both changed files are already listed in tests/upstream-modifications.txt (InstrumentTrack.cpp, TakeLaneCompPlaybackTest.cpp) and tests/CMakeLists.txt; no new file.

## Self-check
- Test fails with the fix reverted and passes with it: ctest EXIT=8 (test-3-red.log) vs EXIT=0 (test-4-green.log), see 4b above.
- Deterministic: `track->play(TimePos(0/96/192), frames, 0, -1)` with injected positions; assertions on a port event counter; no sleeps, timers, threads.
- Complete at the cause: the stale send cache is reset wherever a lane stops being played (unselected -> this change; muted clip -> existing `controllerResumed` reset). One caller of `playClipControllers`; the notes path has no cache.
- No collateral damage: no save-format or data change; non-comped tracks never reach the new reset (compPlays true); a lane that is selected sends exactly as before.
- Evidence for the finding: the unselected-lane gate at InstrumentTrack.cpp:1039-1049 plus this reset; fix commit for the gate `ca5b5f5a10`.

Delegation: Haiku ran every build and ctest run (red, green, 4b revert/reapply, family) and reported exit codes; I wrote the test, the fix and this report and checked the diff.

## Other findings
- tools: `feature_check.py` cannot run in a Bunny lane (bunny-guard refuses its baseline `git checkout --detach`), so the gate table cannot be produced from this session.

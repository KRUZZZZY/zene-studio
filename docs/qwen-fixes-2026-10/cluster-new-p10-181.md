ALREADY-FIXED

# cluster new-p10-181: controller lanes from unselected comp lanes still play

## Verdict
ALREADY-FIXED on this branch. Commit `ca5b5f5a10` ("cluster 4172: gate clip controller lanes by the take composite", batch new-p16-89) is an ancestor of HEAD (`git merge-base --is-ancestor ca5b5f5a10 HEAD` -> EXIT=0).

## Code evidence
- `src/tracks/InstrumentTrack.cpp:1039-1048`: `playClipControllers` is only called when `_clip_num >= 0 || compPlays(c, clipStart + startTimeOffset + cur_start + passBase)`. This is the same `compPlays` gate (`InstrumentTrack.cpp:901-909`, audition lane first, then `comp.resolve(songTick)` lane == `clip->laneIndex()`) that the per-note check uses at `InstrumentTrack.cpp:1081`. The finding ("runs before compPlays and has no comp-lane check of its own") describes the pre-4172 code.
- Existing regression test: `tests/src/tracks/TakeLaneCompPlaybackTest.cpp` slot `controllerLanesFollowTheComposite` (~line 716): a controller lane on lane 1 while the comp selects lane 0 writes no MIDI event; auditioning lane 1 writes one.

## Proof the test catches the bug (run this session)
1. Unmodified source: build `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` EXIT=0 (logs/build-1.log); `cd build/tests && ctest -R TakeLaneCompPlayback --output-on-failure` EXIT=0, 1/1 passed, slot PASS, 20 passed 0 failed (logs/test-1.log, test-1-v2.log).
   (logs/build-2-red.log and test-2-red.log are misnamed: that run was also on unmodified source, EXIT=0 and EXIT=0.)
2. Temporarily removed the compPlays condition (`if (!c->controllers().empty())` only): build EXIT=0 (logs/build-3-red.log); ctest EXIT=8 (logs/test-3-red.log): `FAIL! controllerLanesFollowTheComposite() Actual (port->outputEventsWritten()): 1 Expected (written): 0, Loc TakeLaneCompPlaybackTest.cpp(716)`; 19 passed, 1 failed.
3. Restored the file (`git checkout -- src/tracks/InstrumentTrack.cpp`, byte-identical to the saved original): build EXIT=0 (logs/build-4-green.log); ctest EXIT=0, 100% passed (logs/test-4-green.log).
No product code changed in the final commit; only this report is added.

## Notes / unverified
- The test log warns the `tripleoscillator` plugin was not found in the test environment; the test asserts on MIDI-port output counts, which do not depend on the instrument, and its audition half proves the positive path. TSan not run (not available locally); the gate adds no allocation, lock or log on the audio path.
- Gates (feature_check.py) were not run: no product change.

Delegation: Haiku ran the builds and ctest runs (4 runs) and read the logs; I made the verdict, the temporary red edit and the restore.

## Other findings
None.

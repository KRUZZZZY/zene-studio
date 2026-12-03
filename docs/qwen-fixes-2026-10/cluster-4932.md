FIXED

# Cluster 4932 - the land transaction inverse deletes only the first clip

## Verdict: REAL
`src/core/ControlCommandsSessionRecordLand.cpp` (registerRecordLand, the `__transaction` block near :483-512)
counted every landed pair into `clips` but published `clip.delete` for the FIRST landed clip only as the
advertised inverse. Replaying it after a two-clip pass left the second clip behind. The pass really is
reversed by its single composite ProjectJournal checkpoint (`checkpointLandTracks`, one `control.undo`).

## Fix
Same file: the advertised inverse is now `control.undo` with empty args, and the mechanism text says why.
The `before` payload (track, track_index, lands_created) is unchanged. No control command added; one
registration site, schema and result fields unchanged. `src/core/ControlCommandsSessionRecordLand.cpp` is
already listed in tests/fork-sources.txt:1915, so no registration change.
Siblings checked: other multi-clip handlers (e.g. ControlCommandsClipArrange.cpp:88/204/334) already
advertise `control.undo`; no test or code reads `lands_created` or the old `clip.delete` inverse of this command.

## Regression test
`tests/src/core/ControlSessionRecordLandUndoTest.cpp`, case `theAdvertisedInverseOfAMultiClipPassReversesEveryClip`:
lands two clips, reads the recorded transaction through `control.transactions`, asserts the inverse op is
`control.undo`, replays exactly the advertised inverse and asserts zero clips remain. Deterministic (no clock).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4932.r1/logs)
- fix.patch = `git diff -- src/core/ControlCommandsSessionRecordLand.cpp`; `git apply -R fix.patch` EXIT=0
- RED (fix reverted): `cmake --build build --target zene ControlSessionRecordLandUndoTest -j4 > build-red.log` EXIT=0;
  `cd build/tests && ctest -R ControlSessionRecordLandUndo --output-on-failure > test-red.log` EXIT=8:
  FAIL at ControlSessionRecordLandUndoTest.cpp:179, actual "clip.delete", expected "control.undo".
- `git apply fix.patch` EXIT=0
- GREEN: `cmake --build build --target zene ControlSessionRecordLandUndoTest ControlSessionRecordLandTest -j4 > build-green.log` EXIT=0;
  `ctest -R ControlSessionRecordLand --output-on-failure > test-green.log` EXIT=0 (ControlSessionRecordLandTest #45 and
  ControlSessionRecordLandUndoTest #670 both passed, 100%).

## Not verified / blocked
- `ctest -R SessionArrangementRecord`: EXIT=8, test not run - its executable is not built in this tree (I did not
  build it). That test exercises the recorder, not this handler.
- Gate script `feature_check.py` (EXIT=1, gates.log): it crashed before printing a table, because its own
  `git checkout --detach` of the baseline tree was refused by bunny-guard ("not allowed in a Bunny lane").
  I did not work around it. Complexity/length gates are therefore unverified; the change adds no function,
  no branch and no file.
- Realtime: change is in a command handler (control thread), nothing on the audio thread. TSan not available.

## Other findings
None.

Delegation: Haiku ran the RED build+test and the GREEN builds+tests and summarised them; I read the tail of the logs myself.

## Self-check
- RED/GREEN: with the product change reverted (`git apply -R fix.patch`) ctest -R ControlSessionRecordLandUndo EXIT=8 (test-red.log, failing at :179); with it applied EXIT=0 (test-green.log, which also passed ControlSessionRecordLandTest).
- Deterministic: no clock or sleep; the recorder ticks are injected (`recordStart/recordStop` with fixed ticks 0/96/192/288) and the undo stack is driven through the engine's ProjectJournal.
- Complete: one `__transaction` site exists for this command (ControlCommandsSessionRecordLand.cpp); clip-arrange siblings already use `control.undo`; nothing else reads the old `clip.delete` inverse or `lands_created`.
- No collateral damage: only the advertised inverse op/args/mechanism text changed; the land behaviour, results, schema, saved data and undo step (one composite checkpoint) are untouched; no limit added.
- Not an ALREADY-FIXED/FALSE-POSITIVE verdict.
- Gates: feature_check.py cannot run in this lane (its baseline `git checkout --detach` is refused by bunny-guard, gates.log); reported as BLOCKED environment issue, not worked around. Change adds no function, branch or file.

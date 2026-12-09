FIXED

# cluster new-p14-334: undoing a track edit stops lane audition

## Verdict and evidence

REAL. The audition is monitoring state that no file or checkpoint carries, but a
journal restore of a Track reloads the track through `Track::loadTrack`, which
resets the take-lane model. `TakeLaneModel::clear()` sets `m_auditionLane = -1`:

- `src/core/TakeLane.cpp:573` `TakeLaneModel::clear()`, and `:582` `m_auditionLane = -1`.
- `src/core/TakeLanePersistence.cpp:146` `TakeLaneModel::loadSettings()` calls `clear()` at `:153`.
- `src/core/Track.cpp` `Track::loadTrack` clears the model before its element walk and reloads `<takelanes>` from the checkpoint.

The documented contract says the audition must not be touched by a load:
`include/TakeLane.h:279-283` ("Monitoring state: not serialized, not journalled,
and not part of operator== (a checkpoint or a file never carries it)") and
`src/core/ControlCommandsCompEdits.cpp:331-344` (`comp.audition`: "Monitoring
state: not saved and not journalled").

Measured before the fix: the new regression test failed with
`Actual (track->takeLanes().auditionLane()): -1`, `Expected (1): 1`
(`logs/test-1-red.log:23-26`).

## Fix

`src/core/Track.cpp:960-966` and `:1086-1093`. `Track::loadTrack` recognises a
journal restore exactly as `TrackContainer::loadSettings` already does
(`element.parentNode().nodeName() == "journaldata"`), remembers the auditioned
lane across the load, and re-applies it at the end only when the restored model
still has that lane. A checkpoint that removes the lane therefore ends the
audition instead of leaving a monitoring lane no take can match. A project load
needs no special case: `clearProject()` has already replaced the tracks, and
`TakeLaneModel::clear()` stays a full reset for every other caller.

No command, journal step or audio-path code was added or changed.

## Commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-334.r1/logs`.
`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-334`.
Test commands run from `$WT/build/tests`.

| Step | Command | Exit |
| --- | --- | --- |
| RED build | `cmake --build build --target TakeLaneCompTest -j4` (`$LOGS/build-1.log`) | 0 |
| RED run | `ctest -R '^TakeLaneCompTest$' --output-on-failure` (`$LOGS/test-1-red.log`) | 8 (19 passed, 1 failed: the new test) |
| GREEN build | `cmake --build build --target TakeLaneCompTest -j4` (`$LOGS/build-2-green.log`) | 0 |
| GREEN run | `ctest -R '^TakeLaneCompTest$' --output-on-failure` (`$LOGS/test-2-green.log`) | 0 |
| Save product patch | `git diff -- src/core/Track.cpp > $LOGS/fix.patch` | 0 |
| Reverse product patch | `git apply -R $LOGS/fix.patch` | 0 |
| Reverted build | `cmake --build build --target TakeLaneCompTest -j4` (`$LOGS/build-3-reverted.log`) | 0 |
| Reverted run (must fail) | `ctest -R '^TakeLaneCompTest$' --output-on-failure` (`$LOGS/test-3-red-without-fix.log`) | 8 (same failure, `:23-26`) |
| Re-apply product patch | `git apply $LOGS/fix.patch` | 0 |
| Restored build | `cmake --build build --target TakeLaneCompTest -j4` (`$LOGS/build-4-regreen.log`) | 0 |
| Restored run | `ctest -R '^TakeLaneCompTest$' --output-on-failure` (`$LOGS/test-4-regreen.log`) | 0 |
| Family build | `cmake --build build --target TakeLaneTest TakeLanesPanelTest TakeLaneCompPlaybackTest LanesUpconvertTest ReversibilityContractTest -j4` (`$LOGS/build-5-family.log`) | 0 |
| Family tests | `ctest -R '^(TakeLaneCompTest\|TakeLaneTest\|TakeLanesPanelTest\|TakeLaneCompPlaybackTest\|LanesUpconvertTest\|ReversibilityContractTest)$' --output-on-failure` (`$LOGS/test-5-family.log`) | 0 (6/6 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT` (`$LOGS/check-1-feature.log`) | 0 (RESULT: PASS) |

## Regression test

`tests/src/core/TakeLaneCompTest.cpp`, `undoingACompEditKeepsTheAuditionedLane`:

1. normal path: two lanes exist, lane 1 is auditioned, `comp.select` writes a
   composite segment, `control.undo` restores the checkpoint - the segment is
   gone and `auditionLane()` is still 1;
2. reconfiguration path: the next undo removes lane 1 itself (undo of
   `comp.lane_add`) - the audition ends with the lane (`auditionLane() == -1`),
   never dangling.

Failure path: a checkpoint with no `<takelanes>` child loads an empty model; the
`hasLane()` gate leaves no audition behind (covered by the second undo, which
restores a checkpoint that predates lane 1). Exhaustion: no resource limit is
involved. Audio-thread constraints: `setAuditionLane` takes the recursive
`AudioEngine` change guard already held by the load, and the render side reads
the lane under that same guard; no allocation, lock, wait or I/O is added.
Platform: plain Qt/C++ only, no platform-specific code.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Reverted: EXIT=8 (`test-3-red-without-fix.log`, actual -1,
  expected 1). Restored: EXIT=0 (`test-4-regreen.log`). Recorded above and in
  `proof.json`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses
  only model state and the synchronous `ControlRegistry::invoke` path
  (`revtest::run`) with the existing `REV_UNDO_OR_FAIL` helper; no timestamps,
  threads or waits.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The reset came from the restore path (`Track::loadTrack`), which is the one
  boundary that knows a journal restore from a project load; the DOM parent
  rule is the one `TrackContainer::loadSettings:148` already uses. Callers of
  `TakeLaneModel::loadSettings`: `Track::loadTrack` (fixed for journal
  restores), `Song::restoreNamedSection` (`src/core/Song.cpp:2927`, project
  load - the tracks are new, so nothing survives to be clobbered), and tests.
  `TakeLaneModel::clear()` keeps its full-reset meaning for every other caller.
  The restore is gated on `hasLane()`, so a checkpoint without the lane leaves
  no dangling audition.
- **No collateral damage: old projects and saved data still load as before.**
  Nothing serialised changed: `saveSettings()` is untouched and no element or
  attribute was added. The project-load path is unchanged (`journalRestore` is
  false there). The six-test family above (take lanes, upconversion, panel,
  comp playback, reversibility contract) all pass.
- **ALREADY-FIXED / FALSE-POSITIVE contract check.** Not applicable - the
  verdict is FIXED, and the pre-fix failure above is the evidence it was real.

## Other findings

- `TakeLaneModel::removeLane()` (`src/core/TakeLane.cpp:329`) does not end an
  audition that names the removed lane, so `comp.lane_remove` of the auditioned
  lane can leave `auditionLane()` pointing at a lane the track no longer has.
  This is the same monitoring-state hygiene the fix applies on the restore
  path, but it is a separate user path outside this finding's scope; a follow-up
  could clear the audition in `removeLane()` (with its own regression test).

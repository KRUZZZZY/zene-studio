FIXED

Cluster 5138: controller lane edits do not mirror to linked clips.
Round 2 addresses the three reviewer regressions on the round-1 fix
(wholesale mirroring recreated peer notes, reset unchanged lanes' playback
send caches, and left a source-only recorded inverse for
`clip.controllers_set`).

## Round-1 defect (unchanged core fix)

`MidiClip::setControllerPoints()` wrote the source clip's lane and emitted
`dataChanged()` with no mirror, unlike `MidiClip::notesChanged()`
(`src/tracks/MidiClip.cpp:194-198` pre-fix), and `ClipLinks::writeContent()`
copied only notes even though the lanes are part of the fingerprint the
group compares (`exportToXML` writes the `<controllers>` child;
`contentFingerprint` serialises every child). The round-1 fix mirrors from
`setControllerPoints()` after the track lock is released and writes lanes in
the mirror; that behaviour is retained and regression-covered below.

## Round-2 regressions and fixes

1. **Controller-only edits recreated peer notes (fresh stable ids).**
   `mirrorContent` called the whole-note-list `writeContent` for every
   channel. Now `src/core/ClipLinks.cpp` splits the fingerprint by channel
   (`fingerprintSections`, exposed as `notesFingerprint()` /
   `lanesFingerprint()` in `include/ClipLinks.h`) and `writeContent`
   rewrites a channel only when its section differs: notes are untouched
   (same objects, same ids) for a lane-only edit, and lanes are untouched
   for a note-only edit. The trim sibling `adoptTrimmedContent`
   (`src/core/LinkedClipEdits.cpp`) applies the same per-channel guard.
2. **Unchanged peer lanes lost their playback send state.** Round 1 assigned
   the whole `MidiClipControllers` (copy assignment resets
   `lastSent`/`lastTick` per `include/MidiClipControllers.h:67-76`), so
   `InstrumentTrack::playClipControllers`
   (`src/tracks/InstrumentTrackNotes.cpp:178-182`) resent unchanged values,
   program changes included. `MidiClip::replaceControllerLanes()` now calls
   the new `MidiClipControllers::syncFrom()` (`include/MidiClipControllers.h`,
   `src/core/MidiClipControllers.cpp`): in the source's lane order, a lane
   whose points are unchanged is *moved* (the defaulted move preserves
   `lastSent`/`lastTick`), a changed or new lane is copied (cache reset, so
   it resends as required), and a lane the source lacks is dropped.
3. **Recorded inverse for `clip.controllers_set` was source-only.** It named
   `clip.controllers_set` with the source's old points, so replaying it
   mirrored those points onto divergent peers and destroyed their distinct
   pre-edit lanes. Both lane-writing commands now record the journal inverse
   (`control.undo`, empty args — the pattern of the mirroring note commands,
   `ControlCommandsNoteShared.h:84-86`): the handler's checkpoint plus the
   mirror's per-peer checkpoints fold into one step (earliest capture per
   object wins), so undo restores *every member's actual pre-edit lane*.
   The recorded `before` also now carries the whole group's lanes
   (`group` array of {clip, points} captured before the write) in
   `src/core/ControlCommandsClipControllers.cpp` (`clip.controllers_set`)
   and its sibling `clip.controllers_from_automation`
   (`src/core/ControlCommandsControllerConvert.cpp`), which had the
   identical round-1 flaw. Mechanism strings unchanged.

## Regression tests (`tests/src/core/ClipLinkTest.cpp`)

Retained from round 1: `controllerLaneEditsAreSeenByTheOtherMember`,
`aControllerLaneCommandUndoesTheWholeGroupInOneStep`,
`trimmedControllerLanesAreSeenByTheOtherMember`. Added round 2:

- `controllerOnlyEditPreservesPeerNotes` — a lane write and a lane removal
  on the source leave the peer's note object and stable id identical.
- `unchangedLaneSendStateSurvivesLaneAndNoteEdits` — with the peer's send
  cache seeded (lastSent/lastTick as the audio thread leaves them), a cc74
  edit resets only cc74's cache and preserves pitch-bend's; a subsequent
  note edit preserves both.
- `aDivergentGroupsRecordedInverseRestoresEachMembersLane` — builds a
  divergent group as the original bug left it (A cc74=10, B cc74=20 plus
  B-only pitch bend, under `MirroringSuspension`), edits via
  `clip.controllers_set`, then executes the *recorded* transaction inverse
  and asserts A=10, B=20 and B's pitch bend are all restored (group
  divergent again), and that the recorded `before.group` carried each
  member's pre-edit points.

All three failed on the round-1 product (see RED below) and pass now.

## Commands and EXIT codes (round 2, logs in runs/5138.r2/logs)

RED (new tests against the round-1 product, before this round's fix):

- `cmake --build build --target ClipLinkTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClipLinkTest --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
- After splitting the first slot so each regression reports independently and rerunning: build-3.log EXIT=0, test-3.log EXIT=8 with exactly
  `controllerOnlyEditPreservesPeerNotes`, `unchangedLaneSendStateSurvivesLaneAndNoteEdits`,
  and `aDivergentGroupsRecordedInverseRestoresEachMembersLane` failing.

GREEN:

- `cmake --build build --target ClipLinkTest ControllerConversionTest -j4 > .../build-4.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'ClipLinkTest|ControllerConversionTest' --output-on-failure > .../test-4.log 2>&1; echo EXIT=$?` -> EXIT=0
- Fresh family build (all targets rebuilt in one command, addressing the
  round-1 note about stale binaries): `cmake --build build --target ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest MidiClipControllersLoadTest NoteEditingCommandsTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest ControllerConversionTest InstrumentRoutingTest NotePlaybackTest UndoHonestyTest ReversibilityUndoTest ReversibilityContractTest NoteCommandTransactionsTest zene -j4 > .../build-5.log 2>&1; echo EXIT=$?` -> EXIT=0
- The family regex also matched ReversibilityUndoDeviceTest and
  UndoHonestyStateTest, built next (build-6.log EXIT=0); full rerun
  `ctest -R 'ClipLink|LinkedClip|MidiClipLinked|NoteEditingCommands|MidiClipControllers|ControllerConversion|InstrumentRouting|NotePlayback|UndoHonesty|ReversibilityUndo|ReversibilityContract|NoteCommandTransactions' --output-on-failure > .../test-6.log 2>&1; echo EXIT=$?` -> EXIT=0 (100%, 17/17). An earlier run (test-5.log EXIT=8) failed only those two not-yet-built binaries.

Step 4b (round-2 product files reverted, tests kept):

- `git diff -- include/ClipLinks.h include/MidiClip.h include/MidiClipControllers.h src/core/ClipLinks.cpp src/core/ControlCommandsClipControllers.cpp src/core/ControlCommandsControllerConvert.cpp src/core/LinkedClipEdits.cpp src/core/MidiClipControllers.cpp src/tracks/MidiClip.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5138.r2/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5138.r2/logs/fix.patch; echo EXIT=$?` -> EXIT=0
- Rebuild ClipLinkTest (build-7-red.log) -> EXIT=0; `ctest -R ClipLinkTest --output-on-failure > .../test-7-red.log 2>&1; echo EXIT=$?` -> EXIT=8, failing exactly the three round-2 slots.
- `git apply /home/kruzzzzy/.config/kads/zene/state/runs/5138.r2/logs/fix.patch; echo EXIT=$?` -> EXIT=0
- Rebuild ClipLinkTest zene (build-8-green.log) -> EXIT=0; `ctest -R ClipLinkTest --output-on-failure > .../test-8-green.log 2>&1; echo EXIT=$?` -> EXIT=0

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5138 > .../gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS (all eight gates PASS).

Round-1 commands/exits are recorded in the round-1 log folder
(runs/5138.r1/logs) and in git history for commit f09191281a.

## Test matrix

- Normal path: lane edits mirror both directions; removal propagates;
  command-path undo restores the group in one step (round-1 slots).
- Surgical paths: controller-only edit preserves peer note identity/ids;
  note edit preserves lane send caches; changed lane's cache resets so
  playback resends it; trim adoption preserves either channel when it
  already matches.
- Divergent group: recorded inverse (`control.undo` over the folded
  journal step) restores each member's distinct pre-edit lane, including a
  peer-only lane the edit had removed; `before.group` records the same.
- Audio thread: no audio-thread code changed. `syncFrom` runs on the
  UI/control thread under the instrument-track lock (via
  `replaceControllerLanes`); reading `other`'s lanes never touches their
  mutable send-cache fields (the copy/move operations on `ControllerLane`
  take kind/controller/points; the cache is reset by copy semantics, not
  read). Local TSan does not run on this box; thread safety rests on the
  existing lock discipline.
- Saved data: no serialisation changed (`contentFingerprint`'s combined
  string is byte-identical to round 1's join of note elements followed by
  the controllers element). Old/divergent projects load exactly as before;
  the load pass stays mirror-suspended.
- Registration: round-2 lines appended to `tests/upstream-modifications.txt`
  for the two inherited files (`include/MidiClip.h`,
  `src/tracks/MidiClip.cpp`); the rest are fork-owned already. Gates PASS.

## Self-check

- **Fails without the fix / passes with it:** RED test-3.log EXIT=8 and the
  step-4b pair test-7-red.log EXIT=8 / test-8-green.log EXIT=0, commands and
  exits above.
- **Deterministic:** no sleeps, timers, threads or playback; edits are
  synchronous engine/command calls with fixed literal points, and the send
  cache is seeded directly on the lane fields `playClipControllers` reads.
- **At the cause, siblings checked:** `setControllerPoints` callers
  (controllers_set, time_scale, GUI merge/trim/split builders under
  suspension or unlinked), the mirror's other entries (`clip.link_create`,
  `clip.link_sync`, note entry points), the trim sibling
  `adoptTrimmedContent`, and the other command recording a
  `controllers_set` inverse (`controllers_from_automation`) all checked and
  kept consistent; `clip.controllers_to_automation` writes no lane and is
  untouched.
- **No collateral damage:** unlinked clips unchanged (guard + equality
  skips); no serialisation change; no new limit; the wider 17-test family
  passes fresh-built (test-6.log).
- **ALREADY-FIXED/FALSE-POSITIVE evidence:** not applicable — verdict FIXED.

## Other findings

- Lane order remains significant to the combined fingerprint (a reordered
  but equal lane set reads divergent until synced). `syncFrom` writes in
  source order, so mirrored members converge; noted in round 1, unchanged.

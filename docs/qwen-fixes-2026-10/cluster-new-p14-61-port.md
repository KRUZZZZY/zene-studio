FIXED

## Verdict

REAL (mechanism claim false, with a real undo side-effect). `transport.set_tempo`
claimed its reversible inverse was a Song journal checkpoint, but a Song
checkpoint captures only `TrackContainer::saveSettings` (the tracks), not the
tempo, and undoing through it restored (and so remade) the whole track
container. The port applies the same fix as cluster new-p14-61 on this line.

## Evidence (code seen this session)

- `src/core/ControlCommandsTransport.cpp` (before fix): the `transport.set_tempo`
  handler called `song->addJournalCheckPoint()` then `song->setTempo(bpm)`, and
  reported mechanism `"ProjectJournal (Song checkpoint)"` with `reversible:true`.
- `src/core/TrackContainer.cpp:118-141`: `TrackContainer::saveSettings` writes
  only the tracks (`track->saveState`) plus re-emitted unclaimed children.
- `include/Song.h:108`: `class Song : public TrackContainer`; the project's
  tempo is `IntModel m_tempoModel` (`include/Song.h:936`), exposed by
  `IntModel& tempoModel()` (`include/Song.h:645-648`), a `JournallingObject` of
  its own. A search for `Song::saveSettings` had 0 exact matches; the BPM is
  written in the project head, not in a Song checkpoint.
- `src/core/AutomatableModel.cpp:496-526`: `setValue(..., journal=true)`
  checkpoints the model itself (`addJournalCheckPoint()` at `:508`). This is why
  one `control.undo` happened to restore the tempo before the fix: the model's
  implicit checkpoint was merged with the explicit Song checkpoint, and the
  Song restore also cleared and remade every track.
- `src/core/TrackContainer.cpp:146-168`: a journal restore of the track
  container emits `aboutToClearTracks()` (`:167`) and calls `clearAllTracks()`
  (`:168`). The regression test observes exactly that signal.
- `src/core/ControlReversibilityTableLive.cpp:80-83` (before fix): the
  `transport.set_tempo` row claimed `"ProjectJournal (Song checkpoint):
  Song::saveState carries the tempo"`, which is false.

## Fix

- `src/core/ControlCommandsTransport.cpp`: checkpoint the tempo model directly
  (`song->tempoModel().addJournalCheckPoint()`), with the reasoning in a comment;
  mechanism string now reads `ProjectJournal (tempo model checkpoint)`. This
  mirrors the existing sibling model checkpoints such as `track.set_mute`
  (`src/core/ControlCommandsArrangement.cpp:451`).
- `src/core/ControlReversibilityTableLive.cpp:80-86`: the `transport.set_tempo`
  contract row now states the tempo-model mechanism and notes that a Song
  checkpoint captures only `TrackContainer::saveSettings` (the tracks), not the
  tempo.
- Stale sibling comments corrected: `tests/src/gui/PerformViewTest.cpp:356`
  ("undo step is a Song checkpoint: restoring it remakes the tracks") and
  `tests/src/core/UndoBoundsTest.cpp:668` ("a Song checkpoint measured as zero
  bytes").
- Siblings/callers checked: `transport.play/record/stop` make no undo claim;
  `transport.seek` already uses a recorded action checkpoint
  (`src/core/ControlCommandsTransport.cpp:229-263`); the tempo-map commands
  already use action checkpoints (`src/core/ControlCommandsTransportMap.cpp:83-95,
  157-166`); non-command `Song::setTempo` callers make no command-undo claim and
  are unchanged. No new command was added. No audio-thread code changed; the
  handler runs on the control thread and undo stays one step.

## Regression test

`tests/src/core/ReversibilityUndoTest.cpp`,
`setTempoUndoRestoresTempoWithoutRemakingTracks`: adds a track, sets a new BPM
through the registry, asserts undo depth moved by exactly one, then
`control.undo` restores the previous tempo **without** emitting
`aboutToClearTracks` (a Song-container restore), `control.redo` restores the
new tempo, and the transaction mechanism names the tempo model checkpoint.

Commands and EXIT codes (logs in the run log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-61-port.r2/logs`):

- Initial RED before the fix: `cmake --build build --target
  ReversibilityUndoTest -j4 > .../logs/build-1.log 2>&1` EXIT=0; `cd build/tests
  && ./ReversibilityUndoTest setTempoUndoRestoresTempoWithoutRemakingTracks >
  .../logs/test-1-red.log 2>&1` EXIT=1 — `FAIL! ... 'containerCleared.isEmpty()'
  returned FALSE. (undoing a tempo change restored the track container)`.
- GREEN + family after the fix: build-2.log EXIT=0 (targets `zene`,
  `ReversibilityUndoTest`, `ReversibilityContractTest`,
  `ControlTempoMapCommandsTest`, `UndoBoundsTest`, `PerformViewTest`,
  `ControlRegistryTest`); test-2-green.log EXIT=0; test-3-family.log EXIT=0
  (6/6 passed).
- Gate runs: feature-check-1.log EXIT=1 (file-length:
  `tests/src/core/ReversibilityUndoTest.cpp (515)`), feature-check-2.log EXIT=1
  (`(506)`); the new slot was trimmed without weakening assertions, then the
  final runs below.
- 4b (final test, product fix reverted):
  `git diff -- src/core/ControlCommandsTransport.cpp
  src/core/ControlReversibilityTableLive.cpp > .../logs/fix.patch` DIFF_EXIT=0;
  `git apply -R .../logs/fix.patch` REVERT_EXIT=0;
  `cmake --build build --target ReversibilityUndoTest zene -j4 >
  .../logs/build-7-red-final.log 2>&1` BUILD_EXIT=0;
  `cd build/tests && ./ReversibilityUndoTest
  setTempoUndoRestoresTempoWithoutRemakingTracks >
  .../logs/test-7-red-final.log 2>&1` EXIT=1 — `FAIL! ...
  'containerCleared.isEmpty()' returned FALSE. (undoing a tempo change restored
  the track container)` at `ReversibilityUndoTest.cpp(284)`.
- 4b (fix re-applied, final test):
  `git apply .../logs/fix.patch` APPLY_EXIT=0;
  `cmake --build build --target ReversibilityUndoTest zene -j4 >
  .../logs/build-8-green-final.log 2>&1` BUILD_EXIT=0;
  `cd build/tests && ./ReversibilityUndoTest
  setTempoUndoRestoresTempoWithoutRemakingTracks >
  .../logs/test-8-green-final.log 2>&1` EXIT=0 (3 passed, 0 failed).
- Final family: `cd build/tests && ctest -R
  "ReversibilityUndoTest|ReversibilityContractTest|ControlTempoMapCommandsTest|UndoBoundsTest|PerformViewTest|ControlRegistryTest"
  --output-on-failure > .../logs/test-9-family-final.log 2>&1` EXIT=0 (6/6
  passed).
- Final gates: `python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-61-port
  > .../logs/feature-check-3.log 2>&1` EXIT=0; `RESULT: PASS` (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes):** YES. Reverted: `git apply -R .../fix.patch` REVERT_EXIT=0,
  build-7-red-final.log BUILD_EXIT=0, test-7-red-final.log EXIT=1 at the
  `containerCleared.isEmpty()` assertion (`ReversibilityUndoTest.cpp(284)`).
  Restored: `git apply .../fix.patch` APPLY_EXIT=0, build-8-green-final.log
  BUILD_EXIT=0, test-8-green-final.log EXIT=0.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the
  seam or injected values it uses):** YES. The test drives the registry
  synchronously in-process; the discriminator is a `QSignalSpy` on
  `TrackContainer::aboutToClearTracks`, emitted synchronously during journal
  restore. The tempo is read live (`Engine::getSong()->getTempo()`) and the
  target is +/-1 bounded by `MinTempo`/`MaxTempo`. No sleeps, timers or threads.
- **The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent:** YES. Cause was the checkpoint
  object choice in the `transport.set_tempo` handler; the fix checkpoints the
  tempo model (the object that serializes the BPM), mirroring `track.set_mute`.
  Siblings in `ControlCommandsTransport.cpp`: `transport.play`/`record`/`stop`
  make no undo claim; `transport.seek` already records an action checkpoint;
  `transport.get_state`, `track.list`, `track.get_state` are reads. Tempo-map
  commands already record action checkpoints and were not changed. The
  reversibility table row for `transport.set_tempo` was corrected, and the two
  stale test comments naming the Song checkpoint were corrected. Non-command
  `Song::setTempo` callers (LinkSync, MidiClock, DAW-project import) make no
  command-undo claim and were left unchanged. No command was added, so the
  commands snapshot canary is untouched.
- **No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately
  exceed it:** YES. No saved-format change (BPM still only in the project head;
  `Song::saveSettings`/`loadSettings` untouched), no limit or check added, and
  no behaviour change outside `transport.set_tempo`'s undo step (tempo setting,
  result fields and the advertised inverse op are unchanged). The family tests
  above pass (test-9-family-final.log EXIT=0).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
  the intended contract that shows it:** N/A — verdict is FIXED. The nuance
  recorded above (the tempo happened to be restored via the model's implicit
  checkpoint merged by the registry) is why the regression test asserts the
  container-restore signal and the mechanism string, not just the tempo value.
- **Sibling commands in the command files changed:** the diff touches
  `src/core/ControlCommandsTransport.cpp` and
  `src/core/ControlReversibilityTableLive.cpp`; only the
  `transport.set_tempo` handler and its contract row changed. The sibling
  commands named by `submit_check.py` — `automation.add_point`,
  `automation.add_trim`, `automation.clear`, `automation.draw_shape`,
  `automation.editor_mode`, `automation.get_state`, `automation.lane_add`,
  `automation.lanes_set_collapsed`, `automation.last_touched`,
  `automation.latency_compensation`, `automation.mode_set`,
  `automation.move_point`, `automation.ramp_get`, `automation.ramp_set`,
  `automation.record_mode_set` — are not affected: their handlers are not in
  `ControlCommandsTransport.cpp`, their `ControlReversibilityTableLive.cpp`
  rows were not edited, and no automation checkpoint, mechanism or table entry
  was modified. The full `ReversibilityUndoTest` and
  `ReversibilityContractTest` families passed (test-9-family-final.log EXIT=0).
  The `transport.seek` and tempo-map siblings already use action checkpoints;
  the other transport/track commands in the changed command file
  (`transport.play`/`record`/`stop` make no undo claim, `transport.get_state`,
  `track.list`, `track.get_state` are reads) are consistent and unchanged.

## Other findings

- One intermediate build attempt (`logs/build-3-redproof.log`, EXIT=2) failed
  only because the command named a non-existent target
  `ControlReversibilityTableLive`; the actual targets compiled and the corrected
  rebuild (`build-4-redproof.log`) exited 0. Not a product failure.
- No unrelated product defects were observed in the scope of this fix.

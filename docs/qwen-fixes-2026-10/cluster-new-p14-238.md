FIXED

Cluster new-p14-238: `clip.set_record` redo does not restore the armed state.

## Verdict evidence (all read this session)

REAL, as the scout read it. The command does carry a redo lambda
(`src/core/ControlCommandsClipRecord.cpp:96`), and that is not enough:

- `src/core/SampleClip.cpp:239,257` (read :233-260): arming runs
  `journalArmStep()` then `setJournalling(false)`. An armed clip therefore
  serialises to a null element: `src/core/JournallingObject.cpp:86-98`
  (`if( isJournalling() )` … `return QDomElement();`), reached from
  `src/core/Clip.cpp:167` (the old line; `Clip::saveState`'s first statement).
- `src/core/Track.cpp:829-832`: a track capture loops `clip->saveState(doc,
  element)` over every clip, so the armed clip is omitted from the capture.
- `src/core/ProjectJournal.cpp:106-115` (`restoreStep`): the CURRENT state is
  captured BEFORE restoring, and that capture becomes the redo side. Undoing
  `clip.set_record(record=true)` therefore captures the armed track WITHOUT
  the clip.
- `src/core/ProjectJournal.cpp:193,202` (`redo`): the captured step is
  restored first (`bool did = restoreStep( c, &undoState );`), then
  `action.second();` runs the redo lambda. `src/core/Track.cpp:986`
  (`deleteClips();` at the start of `loadTrack`) means the clip-less capture
  deletes the clip; the lambda's `resolveClip` then fails silently
  (`src/core/ControlCommandsClipRecord.cpp:93` `if (!resolveClip(...)) {
  return; }`) and the clip stays missing/disarmed.
- `src/core/SampleClip.cpp` (read :1061-1129 saveSettings, :1134-1248
  loadSettings): the `record` flag was never serialised and never read back,
  so even a complete capture could not restore the arm.
- The existing test recorded the limit verbatim at
  `tests/src/core/RecordingRealtimeTest.cpp:2254-2255` ("Its redo does not
  re-arm: the flag is not in the clip's serialised state - a known limit …").

## Test matrix (written before the fix)

- Normal path: `clip.set_record(record=true)` -> `control.undo` disarms ->
  `control.redo` re-arms -> a second `control.undo` disarms again (deterministic,
  no transport, no sleeps; the clip is re-resolved by stable id, never a stale
  pointer). This is `RecordingRealtimeTest::clipSetRecordIsUndoneAndRedoneByControl`.
- Failure path: before the fix the redo leaves `armedOf()==false` (log below).
- Exhaustion/reconfiguration: none applicable (no new limits, no new commands;
  the `wanted==before` no-step guard at
  `src/core/ControlCommandsClipRecord.cpp:82` is untouched and covered by
  `tests/control-audio-editing.py:43`).
- Audio-thread constraint: the fix runs only on the control/main thread
  (capture, restore, replay). `armRecordTake()`'s existing `requestChangesGuard`
  write (`src/core/SampleClip.cpp:248-252`) and `prepareRecordTake()` are
  untouched and stay where they are. Nothing new allocates, locks, waits or logs
  on the audio thread.
- Platform: Qt6 Linux test binary; no Qt6-only API added (`disconnect`/
  `connect` with the existing signal/slot spelling).

## Fix (smallest at the cause)

1. The arm flag enters the journal snapshot, and only there.
   `SampleClip::saveSettings` writes `record="1"/"0"` ONLY while
   `ProjectJournal::capturingState()` is set (new gate in
   `include/ProjectJournal.h`, defined `src/core/ProjectJournalSnapshots.cpp`);
   a project save never carries it, so every saved project is byte-identical
   and an armed clip still does not survive a save armed.
   `SampleClip::loadSettings` resets it on absence (the additive pattern of
   `name`/`lead`/`reversed` above it), writing the model with journalling off
   so a restore's arm/disarm journals nothing of its own.
2. A capture serialises a journalling-off clip. `ProjectJournal::captureState`
   sets the capture gate and serialises with journalling on, restoring both
   flags after; `Clip::saveState` forces a journalling-off clip for the
   capture's duration (the nested clips a track writes below the top object),
   putting its flag back untouched. So the redo-side capture holds the armed
   clip, and the restore re-creates it (armed, via the flag) instead of
   deleting it.
3. Replay journals nothing. `ProjectJournal::undo`/`redo` run their actions
   with `isReplayingAction()` set (a depth counter, including the declined-redo
   take-back), and `addJournalCheckPoint`/`addJournalAction`/
   `addJournalStructure` refuse while replaying - so `apply(true)` re-arming
   mid-redo cannot clear the redo stack (`m_redoCheckPoints.clear()` at
   `src/core/ProjectJournal.cpp:271`) or leave a stray checkpoint behind the
   one step being traversed. `SampleClip::journalArmStep()` refuses likewise.
4. The arm's pre-state capture reads disarmed. The arm flip has already
   happened when `journalArmStep` runs (the model change announced the arm), so
   the capture would read `record=1` and undo would restore an armed clip. The
   checkpoint now holds the flag disarmed for its capture only (arm slot
   disconnected, so nothing announces, allocates or bumps the arm generation),
   then reconnects. This is what keeps the five recording undo tests honest:
   one undo still disarms.

Siblings checked: the GUI menu path drives the same command
(`src/gui/ClipEditsMenu.cpp`, covered by `ClipEditsMenuTest` below);
`SampleClip::toggleRecord()` (`src/core/SampleClip.cpp:532`) and the
track-armed clip creator (`src/core/ArmedTrackRecordClips.cpp:64-76`) go
through the same arm path and inherit the same capture; the take-landing
disarm (`acceptRecordedTake`, `setRecord(false)`) is untouched. No new control
command was added (the `ControlCommandsSnapshot` canary is unmoved).

## RED / GREEN evidence (logs in the run log folder)

- RED (test-only change, before any product change):
  `cmake --build build --target RecordingRealtimeTest -j4 > …/logs/build-1-red.log 2>&1; echo EXIT=$?` -> EXIT=0
  `ctest -R RecordingRealtimeTest --output-on-failure > …/logs/test-1-red.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=8
  Failure line: `FAIL!  : RecordingRealtimeTest::clipSetRecordIsUndoneAndRedoneByControl() 'armedOf()' returned FALSE. (control.redo did not re-arm the clip that clip.set_record armed)` — the only failure in the run.
- GREEN (full fix): build EXIT=0 (`build-5-green.log`), ctest EXIT=0
  (`test-5-green.log`), 100% passed.
- Procedure 4b proof: `git diff -- <product files> > …/logs/fix.patch && git apply -R …/logs/fix.patch`,
  rebuild EXIT=0 (`build-8-redproof.log`), ctest EXIT=8 (`test-8-redproof.log`,
  same single failure); `git apply …/logs/fix.patch`, rebuild EXIT=0
  (`build-9-greenproof.log`), ctest EXIT=0 (`test-9-greenproof.log`, 100% passed).

## Other runs

- `ClipEditsMenuTest` (menu path, sibling): build EXIT=0 (`build-6-siblings.log`),
  ctest EXIT=0 (`test-6-menu.log`).
- `zene` rebuild: EXIT=0 (`build-7-zene.log`).
- End to end: `QT_QPA_PLATFORM=offscreen python3 tests/control-audio-editing.py build/zene`
  -> EXIT=0 (`test-7-e2e.log`); the repeated-arm check and all 17 checks held.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  -> EXIT=0 (`gates-1.log`, RESULT: PASS - registration, fork-sources,
  no-upstream-regression, complexity and file-length all PASS).

## Self-check

- FAILS with the product change reverted, PASSES with it: yes, with exit codes.
  Reverted (`git apply -R fix.patch`, rebuild `build-8-redproof.log` EXIT=0):
  ctest EXIT=8 (`test-8-redproof.log`), the single failure
  `clipSetRecordIsUndoneAndRedoneByControl() 'armedOf()' returned FALSE`.
  Restored (`git apply fix.patch`, rebuild `build-9-greenproof.log` EXIT=0):
  ctest EXIT=0 (`test-9-greenproof.log`), 100% passed.
- Deterministic: yes. The new assertions drive control.undo/control.redo
  synchronously against a stopped song (the test calls `song->stop()` first);
  no sleeps, no wall-clock, no races. The clip is re-resolved by its stable id
  (`clipIdOf` over the song's tracks), never by a held pointer.
- Fix at the cause and complete: yes - capture omission, missing flag, and
  replay journalling all addressed; menu/toggle/track-arm siblings checked.
- No collateral damage: yes. Project saves never carry the flag (it is written
  only while `capturingState()` is set, which a save never sets), and old
  projects load disarmed as before (reset on absence in `loadSettings`); no new
  limit or check was added, so no caller is newly refused. The arm checkpoint's
  one-disconnect window is control-thread only and restores the slot immediately.
  The local TSan does not run on this box (AGENTS.md): the only shared state
  touched is the clip's own journalling flag, written on the control thread
  during capture/restore exactly as the existing `saveJournallingState` windows
  do; audio-thread reads of the arm flag go through the model as before.
- ALREADY-FIXED / FALSE-POSITIVE citation: not applicable (verdict FIXED, not
  either); the REAL evidence is the file:line list under "Verdict evidence".
- Realtime/undo/commands: nothing new on the audio thread; undo stays one
  honest step (asserted by the second undo); no command added.
- Registration: `tests/upstream-modifications.txt` gained one line per changed
  inherited file (SampleClip.cpp, Clip.cpp, ProjectJournal.cpp,
  ProjectJournal.h, ProjectJournalSnapshots.cpp, ProjectJournalStructural.cpp,
  and the test), in the same commit; the file ends with a newline. Gates PASS.

## Other findings

- None. (The repeated-arm e2e comment in `tests/control-audio-editing.py:48-50`
  describes the old omission; its behaviour is unchanged and its checks pass,
  so it was left as written.)

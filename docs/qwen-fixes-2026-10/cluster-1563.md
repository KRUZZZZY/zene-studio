FIXED

# Cluster 1563 - MIDI notes can extend beyond the punch-out point

## Verdict: REAL

`PianoRoll::startRecordNote` gates a live note on its note-on tick only (`src/gui/editors/PianoRoll.cpp:4530`,
`punchCapturesAt(playPos)`). `PianoRoll::finishRecordNote` then built the recorded note with the full held length
(`Note n1(n.length(), pending.pos(), ...)`) and passed it unclipped to `replaceOverlapped(n1)`, so a note started inside
the region and released after punch-out was recorded past punch-out, and in Replace mode it erased pre-pass notes
beyond the region (`recordoptions::replaceOverlapped` erases everything the recorded note overlaps).

## Fix

`src/gui/editors/PianoRoll.cpp`: new file-local `clipNoteToPunchEnd(Note&, const Song*, const MidiClip*)` (CCN 4),
called in `finishRecordNote` after the length is quantized and floored to 1 tick and before `replaceOverlapped`, so
both the recorded note and the Replace interval end at punch-out. The note's position is clip-relative in Song mode,
so the punch end is converted with the clip start (as `startRecordNote` did for the position). The call adds no branch
to `finishRecordNote` (its complexity is unchanged). No punch armed -> nothing changes. GUI-thread only, no audio-thread
code touched, no control command added, undo untouched.

Sibling check: `MidiTakeRecorder` (the control-surface take path) has no punch gating at all
(`src/core/MidiTakeRecorder.cpp:235` is only count-in handling); that is a separate feature, not changed here.

## Tests (`tests/src/gui/PianoRollRecordTest.cpp`, injected play positions, no timing)

- `aNoteHeldPastPunchOutIsClippedToPunchOut`: punch [480, 960), note on at 864, released at 1152 (held length 288) ->
  recorded length 96.
- `replaceOnlyErasesPrePassNotesInsideThePunchRegion`: Replace mode; a pre-pass note inside the region is erased, one
  wholly after punch-out (tick 1060) survives.

Registration: `tests/upstream-modifications.txt` line appended for `PianoRoll.cpp` (test file already in fork-sources).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/1563.r1/logs)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (helper present, call absent) | `cmake --build build --target PianoRollRecordTest -j4` | 0 | build-2-red.log |
| RED test | `ctest -R PianoRollRecordTest --output-on-failure` (build/tests) | 8: both new slots FAIL (`length` Actual 288 Expected 96; `'beyondSurvived' returned FALSE`), other 9 pass | test-2-red.log |
| GREEN build | same target | 0 | build-3-green.log |
| GREEN test | same ctest | 0 | test-3-green.log |
| family build | `cmake --build build --target RecordingPassTest NoteEditorStepInputTest TimelineTest -j4` | 0 | build-3b-family.log |
| family test | `ctest -R 'PianoRollRecordTest\|RecordingPassTest\|NoteEditorStepInputTest\|TimelineTest'` | 8, only because `RevisionTimelineTest`/`ArrangerTimelineTest` matched the regex and were not built ("Not Run"); the 4 built tests pass | test-3b-family.log |
| 4b revert | `git diff -- src/gui/editors/PianoRoll.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | |
| reverted build | same target | 0 | build-4-reverted.log |
| reverted test | same ctest | 8: both new slots FAIL (288 vs 96; beyondSurvived FALSE) | test-4-reverted.log |
| restore | `git apply logs/fix.patch` | 0 | |
| restored build / test | same target / ctest | 0 / 0 | build-5-restored.log, test-5-restored.log |
| screenshot run | `ZENE_PROOF_SCREENSHOT=logs/proof-punch-out.png ctest -R PianoRollRecordTest` | build 0, test 0 | build-6.log, test-6.log |
| gates | `feature_check.py <worktree>` | 0, RESULT: PASS (all 8 rows) | gates-1.log |

The screenshot (`proof-punch-out.png`, sha256 71b24d275eae800e5d74bf416fd24bb0a88dfc478616a65e44ea6ce637564a10, taken
through the control surface's `window.screenshot` of the real piano roll after the pass) shows the PUNCH bar ending at
bar 6 and the recorded note ending exactly at that edge, although it was held 192 ticks longer.

Not run: the whole ctest suite and the full GUI harness beyond this test; no TSan (not available locally). The fix
runs on the GUI thread (a Qt signal handler), so no new audio-thread concern.

## Self-check

- Regression test fails without the fix and passes with it: yes (test-4-reverted.log vs test-5-restored.log above).
- Complexity / file length: gates-1.log `complexity` and `file-length` PASS.
- No skips added to any test.
- Deterministic: the tests inject transport positions with `Song::setPlayPos` and emit `midiNoteOn`/`midiNoteOff` directly; no
  sleeps, timers or wall-clock values.
- Cause and siblings: the cause is that the end was never bounded (only the start was gated). `finishRecordNote` is the one
  place a live note is built; the only other consumers of the length are `replaceOverlapped` (now fed the clipped note) and
  the step recorder, which the punch gate never applied to by design (comment at PianoRoll.cpp startRecordNote). Both
  `PlayMode::Song` (clip-relative offset) and `MidiClip` mode are handled by `clipNoteToPunchEnd`.
- Limits: the clip only shortens a note that crosses an armed punch-out and never below 1 tick, so legitimate notes inside the
  region, and every pass with no armed punch, record exactly as before.
- Old projects / saved data: nothing serialised changes; behaviour only differs while a punch region is armed and a held
  note crosses punch-out.

Delegation: Haiku ran every build, ctest, the revert/restore proof and the screenshot capture (4 runs); I read the logs
and the screenshot and wrote the code, tests and report myself.

## Other findings

- `MidiTakeRecorder` (control-surface MIDI takes) ignores the punch region entirely; not touched here.

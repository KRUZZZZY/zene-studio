FIXED

# cluster new-p14-239: Replace mode repeated a linear search per existing note

## Verdict: REAL
Before: `src/core/RecordOptions.cpp` `replaceOverlapped` ran `std::find` over the `std::vector<int> beforePass` for every existing clip note, for every recorded note (recorded x existing x before-pass), on the UI thread. Callers: `src/core/MidiTakeRecorder.cpp:76-92` (`replaceUnder`, one call per recorded note) and `src/gui/editors/PianoRoll.cpp:4640` (`PianoRoll::replaceOverlapped`, one call per recorded note, `m_notesBeforePass` a vector).

## Fix
- `include/RecordOptions.h`: new overload `replaceOverlapped(MidiClip*, const Note&, const std::unordered_set<int>&)`; the vector overload remains and wraps it (same behaviour for existing callers, builds the set per call).
- `src/core/RecordOptions.cpp`: the set overload does O(1) membership and tests the cheap time overlap first.
- `MidiTakeRecorder.cpp` `replaceUnder` builds the id set once per clip; `PianoRoll.h/.cpp` `m_notesBeforePass` is now an `unordered_set<int>` filled in `notePassStart`.
- Semantics unchanged: Replace erases overlapped before-pass notes at any pitch, notes only; Overdub and null clip return 0. No audio-thread code touched, no commands added, no saved data touched.
- `tests/upstream-modifications.txt`: entries for `include/PianoRoll.h` and `src/gui/editors/PianoRoll.cpp`.

## Regression test
`tests/src/core/RecordingPassTest.cpp` `replaceWithAPrebuiltIdSetErasesTheSameNotes`: 400 existing notes, 400 recorded notes each overlapping one, a pass note outside the set survives, Overdub/null return 0, vector overload agrees. No timing.
Honest limit: without the fix the red is a build failure (the set overload does not exist: `invalid initialization of reference of type 'const std::vector<int>&' from expression of type 'std::unordered_set<int>'`), not a runtime assertion. A runtime complexity assertion would need a wall-clock measurement, which is not allowed. The cost reduction itself (one set per pass instead of per-id linear scans) is by construction, not measured.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-239.r1/logs)
- GREEN: `cmake --build build --target zene RecordingPassTest -j4 > build-1.log` EXIT=0; `ctest -R RecordingPass` (build/tests) > test-1.log EXIT=0, 1/1 passed.
- 4b RED: `git diff -- include src > fix.patch && git apply -R fix.patch` EXIT=0; `cmake --build build --target RecordingPassTest -j4 > build-red.log` EXIT=2 (compile error above). The `ctest` that followed (test-red.log, EXIT=0) ran the stale previous binary and is not evidence.
- 4b GREEN: `git apply fix.patch` EXIT=0; build > build-2.log EXIT=0; `ctest -R RecordingPass` > test-2.log EXIT=0, passed.
- Family: built `zene PianoRollRecordTest MidiTakeRecordTest RecordingPassTest` (build-3.log; the full-build guard refuses non-named builds, and `ControlMidiTakeRecord`/`SessionArrangementRecordTest` are not make targets, so `make` stopped after building the others). test-3.log: RecordingPassTest, PianoRollRecordTest, MidiTakeRecordTest, ControlMidiTakeRecordSelfTest passed; ControlMidiTakeRecord skipped; SessionArrangementRecordTest not run (no executable; unrelated to this change, not built).
- Gates: `python3 .../feature_check.py <worktree> > gates.log` EXIT=0, RESULT: PASS (all 8 PASS).

## Other findings
None.

Delegation: Haiku ran the first green build and `ctest -R RecordingPass` (build-1/test-1); I verified the result in test-1.log. All red/green revert runs and gates I ran myself.

## Self-check
- Red/green: with `fix.patch` (include/ + src/) reverted, `cmake --build build --target RecordingPassTest` EXIT=2 (build-red.log: no unordered_set overload); with it applied, build EXIT=0 and `ctest -R RecordingPass` EXIT=0 (test-2.log). The red is a compile failure, not a runtime assertion, as stated above.
- Deterministic: no timing, sleeps, threads or randomness; fixed note positions/ids, the mode set via `recordoptions::setOptions`.
- Complete: both callers of `replaceOverlapped` (`MidiTakeRecorder.cpp` `replaceUnder`, `PianoRoll.cpp` `PianoRoll::replaceOverlapped`/`notePassStart`) now use the set; the only other user of the vector form is the existing test, which still compiles and passes via the retained vector overload. `m_notesBeforePass` has no other uses (fff search: PianoRoll.cpp:4633-4644 only).
- No collateral damage: no saved-data, project-format or limit change; erase semantics identical (Replace only, any pitch, notes only; Overdub/null clip -> 0). PianoRollRecordTest and MidiTakeRecordTest pass (test-3.log).
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.

## Round 2 (reviewer: proof needed a GUI-harness screenshot, since src/gui/editors/PianoRoll.cpp changed)
Logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-239.r2/logs
- Screenshot: a scratch script (shot.py, in the log folder, not the repo) starts `build/zene` offscreen through tests/control_socket_harness.py, adds a 48-note clip, opens it in the note editor (`window.note_editor_set`) and calls `window.screenshot` -> `piano-roll-replace-set.png` (1600x1000), sha256 2b0aa051a3f53355567d172ea3e06c4654e17cda42036829ff010eb7474b4426; script EXIT=0 (shot-1.log). The binary was built with the fix (build-green.log, EXIT=0). The picture shows the piano roll that owns `m_notesBeforePass`; it does not itself exercise the recording path (that needs live MIDI input), which is covered by PianoRollRecordTest/RecordingPassTest.
- Re-proved red/green into this folder: `git diff HEAD~2 HEAD -- include src > fix.patch` + `git apply -R` EXIT=0; `cmake --build build --target RecordingPassTest -j4 > build-red.log` BUILD_EXIT=2 (error: invalid initialization of reference of type 'const std::vector<int>&' from expression of type 'std::unordered_set<int>', RecordingPassTest.cpp:208); `git apply fix.patch` EXIT=0, working tree clean; `cmake --build build --target zene RecordingPassTest -j4 > build-green.log` EXIT=0; `ctest -R RecordingPass` (build/tests) > test-green.log EXIT=0, 1/1 passed.
- No product code changed in round 2.
- Delegation (round 2): Haiku ran the revert/build/restore/green sequence above; I checked build-red.log, test-green.log and `git status` (clean) myself.

## Round 3 (submit check: the screenshot artifact carried an extra `command` key the proof schema refuses)
Logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-239.r3/logs. No product code or test changed in round 3; HEAD differs from f125e5aa62 only in this report.
- Screenshot retaken against the current `build/zene` (built from f125e5aa62's product code): `python3 <r3 logs>/shot.py build/zene <r3 logs> > shot-1.log` EXIT=0. The script (scratch, in the log folder, a copy of round 2's) starts `build/zene` offscreen via tests/control_socket_harness.py, then over the control socket runs `track.add` (instrument "Keys"), `clip.add`, `note.add_many` (48 notes), `window.note_editor_set` (opens the clip in the note editor / piano roll) and `window.screenshot` -> `piano-roll-replace-set.png` (1600x1000). `sha256sum piano-roll-replace-set.png > sha256.log` EXIT=0: 496dde0a1a70ed44d4498b99f47d741a4e5a2e95240a9f41f70180c746d7f284. I viewed the image: the Note Editor shows the 48-note clip.
- proof.json now uses only unit, worktree, commit (f125e5aa62, the commit holding the tested product code), claim and artifacts (regression-test, state-sequence ["Mode::Replace", "Mode::Overdub", "default options"], screenshot {kind, path, sha256}); how the screenshot was made is described here, not in the manifest.
- Red/green evidence is unchanged from round 2 (build-red.log BUILD_EXIT=2, test-green.log EXIT=0, in the r2 log folder); not re-run in round 3 because no code changed.
- Delegation (round 3): none. The round was a diagnostic checkpoint (rerun one script, write a manifest, append prose), smaller than writing a subagent request.

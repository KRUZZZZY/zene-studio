FIXED

# cluster new-p14-239: Replace mode repeated a linear search for every existing note

## Verdict: REAL
Before the fix, `recordoptions::replaceOverlapped` (`src/core/RecordOptions.cpp`, the vector form at :187) ran
`std::find` over the `std::vector<int>` of before-pass note ids for EVERY note of the clip, on every call, and
both callers call it once per recorded note:
- `replaceUnder` (`src/core/MidiTakeRecorder.cpp:77-93`), run from `MidiTakeRecorder::commitPlain` on
  transport stop, under `Engine::audioEngine()->requestChangesGuard()` (`MidiTakeRecorder.cpp:318`), so the
  audio engine is held for the whole erase, not only the UI thread;
- `PianoRoll::finishRecordNote` -> `PianoRoll::replaceOverlapped` (`src/gui/editors/PianoRoll.cpp:4640`) with
  `m_notesBeforePass` collected by `notePassStart` (`PianoRoll.cpp:4631`).
Cost: recorded notes x clip notes x before-pass ids. Measured by the regression tests' counter with the fix
reversed: 57,990 ids compared for 3 recorded notes over a 200-note clip (MIDI take commit), 58,670 in the piano
roll, 21,573,400 for 400 direct calls over a 400-note clip.

## Fix (`fix.patch`: include/PianoRoll.h, include/RecordOptions.h, src/core/MidiTakeRecorder.cpp, src/core/RecordOptions.cpp, src/gui/editors/PianoRoll.cpp)
- `include/RecordOptions.h:105` / `src/core/RecordOptions.cpp:194`: new overload taking the ids as a
  `std::unordered_set<int>`; it tests the cheap time overlap first and only then looks the id up (O(1)).
  The vector overload stays (API kept for any caller) and builds the set once per call, then delegates.
- `MidiTakeRecorder.cpp` `replaceUnder` builds the id set once per earlier clip; `PianoRoll.h`
  `m_notesBeforePass` is an `unordered_set<int>` filled once in `notePassStart`.
- Semantics unchanged: Replace erases overlapped before-pass notes at any pitch, notes only; Overdub and a
  null clip answer 0. No audio-thread code path, saved data, project format, undo step or control command
  changes. Every caller of `replaceOverlapped` (the two above and RecordingPassTest) checked with fff.

## Test seam (not part of fix.patch, present in both red and green trees)
`recordoptions::beforePassIdsExamined()` (`include/RecordOptions.h:106-111`, `src/core/RecordOptions.cpp:54-59,
:211-216`): a relaxed atomic counter of before-pass ids examined (each id `std::find` compared before the fix;
each id a set is built from and one per hash lookup after it). It is compiled only under `LMMS_TESTING`, the
repository's test-seam define (tests/CMakeLists.txt:13 puts it on lmmsobjs only when BUILD_TESTING; the test
loop adds it per test); in a shipping build `countExamined` is an empty function. It lets the tests bound the
erase's WORK deterministically, without a clock. Round 3 was sent back because the old test called the new
set overload and so could not compile with the fix reversed; the tests now use only API present in both trees
(the vector overload, the counter, and the real recorder / piano-roll paths).

## Regression tests (deterministic: no clock, sleeps, threads or randomness)
- `tests/src/core/MidiTakeReplaceCostTest.cpp` `replaceOverADenseClipLooksUpEachEarlierNoteOnce` (new file,
  split out of MidiTakeRecordTest.cpp for the file-length gate): 200 notes in an earlier clip, Replace mode,
  arm, `transport.record`, three live notes through `InstrumentTrack::processInEvent`, `transport.stop`
  (commit -> `replaceUnder`). Asserts the exact surviving notes and ids examined <= 200.
- `tests/src/gui/PianoRollRecordTest.cpp` `replaceOverADenseClipLooksUpEachEarlierNoteOnce`: the real
  PianoRollWindow offscreen, 200 notes in the clip, Replace mode, `record()`, three notes through the
  track's `midiNoteOn`/`midiNoteOff`. Asserts the exact surviving and recorded notes and ids examined <= 200.
  With `ZENE_PROOF_SCREENSHOT=<png>` set it also writes the roll through the `window.screenshot` control
  command (off by default).
- `tests/src/core/RecordingPassTest.cpp` `replaceOnABigClipExaminesIdsLinearlyPerCall` (round 1's test
  rewritten onto the vector API): 400 direct calls over a 400-note clip; exact erase and ids examined
  <= 400 x 801 (linear per call).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-239.r4/logs)
fix.patch = `git diff -- include/PianoRoll.h include/RecordOptions.h src/core/MidiTakeRecorder.cpp src/core/RecordOptions.cpp src/gui/editors/PianoRoll.cpp > fix.patch` (index held the red tree: pre-fix code + seam).
- GREEN: `cmake --build build --target zene RecordingPassTest MidiTakeRecordTest MidiTakeReplaceCostTest PianoRollRecordTest -j4 > build-green-5.log` EXIT=0;
  `cd build/tests && ctest -R "RecordingPassTest|MidiTakeRecordTest|MidiTakeReplaceCostTest|PianoRollRecordTest|ControlMidiTakeRecordSelfTest" --output-on-failure > test-green-5.log` EXIT=0, 100% tests passed out of 5.
- 4b RED: `git apply -R fix.patch` EXIT=0; `cmake --build build --target zene RecordingPassTest MidiTakeReplaceCostTest PianoRollRecordTest -j4 > build-red-5.log` EXIT=0 (the tests compile without the fix);
  `ctest -R "RecordingPassTest|MidiTakeReplaceCostTest|PianoRollRecordTest" --output-on-failure > test-red-5.log` EXIT=8, 3 of 3 failed, each on its work bound:
  - `RecordingPassTest.cpp(213)`: before-pass ids examined: 21573400, bound 320400
  - `PianoRollRecordTest.cpp(237)`: before-pass ids examined: 58670, bound 200
  - `MidiTakeReplaceCostTest.cpp(214)`: before-pass ids examined: 57990, bound 200
- 4b GREEN: `git apply fix.patch` EXIT=0; same build > build-green-6.log EXIT=0; same ctest > test-green-6.log EXIT=0, 100% tests passed out of 3. `git diff -- <product files>` afterwards is byte-identical to fix.patch.
- Earlier identical cycles: test-red-2.log / test-red-3.log EXIT=8 (same three bounds, the cost test then still in MidiTakeRecordTest), test-green-2/-4.log EXIT=0.
- Screenshot: `ZENE_PROOF_SCREENSHOT=<logs>/piano-roll-replace-pass.png build/tests/PianoRollRecordTest replaceOverADenseClipLooksUpEachEarlierNoteOnce > shot-1.log` EXIT=0 (built from the fixed tree, build-green-3.log EXIT=0); `sha256sum` > sha256.log: a86546be0f23f41c56f5e6b0f813b6ac00e8b3c9ea91f6176401cc475d049b9b. 1200x700 PNG; I viewed it: the 200-note staircase with three gaps where the recorded notes (keys 70/72/74) erased the overlapped notes, the gaps also visible across all pitches in the velocity lane.
  Why not the socket harness (tests/control_socket_harness.py): no control command injects live MIDI (searched src/ for processInEvent / midiNoteOn callers among ControlCommands*: none), and this box has no ALSA sequencer (`ls /dev/snd/seq`: No such file or directory), so a socket-driven Replace pass cannot be recorded here. The GUI test harness drives the real pass and calls the same `window.screenshot` handler.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-3.log` EXIT=0, RESULT: PASS (8/8; gates-1.log had failed file-length on MidiTakeRecordTest.cpp, fixed by the split).

## Delegation
Delegation: Sonnet wrote the three seam-bounded tests against the red tree (build-red-1/test-red-1) and later split the MIDI-take test into MidiTakeReplaceCostTest.cpp with its CMake/fork-sources/all-sources/upstream-modifications registration (build-move-2, test-move-1). Haiku searched the control surface for MIDI-injection commands, and ran the green / reversed / restored build-test cycles, the screenshot run and the gates (logs -2, -3/-4, -5/-6, gates-1/-3). DeepSeek was given the last cycle but its sandbox mounts the log folder read-only, so it ran nothing and changed nothing. I designed the seam and the fix split, wrote the product code and the screenshot hook, checked every log cited here, and committed.

## Self-check
- Red/green: the same three tests compile and FAIL with fix.patch reversed (test-red-5.log EXIT=8, failures only on the work bounds above) and PASS with it applied (test-green-6.log EXIT=0).
- Deterministic: counts, not time; fixed note layouts; transport advanced by `renderNextPeriod` / `setPlayPos`.
- Complete: both product callers use the set built once per pass; the vector overload is linear per call.
- Realtime: the commit already runs under requestChangesGuard on the UI thread; the change removes work there. The counter is one relaxed atomic add, only in LMMS_TESTING builds.
- Not-real verdict evidence: n/a, the verdict is FIXED (REAL; evidence in "Verdict" above and the red counts in test-red-5.log).
- No collateral: no format, saved-data, command, undo or limit change; MidiTakeRecordTest, ControlMidiTakeRecordSelfTest and all of RecordingPassTest / PianoRollRecordTest pass (test-green-5.log).

## Other findings
None.

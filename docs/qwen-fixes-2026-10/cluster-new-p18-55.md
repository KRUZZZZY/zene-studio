FIXED

Cluster new-p18-55: System Reset incorrectly cleared MIDI running status.

## Verdict and evidence

REAL, fixed. `MidiClientRaw::parseData()` states its own rule at
`src/core/midi/MidiClient.cpp:150` ("Real-time does not affect (running)
status") and again for the clock family at `src/core/midi/MidiClient.cpp:167-170`
(real-time bytes arriving BETWEEN the bytes of another message are dispatched
and "the running status is left untouched"). The System Reset branch was the
sole exception: before this fix it set `m_midiParseData.m_status = 0;` at what
was line 157, so a running-status (data-only) note after a `0xFF`, and a note
whose data bytes the `0xFF` was interleaved into, were discarded by the
`m_status == 0` guard further down the parser.

Fix (`src/core/midi/MidiClient.cpp:154-166`): the `MidiSystemReset` branch now
only sets the event type and dispatches it through `processParsedEvent()`,
exactly as before, but no longer clears `m_status`. System Reset is now
treated like every other `0xF8..0xFF` byte in the same function: dispatched
immediately, surrounding running status (including a partially assembled
message) untouched. The dispatch behaviour is unchanged - `MidiSystemReset`
still reaches `processParsedEvent()` (`MidiLearn`, retro capture which does
not record real-time types, and the ports), and the clock family still goes to
`MidiClock::handleInputMessage()` at `src/core/midi/MidiClient.cpp:179-181`.

Note on the external spec, recorded because it was checked this session: the
MIDI 1.0 Detailed Specification
(https://ia601801.us.archive.org/4/items/MIDI_1.0_Detailed_Specification_V4.2.1_96-1-4/MIDI_1.0_Detailed_Specification_V4.2.1_96-1-4.pdf)
says in its Running Status section that real-time messages should not affect
running status, and its Running Status Buffer setup says nothing is done to
the buffer during reception of real-time messages; the same document also
lists "Clear Running Status" among the power-up operations an instrument
carries out on recognising System Reset. This DAW does not implement those
power-up instrument operations for a received reset (no `MidiSystemReset`
handling exists in `MidiPort` or downstream; the only product references are
`include/Midi.h:58` and the parser branch itself), so the parser's own stated
contract above is the governing one here, and it resolves in favour of
preserving running status, consistently for all real-time bytes. If the
project later wants power-up reset semantics on receipt, that is a deliberate
exception to document at this branch, not a parser-state side effect.

## Regression test

`tests/src/core/MidiClockSourceTest.cpp:337`
`systemResetBetweenRunningStatusNotesKeepsTheSecondNote()` drives the real
byte parser (`NamingRawClient::feed()` -> `MidiClientRaw::parseData()`) and
reads parsed events from the client's retro-capture ring:

- `0x90 0x3C 0x64 0xFF 0x3E 0x66` - a note-on, a System Reset, then a
  data-only (running-status) note-on. Expects 2 captured events; the second
  is NoteOn channel 0, key `0x3E`, velocity `0x66`.
- `0x90 0x3C 0xFF 0x64` - System Reset between the two data bytes of one
  note-on. Expects 1 captured event, key `0x3C`, velocity `0x64`.

The test was first written in `MidiClockTest.cpp`; Gate 7 then reported that
file at 534 code lines (it sat at 499 before, at the 500 limit). The test was
moved, unweakened and with the same assertions, into
`MidiClockSourceTest.cpp` beside the other `parseData()`-driven case in that
file (whose header already records that split for the same ratchet reason).
No gate limit or baseline was changed. The RED/GREEN runs below were re-done
at the final location.

## Commands and EXIT codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-55.r1/logs/`.
Builds used `-j4`; ctest was run from `build/tests`.

First RED/GREEN at the original location (`MidiClockTest`):

- `cmake --build build --target MidiClockTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R MidiClockTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=8
  (FAIL: `systemResetBetweenRunningStatusNotesKeepsTheSecondNote`, bufferedCount Actual 1 vs Expected 2 - the note after `0xFF` was discarded)
- After the fix: build EXIT=0 (`build-2.log`), `ctest -R MidiClockTest` EXIT=0 (`test-2.log`)

Gate failure that forced the move:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=1
  (FAIL file-length: `tests/src/core/MidiClockTest.cpp` 534 code lines; all other gates PASS)

Final RED/GREEN at the final location (`MidiClockSourceTest`), procedure 4b:

- `cmake --build build --target MidiClockSourceTest -j4 > .../logs/build-7-source-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R MidiClockSourceTest --output-on-failure > .../logs/test-7-source-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `git diff -- src/core/midi/MidiClient.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target MidiClockSourceTest -j4 > .../logs/build-8-source-reverted.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R MidiClockSourceTest --output-on-failure > .../logs/test-8-source-reverted.log 2>&1; echo EXIT=$?` -> EXIT=8
  (FAIL: bufferedCount Actual 1 vs Expected 2 - test catches the bug without the fix)
- `git apply .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target MidiClockSourceTest MidiClockTest -j4 > .../logs/build-9-restored.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'MidiClockTest|MidiClockSourceTest|MidiClockCaptureOutputTest' --output-on-failure > .../logs/test-9-family.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target zene -j4 > .../logs/build-10-zene.log 2>&1; echo EXIT=$?` -> EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-2.log 2>&1; echo EXIT=$?` -> EXIT=0 (RESULT: PASS, all 8 gates PASS)

Earlier family check, recorded for honesty: `ctest -R MidiClock` first ran
with EXIT=8 (`test-5-midiclock-family.log`) because `MidiClockSourceTest`,
`MidiClockCaptureOutputTest` and `MidiClockMenuTest` executables were not yet
built (Not Run). The two parser-relevant siblings were then built and passed
(`build-5-siblings.log` EXIT=0, `test-6-midiclock-relevant.log` EXIT=0).
`MidiClockMenuTest` (GUI menu, no GUI file changed here) was not built or run.

Registration: `tests/upstream-modifications.txt` gains one entry for
`src/core/midi/MidiClient.cpp` and one for
`tests/src/core/MidiClockSourceTest.cpp`, appended at the end of the file
(which ends with a newline). No new product file, no header change, so no
`fork-sources.txt` entry and no wider rebuild obligation; `zene` was rebuilt
anyway (EXIT=0 above).

## Self-check

- The regression test FAILS with the product change reverted and PASSES with
  it: reverted `ctest -R MidiClockSourceTest` EXIT=8 (`test-8-source-reverted.log`,
  Actual 1 vs Expected 2), restored EXIT=0 (`test-9-family.log`, which also
  runs `MidiClockTest` and `MidiClockCaptureOutputTest`). Commands are listed
  above with their EXIT codes.
- The test is deterministic: no wall-clock, sleeps or races. It feeds fixed
  byte sequences through `parseData()` on the test thread and reads the
  retro-capture ring synchronously; the only seam is the existing
  `NamingRawClient`/`retroCapture()` harness already used by this file and by
  `MidiClockTest::aFreshParserDiscardsALeadingDataByte`.
- The fix is at the cause and complete: the cause was the single
  `m_status = 0` assignment in the `0xFF` branch. Siblings checked: the clock
  family (`0xF8..0xFC`, `src/core/midi/MidiClient.cpp:179-181`) already left
  running status untouched and still does; other real-time bytes
  (`0xF9/0xFD/0xFE`) still map to no clock message and touch nothing; system
  common (`0xF0..0xF7`) still cancels running status at
  `src/core/midi/MidiClient.cpp:196`; a voice status byte still overwrites
  running status and resets the byte counter; data bytes with no status are
  still discarded (the fresh-parser test in `MidiClockTest` passes in the
  family run). No other product code references `MidiSystemReset`
  (`include/Midi.h:58` enum, and this branch): there is no second parser path
  clearing status on `0xFF`, and the ALSA-sequencer client path receives
  already-decoded sequencer events rather than raw bytes, so it has no
  running-status buffer to clear. Output encoding (`processOutEvent`) is
  untouched.
- No collateral damage: no saved-data or project format change (parser state
  is in-memory only), no new limit or check, no command added. Behaviour
  outside the bug is unchanged: System Reset is still dispatched as a
  `MidiSystemReset` event, and a status byte after a reset still starts a new
  message exactly as before; the only change is that data bytes following a
  reset now complete the running-status message they belong to.
- Realtime/undo/commands: the fix removes one assignment and adds a comment;
  `parseData()` runs on MIDI reader threads, not the audio render path, and
  nothing added allocates, locks, logs or emits. No control command was added,
  so no reversibility class or commands snapshot is affected. Undo is not
  involved (no model state changes).
- Verdict evidence: REAL bug at the former `src/core/midi/MidiClient.cpp:157`
  (`m_status = 0` in the System Reset branch), contradicting the parser's own
  rule at `src/core/midi/MidiClient.cpp:150` and `:167-170`; fixed at
  `src/core/midi/MidiClient.cpp:154-166`; held by
  `tests/src/core/MidiClockSourceTest.cpp:337`.
- Gates: `feature_check.py` EXIT=0, RESULT PASS (`feature-check-2.log`), after
  resolving the first run's file-length FAIL by moving (not weakening) the
  test; see above.

## Other findings

- The MIDI 1.0 specification's System Reset power-up list ("Clear Running
  Status") versus its general real-time running-status rule is a genuine
  spec tension, noted under Verdict. If a future change wants instrument
  power-up semantics on receipt, it should be implemented deliberately (and
  would need downstream handlers, which do not exist today) rather than by
  clearing parser state. Not changed here.
- `MidiClientRaw::processOutEvent()` has no `MidiSystemReset` case, so sending
  a reset event out through a raw client falls into the default `qWarning`.
  That is the output path, outside this finding (parser input), and was left
  unchanged.

FIXED

Verdict: REAL, fixed. OpulenZ ignored the cents (Data Entry LSB, CC 38) part of the
pitch-bend-sensitivity RPN, so MSB 2 + LSB 50 bent +/-200 cents instead of +/-250.

## Evidence before the fix

- plugins/OpulenZ/OpulenZ.cpp (pre-fix lines 367-371): the only data-entry case was
  `MidiControllerDataEntry` (CC 6), setting `pitchBendRange = event.controllerValue() * 100`.
  No CC 38 case existed; a tree-wide search for `MidiControllerDataEntryLSB` returned
  0 matches, and include/Midi.h named only `MidiControllerDataEntry = 6` (line 91).
- Spec basis: the MIDI 1.0 control-change table defines RPN 00/00 pitch-bend
  sensitivity as "MSB = +/- semitones, LSB = +/- cents"
  (https://midi.org/midi-1-0-control-change-messages), and the MMA detailed
  specification states "The MSB of Data Entry represents the sensitivity in
  semitones and the LSB of Data Entry represents the sensitivity in cents"
  (https://ccrma.stanford.edu/~esteban/teaching/McGill_MUMT306/M1_v4-2-1_MIDI_1-0_Detailed_Specification_96-1-4.pdf).
  FluidSynth made the same fix for the same defect (PR #1358, "handle both because
  msb might come first ... data entry should work regardless of the order") and
  later cleared data entry on (N)RPN reception (PR #1690).

## Fix (at the cause, in the RPN handler)

- include/Midi.h:92: new `MidiControllerDataEntryLSB = 38` beside the existing CC 6.
- plugins/OpulenZ/OpulenZ.h:141-142,151: `pitchBendRangeSemitones` /
  `pitchBendRangeCents` parts and `setPitchBendRangeFromDataEntry(bool, int)`.
- plugins/OpulenZ/OpulenZ.cpp:171-172: initialised to 1 semitone + 0 cents, i.e. the
  previous default total of 100 cents.
- plugins/OpulenZ/OpulenZ.cpp:367-380: both RPN-number CCs now also restart the
  cents part at zero (a new data-entry transaction), and CC 6 / CC 38 share one path.
- plugins/OpulenZ/OpulenZ.cpp:412-423: `setPitchBendRangeFromDataEntry` ignores data
  entry unless RPN 0,0 is selected, stores its own byte (semitones or cents), and
  rebuilds `pitchBendRange = semitones * 100 + cents`. Either byte order works.
- Review round 2 (NRPN deselection): include/Midi.h:103-104 names the NRPN
  controllers (98/99), and plugins/OpulenZ/OpulenZ.cpp:379-383 handles them by
  invalidating the RPN selection (RPNcoarse/RPNfine back to the 255 construction
  sentinel, cents part restarted). An NRPN selection therefore replaces any earlier
  RPN 0,0 selection, so data entry addressed to the NRPN can no longer move the
  bend range through the stale RPN. This is integer assignment only, inside the
  same existing mutex section — no new allocation, lock or log.

Sibling/internal sender preserved: InstrumentTrack::updatePitchRange
(src/tracks/InstrumentTrack.cpp:906-916) selects RPN 0,0 and sends only CC 6 with the
integer track pitch range. Because selecting the RPN restarts the cents part at zero,
that path still yields exactly `midiPitchRange() * 100` cents — no stale cents can
carry over. Regression slot `pitchBendSensitivityResetAndOtherRpn` pins both that
reselection behaviour and that data entry under RPN 0,1 (channel fine tuning) leaves
the bend range alone.

No collateral surface: the two new fields are runtime-only (saveSettings/loadSettings
unchanged, so old projects load exactly as before); the new code is integer arithmetic
inside the existing emulator-mutex section of handleMidiEvent — no allocation, lock,
log or wait is added anywhere, and no control command or undo step is touched.
Cents values are not clamped, matching the pre-existing unclamped MSB handling and
FluidSynth's `msb + lsb/100` computation; valid MIDI data bytes are 0-127 anyway.

## Regression test

Extended the existing OpulenZ test file (it already compiles the plugin sources and
exercises the real instrument), tests/src/plugins/OpulenZLifetimeTest.cpp:291,318,336:
`pitchBendSensitivityIncludesDataEntryCents` (the finding's MSB-2/LSB-50 scenario,
asserting range 250, bend +249 at full up, and a raised F-number for key 69),
`pitchBendSensitivityCentsBeforeSemitones` (LSB-first order, full-down bend -250),
`pitchBendSensitivityResetAndOtherRpn` (reselection clears stale cents, other RPN
ignored, range 300 / bend +299). The test uses the literal controller number 38 and
only pre-existing members, so it compiles and fails on assertions against the
unfixed tree — no sleeps, no wall-clock, deterministic integer expectations.
Review round 2 added `pitchBendSensitivityIgnoredAfterNrpnSelection`
(tests/src/plugins/OpulenZLifetimeTest.cpp:379): RPN 0,0 with MSB 2 / LSB 50 gives
250, then NRPN selection (first the CC 99 byte alone, then CC 99+98) followed by
data entry CC 6=9 / CC 38=99 must leave the range at 250, and reselecting RPN 0,0
restores data-entry addressing (225, full-up bend +224). It spells CC 98/99 as
test-local literals for the same revert-compiles reason as CC 38.

## Commands and EXIT codes (logs in .../runs/new-p12-171.r1/logs/)

- RED: `cmake --build build --target OpulenZLifetimeTest -j4` EXIT=0 (build-1.log);
  `ctest -R OpulenZLifetimeTest --output-on-failure` (from build/tests) EXIT=8
  (test-1.log): all three new slots FAIL, `Actual pitchBendRange: 200, Expected: 250`.
- GREEN: rebuild EXIT=0 (build-2.log); `ctest -R OpulenZLifetimeTest` EXIT=0 (test-2.log).
- Family: `cmake --build build --target PluginPortsMigrationTest -j4` EXIT=0 (build-3.log);
  `ctest -R OpulenZ --output-on-failure` EXIT=0 (test-family.log), 5/5 passed
  (OpulenZLifetimeTest, OpulenZ, OpulenZSpanSize, OpulenZZeroFrameCount, OpulenZHz2fnumRange).
- `cmake --build build --target zene -j4` EXIT=0 (build-4.log) — rebuilt after the
  include/Midi.h and OpulenZ.h changes.
- Negative control (procedure 4b): `git diff -- plugins/OpulenZ/OpulenZ.cpp
  plugins/OpulenZ/OpulenZ.h include/Midi.h > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-5.log);
  `ctest -R OpulenZLifetimeTest --output-on-failure` EXIT=8 (test-3.log, 200 vs 250);
  `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-6.log);
  `ctest -R OpulenZLifetimeTest --output-on-failure` EXIT=0 (test-4.log).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` EXIT=0 (feature-check.log): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
  file-length all PASS (complexity/file-length: no new item in changed files; lizard
  shows the new helper at CCN 3, the new test slots at CCN 1, and handleMidiEvent
  unchanged at its baseline CCN 21).

Review round 2 commands (logs in .../runs/new-p12-171.r2/logs/):

- RED (NRPN regression written against the round-1 code): rebuild EXIT=0
  (r2 build-1.log); `ctest -R OpulenZLifetimeTest --output-on-failure` EXIT=8
  (r2 test-1.log): new slot FAILs, `Actual pitchBendRange: 299, Expected: 250`
  (CC 38=99 after NRPN selection had moved the range), the three round-1 slots PASS.
- GREEN: rebuild EXIT=0 (r2 build-2.log); `ctest -R OpulenZLifetimeTest` EXIT=0
  (r2 test-2.log). Family: `PluginPortsMigrationTest` + `zene` build EXIT=0
  (r2 build-3.log); `ctest -R OpulenZ --output-on-failure` EXIT=0 (r2 test-3.log), 5/5.
- Negative control: `git diff -- include/Midi.h plugins/OpulenZ/OpulenZ.cpp >
  .../r2/logs/fix.patch` EXIT=0; `git apply -R` EXIT=0; rebuild EXIT=0 (r2 build-4.log);
  `ctest -R OpulenZLifetimeTest` EXIT=8 (r2 test-4.log, NRPN slot 299 vs 250);
  `git apply` EXIT=0; rebuild EXIT=0 (r2 build-5.log); test EXIT=0 (r2 test-5.log);
  `zene` rebuild EXIT=0 (r2 build-6.log).
- Gates round 2: `feature_check.py <worktree>` EXIT=0 (r2 feature-check.log), all PASS.

## Registration

- tests/upstream-modifications.txt: appended entries for plugins/OpulenZ/OpulenZ.cpp,
  plugins/OpulenZ/OpulenZ.h and include/Midi.h (inherited files changed), each naming
  cluster new-p12-171 and the regression slots; file still ends with a newline.
- tests/src/plugins/OpulenZLifetimeTest.cpp was already registered in
  tests/fork-sources.txt; no new source file was created. Round 2 appended two
  further upstream-modifications.txt lines (OpulenZ.cpp, Midi.h) for the NRPN
  deselection, each naming the new regression slot.

## Self-check

Answers to the submit check's ASK items, in its order:

1. Fails without / passes with: yes — round 1: exit 8 without (200 vs 250), 0 with.
   Round 2 (NRPN): exit 8 without this round's product change (299 vs 250,
   r2 test-4.log), 0 with it (r2 test-5.log). Commands recorded above.
2. Deterministic: yes — no sleeps, timers or threads are involved. The seam is the
   real instrument's public handleMidiEvent driven directly with injected MidiEvent
   values (RPN CCs 100/101, NRPN CCs 98/99, data entry CC 6/38, pitch bends
   0/8192/16383) and the assertions read the resulting integer range/bend/F-number fields.
3. At the cause and complete: the change is inside the one RPN handler that dropped
   CC 38. Callers/siblings checked: the only in-tree sender of this RPN,
   InstrumentTrack::updatePitchRange (InstrumentTrack.cpp:906-916, MSB-only), keeps
   its exact previous result because RPN selection restarts the cents part; external
   hardware/MIDI-file senders in either byte order now get semitones*100+cents; data
   entry under any other RPN is ignored exactly as before (pinned by
   pitchBendSensitivityResetAndOtherRpn); NRPN selection (CC 98/99, the other
   parameter-number family) now deselects the RPN so NRPN data entry cannot reach
   the bend range (pinned by pitchBendSensitivityIgnoredAfterNrpnSelection, including
   the single-first-byte case); no other plugin handles this RPN in-tree
   (tree search found only OpulenZ and InstrumentTrack).
4. No collateral damage: pitchBendRange was already a runtime-only field with a
   100-cent default; the new parts initialise to the same 100 cents and
   saveSettings/loadSettings are untouched, so saved projects load identically.
   No new limit or check is added (cents are not clamped, matching the existing
   MSB handling), so no legitimate caller is rejected or altered.
5. ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — the verdict is FIXED
   (the bug was reproduced on this branch first: test-1.log, actual 200 vs 250).

- Test fails without the fix and passes with it: yes, mechanically proven above
  (test-3.log EXIT=8 without, test-4.log EXIT=0 with; procedure 4b commands recorded).
- No skip added: the test file contains no QSKIP/QEXPECT_FAIL/GTEST_SKIP/xfail
  (verified by scanning the file this session); nothing is timing-based.
- Complexity/file length: new functions CCN 1 (tests) and 3 (round-1 helper), all
  <= 10 (handleMidiEvent was already baseline-listed at CCN 21 and is not a new
  gate item); test file 418 lines (< 500); OpulenZ.cpp was already over the length
  baseline and the gate reports no new item (feature-check.log PASS, both rounds).
- Registration/gates: feature_check.py RESULT: PASS, EXIT=0 (above).
- GUI/transport files: no src/gui entry point and no Song/Record/Undo/Transport
  file is changed, so no screenshot harness or state-sequence applies; the changed
  plugin view is untouched (only the instrument's MIDI handler and header fields).
- Realtime/undo/commands: no new allocation, lock, log or command (see Fix above);
  the only calls added run inside handleMidiEvent's existing mutex section.

## Other findings

- Pre-existing, unchanged by this fix and outside the finding's scenario: changing
  the bend range (CC 6 before, CC 6/CC 38 now) does not re-tune an already-held bend
  until the next pitch-bend event arrives (the CC 6 path never retuned either).
  Left as-is to keep behaviour outside the bug identical.

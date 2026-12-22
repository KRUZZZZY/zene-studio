FALSE-POSITIVE

# Cluster new-p22-43-port: "arpeggiate's updown pattern drops the middle voice for exactly three notes"

## Verdict

FALSE-POSITIVE. Both updown implementations play the middle voice of a three-note chord directly
in engine-rendered tests. There are exactly two "arpeggiate updown" paths in the product, and both
were checked by brute force over their index math and by deterministic tests that render/play the
real code.

## Evidence (file:line, current tree `bugs/qwen-new-p22-43-port-port`, base `9e861bbeb`)

Two updown implementations exist:

1. Realtime arpeggiator — `InstrumentFunctionArpeggio::processNote`, `src/core/InstrumentFunctions.cpp:428`:
   - `:45-46` the chord table: index 1 is "Major" `{0, 4, 7, -1}` — three tones.
   - `:466` `singleNoteRange = cur_chord_size * arpRange * repeats`; `:468` `range` (times base-note count in sort mode).
   - `:529-544` up/down cycle: raw index `% (range*2 - 2*repeats)`, indices `>= range` mirrored down
     (`range - idx % (range-1) - repeats`); `:552` divide by `repeats` gives note steps
     (for a 3-tone chord, range 1, repeats 1: `0,1,2,1` — keys 60, 64, 67, 64); `:562-565` down/up inverts.
   - Brute-force probe of this index math (`probe-arp.cpp`, `probe-sarp.cpp` in the log folder):
     chords 1–4 × range 1–4 × repeats 1–3 × cycle 0–2, both non-sort and sort modes — every step and
     every (base-note, chord-tone, octave) triple is reached in all configurations (0 missing).
2. Piano-roll tool `note.arpeggiate` — `runOrder`, `src/core/ControlCommandsNoteTools.cpp:102-115`:
   - `:106-107` stable sort by key; `:109-112` updown appends the reversed interior
     (`down.rbegin()+1 .. down.rend()-1`), skipping only the duplicated endpoints. For three notes:
     `[0,1,2,1]` — the middle voice plays. Standalone probe (`probe-runorder.cpp`): n=3 → `0 1 2 1`;
     n=4 → `0 1 2 3 2 1`.

## Regression tests (pin the correct behaviour, both paths)

- `tests/src/core/NoteToolsTimingTest.cpp` — `updownArpeggiateOfThreeNotesKeepsTheMiddleVoice`:
  `note.arpeggiate` (pattern `updown`, rate 12) on a 60/64/67 chord of 96 ticks must write exactly
  `60, 64, 67, 64, 60, 64, 67, 64` at ticks 0,12,…,84, and one `control.undo` must restore the chord.
  (Lives in NoteToolsTimingTest because NoteToolsTest.cpp is at its file-length ratchet, as that
  file's header states for the same reason.)
- `tests/src/core/NotePlaybackTest.cpp:480` (declaration) +
  `tests/src/core/NotePlaybackTestParts2.h` — `upDownArpeggioOfThreeToneChordKeepsTheMiddleTone`:
  realtime arpeggiator, "Major" chord (arp index 1), range 1, repeats 1, UpAndDown and DownAndUp,
  rendered offline for 256 periods; keys 60, 64 and 67 must all sound. (Defined in Parts2.h because
  Parts1.h crossed the file-length gate; the fixture, helpers and target are unchanged.)
- Both tests are deterministic: no wall clock, no sleeps, no RNG (skip/miss rates are 0).

## Discriminating power (mutant probes — the finding's symptom put into the code)

No product defect exists, so there is no product fix to revert for the RED proof (procedure 4b
applied to a pinning test). Instead the described symptom was introduced into each product file and
both new tests failed, then the mutants were removed (`git restore`) and both passed again:

- `ControlCommandsNoteTools.cpp:112` `down.rbegin() + 1` → `+ 2` (middle voice dropped):
  build EXIT 0, `NoteToolsTimingTest` EXIT 8 —
  `FAIL! : updownArpeggiateOfThreeNotesKeepsTheMiddleVoice() Compared values are not the same`
  (test-8-mutant-tools.log).
- `InstrumentFunctions.cpp:552` after `cur_arp_idx /= repeats;`, added
  `if (cur_arp_idx == 1 && range / repeats == 3) { cur_arp_idx = 0; }` (middle tone never sounds):
  build EXIT 0, `NotePlaybackTest` EXIT 8 —
  `FAIL! : upDownArpeggioOfThreeToneChordKeepsTheMiddleTone() ... (direction 2 sounded keys: 60 67)`
  (test-7-mutant-rt2.log).
- Restored (`git diff` on product files is empty): build EXIT 0, all three test binaries EXIT 0
  (build-10-green.log, test-9-green.log).

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-43-port.r2/logs`. Builds:
`cmake --build build --target <T> -j4`; tests run from `build/tests`:
`ctest -R '<family>' --output-on-failure`.

| # | Command | Log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target NoteToolsTest NotePlaybackTest -j4` (first test placement; sign-compare warning-as-error in the new test) | build-1.log | 2 |
| 2 | same, after `qsizetype` loop fix | build-2.log | 0 |
| 3 | `ctest -R '^(NoteToolsTest\|NotePlaybackTest)$'` | test-1.log | 0 (100% passed) |
| 4 | mutant `rbegin()+2` + realtime down-leg mutant; build both targets | build-3-mutant.log | 0 |
| 5 | `ctest -R '^(NoteToolsTest\|NotePlaybackTest)$'` under mutants | test-2-mutant.log | 8 — `updownArpeggiateOfThreeNotesKeepsTheMiddleVoice` FAIL; realtime test passed (down-leg-only mutant does not remove the middle tone, which also sounds on the up leg), so a symptom-faithful realtime mutant was used next |
| 6 | realtime symptom mutant (`cur_arp_idx == 1` → 0 for a 3-range); build `NotePlaybackTest` | build-4-mutant-rt.log | 0 |
| 7 | `ctest -R '^NotePlaybackTest$'` | test-3-mutant-rt.log | 8 — `upDownArpeggioOfThreeToneChordKeepsTheMiddleTone ... sounded keys: 60 67` |
| 8 | `git restore` product files; rebuild all three test targets | build-5-restored.log | 0 |
| 9 | `ctest -R '^(NoteToolsTimingTest\|NoteToolsTest\|NotePlaybackTest)$'` | test-4-restored.log | 0 |
| 10 | `python3 feature_check.py <worktree>` (first placement) | gate-1.log | 1 — FAIL file-length: `NotePlaybackTestParts1.h` (507) and `NoteToolsTest.cpp` (514) over 500 code lines. Fixed by moving the tests (NoteToolsTimingTest.cpp; NotePlaybackTestParts2.h); no gate or baseline changed. |
| 11 | rebuild after moves | build-6-moved.log / build-7-final.log | 0 |
| 12 | `ctest -R '^(NoteToolsTimingTest\|NoteToolsTest\|NotePlaybackTest)$'` after moves | test-5-moved.log / test-6-final.log | 0 |
| 13 | `python3 feature_check.py <worktree>` | gate-2.log | 0 — all 8 rows PASS, RESULT: PASS |
| 14 | realtime symptom mutant re-applied in final placement; build | build-8-mutant-rt2.log | 0 |
| 15 | `ctest -R '^NotePlaybackTest$'` | test-7-mutant-rt2.log | 8 — middle-tone test FAIL (sounded keys: 60 67) |
| 16 | `git restore src/core/InstrumentFunctions.cpp` | — | 0 |
| 17 | tool symptom mutant (`rbegin()+2`) re-applied in final placement; build `NoteToolsTimingTest` | build-9-mutant-tools.log | 0 |
| 18 | `ctest -R '^NoteToolsTimingTest$'` | test-8-mutant-tools.log | 8 — updown test FAIL |
| 19 | `git restore src/core/ControlCommandsNoteTools.cpp`; rebuild all three | build-10-green.log | 0 |
| 20 | `ctest -R '^(NoteToolsTimingTest\|NoteToolsTest\|NotePlaybackTest)$'` | test-9-green.log | 0 (100% passed) |

Only test files differ from the base (`git diff --stat`: NotePlaybackTest.cpp +4,
NotePlaybackTestParts2.h +38, NoteToolsTimingTest.cpp +29, plus this report). No product code changed.
NotePlaybackTestParts1.h and NoteToolsTest.cpp are back at their base contents (`git status` clean
for them) after the moves in rows 10–12.

## Self-check

- Each new test FAILS with the defect present and PASSES without it: no product defect exists; rows
  14–15 and 17–18 put the finding's exact symptom (middle voice/tone dropped) into the product files
  and both new tests FAIL (EXIT 8); rows 19–20 restore the product files and both PASS (EXIT 0).
- Deterministic: offline rendering / direct command invocation only; no wall clock, sleeps or races;
  skip/miss rates are 0 so no RNG is consumed.
- Fix at the cause: no product fix — the finding does not hold at
  `src/core/InstrumentFunctions.cpp:529-565` or `src/core/ControlCommandsNoteTools.cpp:109-112`
  (evidence above, plus the brute-force probes over both index computations).
- No collateral damage: no product code changed; saved data and old projects load exactly as before.
  The whole `NoteToolsTimingTest|NoteToolsTest|NotePlaybackTest` family passes (row 20), including
  the pre-existing arpeggio tests `upDownArpeggioWithRepeatsReachesEveryStep` and
  `upDownArpeggioHandlesRepeatedSinglePitch`.
- Realtime/undo/commands: no product code changed, so nothing new on the audio thread; no control
  command added (`note.arpeggiate` schema and the snapshot canary are untouched); the new tool test
  asserts one `control.undo` restores the chord.
- Gates: `feature_check.py` RESULT: PASS (row 13, gate-2.log); complexity and file-length have no
  new items (the two tests were placed in files with headroom instead of growing ratcheted files).
- Not verified: nothing material. Local TSan does not run on this box (per the brief); the change is
  test-only, so no race analysis applies. The realtime test renders with the dummy/offline path the
  neighbouring arpeggio tests use.

## Other findings

None.

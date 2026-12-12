FIXED

# Cluster new-p10-361: negative note positions rounded to the wrong score grid

## Verdict: REAL
`src/core/ScoreExport.cpp:52` (before the fix: line 48) snapped every position with
`(ticks + Grid / 2) / Grid * Grid`, where `Grid = 3` is a 64th. C++ `/` truncates toward zero, so adding the half
step before the division rounded a NEGATIVE tick up, toward zero, not to its nearest 64th: -3, already on a grid
line, came out as 0, and -5 came out as -3. The position is reachable: `Note::setPos` (`src/core/Note.cpp:370-373`)
stores a position with no clamp and `MidiClip::addNote` (`src/tracks/MidiClip.cpp:190`) validates nothing, so the
exporter is handed such a clip. The score's first bar then shows the mis-rounded value: `writeBar` clamps a note's
START to the bar line (`src/core/ScoreExport.cpp:273`) but its END comes from the same `snapped()`, so at -3 both
ends collapse to 0 and a 64th note is invented at tick 0 - which is what the RED run printed.

The finding's own example ("-5 exports at -3") is not what is visible: a start snapped below 0 is clamped to the bar
line, so starts of -5 and -6 render the same span. The shift is visible at -3 and -2, the two positions the old
formula rounded to 0. Cause and verdict are unchanged; the numbers below are the measured ones.

## Fix
- `src/core/ScoreExport.cpp:52`: `snapped()` takes the half step off a negative tick before the truncating division
  (`ticks < 0 ? ticks - Grid / 2 : ticks + Grid / 2`), so it rounds half away from zero on both sides. Every
  non-negative tick takes the old path unchanged, so every score written before this change is byte-identical
  (held by the untouched slots `aClipBecomesAScore`, `aChordOfMixedLengthsBecomesVoices`,
  `aScoreRefusesTicksTooLargeToSnap`). `startsOf` and `barTicksOf` (whose input is always positive) are its only
  callers and neither changed, nor did anything else in the file.
- No new command, so the ControlCommandsSnapshot canary does not move (`clip.export_musicxml` already exists and is
  untouched). No undo step: the export mutates nothing. No saved-format change, no header change, and no code on the
  audio thread - the exporter runs on the control thread and writes a file.

## Regression test
`ArrangeToolsTest::aNegativeNoteKeepsItsOwnGridLine`, `tests/src/core/ArrangeToolsTestParts1.h`, declared at
`tests/src/core/ArrangeToolsTest.cpp:229`. In-memory clip, fixed ticks, no clock, thread or randomness:
- a note at -3 and a note at -2, one 64th long each, so each ends at or before tick 0: the score must contain no
  `<step>` at all and one measure of rest;
- a note from -5, 8 ticks long (three of them inside the first bar) must still be drawn once - `<step>E</step>` with
  `<duration>3</duration>` - because the fix must not drop what the clip can hear.

## Test matrix
| path | coverage |
| --- | --- |
| normal | notes at tick 0 and later: `aClipBecomesAScore` and `aChordOfMixedLengthsBecomesVoices` (unchanged, pass in `test-5-green-fix.log`) |
| the defect | a note wholly before the score's first tick: the new slot, notes at -3 and -2 |
| a note crossing tick 0 | the new slot, the note at -5 that keeps three ticks inside the bar |
| refusal / failure | `aScoreRefusesTicksTooLargeToSnap` (the 3471 tick-range refusal) still passes; this fix adds no refusal |
| exhaustion | no new bound: `lastScoreTick` and the `int64` width of the 3471 fix are untouched, and `snapped` still computes `ticks +/- Grid / 2` in 64 bits |
| reconfiguration | none exists for this feature: the time signature is an argument, not state, and the exporter reads nothing else |
| audio thread | none: `musicXmlOf` is called only from `clip.export_musicxml` on the control thread and from the test; the diff adds no allocation, lock, wait, log or Qt call, and `snapped` is called from no render path |
| platforms | a ternary on `std::int64_t` with integer division, no new API, so Qt 5.15 / MSVC / macOS build the same code; no POSIX path handling added |
| not applicable | no `state-sequence` (no Song / record / undo / transport / take / AudioEngine file touched) and no GUI harness or screenshot (no `src/gui` change) |

## Commands (exit codes copied from the logs in .../runs/new-p10-361.r1/logs)
- Baseline: `cmake --build build --target zene ArrangeToolsTest -j4 > build-1.log` EXIT=0;
  `cd build/tests && ctest -R '^ArrangeToolsTest$' --output-on-failure > test-1.log` EXIT=0 (1/1 passed).
- RED (test only, no product change): `cmake --build build --target zene ArrangeToolsTest -j4 > build-2.log` EXIT=0;
  `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-2-red.log` EXIT=8 - `FAIL! :
  ArrangeToolsTest::aNegativeNoteKeepsItsOwnGridLine() '!xml.contains(QStringLiteral("<step>"))' returned FALSE.
  (a note at -3 was drawn inside the score ...)`.
- GREEN (test + fix): `cmake --build build --target zene ArrangeToolsTest -j4 > build-3.log` EXIT=0;
  `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-3-green.log` EXIT=0 (100% tests passed out of 1).
- 4b, product patch reverted and restored (all seven lines also in `4b-exits.log`):
  `git diff -- src/core/ScoreExport.cpp > fix.patch` EXIT=0; `git apply -R fix.patch` EXIT=0;
  `cmake --build build --target zene ArrangeToolsTest -j4 > build-4.log` EXIT=0;
  `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-4-red-no-fix.log` EXIT=8 (same slot, same message);
  `git apply fix.patch` EXIT=0; `cmake --build build --target zene ArrangeToolsTest -j4 > build-5.log` EXIT=0;
  `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-5-green-fix.log` EXIT=0.
- Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` EXIT=0, printed
  `RESULT: PASS` with fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures PASS, and complexity and file-length "no new item in your files".

## Self-check
- **The regression test fails with the product change reverted and passes with it.** Reverted (fix.patch reverse
  applied, rebuild EXIT=0): `ctest` EXIT=8, the slot failed with the message quoted above (`test-4-red-no-fix.log`).
  Restored (fix.patch applied, rebuild EXIT=0): `ctest` EXIT=0 (`test-5-green-fix.log`). The first RED run, before
  any product change existed, was also EXIT=8 (`test-2-red.log`).
- **The test is deterministic.** It builds a `MidiClip` in memory with `Note(TimePos(3), TimePos(-3), 60)` and
  `Note(TimePos(3), TimePos(-2), 60)` and one `Note(TimePos(8), TimePos(-5), 64)`, and compares the string
  `musicXmlOf` returns. Fixed tick values, no timestamps, sleeps, threads, seeds or file system reads.
- **The fix is at the cause and complete.** `snapped()` is the only rounding in the file; its callers are
  `barTicksOf` (input `DefaultTicksPerBar * numerator / denominator`, always positive) and `startsOf` (a note's
  start and its end). Both were walked: positive input takes the identical path, so nothing that worked changes.
  The `int64` width of the 3471 fix is kept; `Grid / 2` is still the half step for a 3-tick grid.
- **No collateral damage.** Saved data is unaffected twice over: the note's position is clamped to
  `0..MaxSongLength-1` when a project is loaded (`src/core/Note.cpp:677-678`), so a project file cannot even carry
  the negative position this fix rounds, and every non-negative position exports exactly as before. No limit or
  check was added, so no other caller can be rejected by this change.
- **ALREADY-FIXED / FALSE-POSITIVE evidence** (the verdict is FIXED, so not applicable): the code that shows the
  defect before this commit is `src/core/ScoreExport.cpp:48` in the base commit `3f0657056`, and the test above fails
  against it.
- **Sibling commands:** the only command file in this area is `src/core/ControlCommandsScoreExport.cpp`, which this
  change does not touch (`clip.export_musicxml` already turns an empty score into a `Refused` failure). No command
  was added or changed, so no sibling command changes behaviour.

## Other findings
- `NoteTransform::quantizePositions` (`src/core/NoteTransform.cpp:258`) and groove quantize's `Nearest` mode
  (`src/core/ControlCommandsGrooveEdit.cpp:306`) carry the same `(pos + grid / 2) / grid` shape. Not changed here:
  they are a different feature, their callers bound positions to the timeline, and their tests cover the negative
  grid case (`tests/src/core/NoteTransformTest.cpp`).
- A live session can hold a note before tick 0 through the groove path, and that is a separate defect:
  `GrooveTemplate::targetTickFor` (`src/core/GrooveTemplate.cpp:192-196`) can return a negative tick for a note at
  tick 0 when the first slot's timing is negative (allowed by `setStep`), and `applyGroove` writes it - `jitteredTick`
  returns `moved` unclamped when `randomTicks <= 0` (`src/core/GrooveTemplate.cpp:429`), while its random path floors
  at 0 (`:436`). I did not reproduce it and did not change it; it is out of this finding's scope.
- `docs/qwen-fixes-2026-10/cluster-3471.md` records the earlier `snapped()` width fix in the same function; this
  change keeps that bound and only adds the sign handling.

FIXED

# Cluster new-p16-208: negative pickup notes export with a dangling tie

## Verdict: REAL
`writeBar` (`src/core/ScoreExport.cpp:274-283`) cuts every event at the bar lines, so a note that starts before
tick 0 is written from tick 0 with `from = max(event.start, barStart) = 0`. `writeSpan` then marked that fragment
tied-in because `from > event.start` (`src/core/ScoreExport.cpp:240`, pre-fix), even though the part before tick 0
is never written - the exported MusicXML carried `<tie type="stop"/>` / `<tied type="stop"/>` with no matching
tie start. The RED run printed exactly that: a 64th E4 in voice 2, duration 3, `<tie type="stop"/>`
(`test-1-red.log`). The note must stay drawn - the established contract from cluster new-p10-361
(`docs/qwen-fixes-2026-10/cluster-new-p10-361.md:35-36`: "a note from -5, 8 ticks long (three of them inside the
first bar) must still be drawn once ... because the fix must not drop what the clip can hear") - so the fragment
keeps its sounding ticks and drops only the dangling stop. That is the first of the finding's two suggested fixes
(the other, shifting the timeline to preserve the pickup, contradicts the no-timeline-shift contract above).

While tracing the longer crossing case, a second defect in the same function surfaced: `writeMeasures' bar count
was computed from `voices.front()` only, so a clip whose first voice is empty (a crossing negative note goes to
voice 2 with rest-only voice 1) exported a single bar although the note ran past the first bar line - the bar-2
fragment and its tie-out were dropped. Fixed together (below); the dangling-tie fix depends on it for the
crossing-longer-than-one-bar case to be well-formed.

## Fix
- `src/core/ScoreExport.cpp:244`: tie-in is now `from > std::max(event.start, 0) || v > 0` - a fragment ties in
  only from a cut at a bar line inside the score, or from an earlier value of the same span. A crossing note's
  first fragment (at tick 0) no longer ties in; its later fragments still tie in from the fragments the score did
  write. For every note starting at or after tick 0 the expression is identical to the old `from > event.start`
  (from events past tick 0, `max(event.start, 0) == event.start`), so every previously-tied normal note is
  unchanged - held by the untouched slots in `test-10-final.log`.
- `src/core/ScoreExport.cpp:303-307`: the bar count takes the max over every non-empty voice's end, not only
  `voices.front()`. A clip whose first voice is empty and a later voice runs long now exports the bars it sounds
  in. Empty clips still get one bar (`end = barTicks` default).
- No command added or changed (`clip.export_musicxml` already exists in
  `src/core/ControlCommandsScoreExport.cpp:64-78`, untouched), so the ControlCommandsSnapshot canary does not
  move. No undo step: the export mutates nothing. No saved-format change, no header change, no code on the audio
  thread - `musicXmlOf` runs on the control thread and writes a file.
- Registration: no new product file. `src/core/ScoreExport.cpp` is already an inherited file changed by this
  fork (listed in `tests/upstream-modifications.txt`); adding a second historical relation to the same line
  there would break the registration gates (fork-sources / all-sources-reproduce / upstream-modifications all
  PASS in `gates-4.log`, exit 0). The test file changes are in `tests/src/core/ArrangeToolsTest.cpp` and
  `tests/src/core/ArrangeToolsTestParts1.h`, both already registered.

## Test matrix
| path | coverage |
| --- | --- |
| normal | notes at tick 0 and later: `aClipBecomesAScore`, `aChordOfMixedLengthsBecomesVoices`, `aHeldNoteKeepsItsLengthWhenTheChordUnderItChanges` (unchanged, pass in `test-10-final.log`) |
| the defect | a 64th fragment of a note crossing tick 0: new slot, block 1 - one `<step>E</step>`, duration 3 kept, no `<tie ` at all |
| crossing past a bar line | new slot, block 2: two fragments, one tie start and one tie stop, start before stop, balanced |
| refusal / failure | `aScoreRefusesTicksTooLargeToSnap` (the 3471 refusal) still passes; this fix adds no refusal |
| exhaustion | no new bound: `lastScoreTick` / the 3471 width untouched; both expressions are in-range tick arithmetic on values already bounded by `startsOf` |
| reconfiguration | none exists: the time signature is an argument; the exporter reads no state |
| audio thread | none: `musicXmlOf` is called only from `clip.export_musicxml` on the control thread and from the test; the diff adds no allocation beyond the existing values vector, no lock, wait, log or Qt call |
| platforms | `std::max` on ints, no new API, so Qt 5.15 / MSVC / macOS build the same code |
| not applicable | no `state-sequence` (no Song / record / undo / transport / take / AudioEngine file touched) and no GUI harness or screenshot (no `src/gui` change) |

## Regression test
`ArrangeToolsTest::aCrossingNoteHasNoDanglingTie`, declared at `tests/src/core/ArrangeToolsTest.cpp:234`,
defined in `tests/src/core/ArrangeToolsTestParts1.h`. In-memory clip, fixed ticks, no wall clock, threads or
randomness:
- E4 from tick -5 for 8 ticks: exactly one `<step>E</step>`, `<duration>3</duration>` kept, no `<tie "` in the
  document;
- C4 from tick -48 for 336 ticks (288 inside, across the bar line): two `<step>C</step>`, one
  `<tie type="start"/>`, one `<tie type="stop"/>`, and the start precedes the stop - balanced ties.

## Commands (exit codes copied from the logs in .../runs/new-p16-208.r1/logs)
- RED (test only, no product change): `cmake --build build --target zene ArrangeToolsTest -j4 > build-1-red.log`
  EXIT=0; `cd build/tests && ctest -R '^ArrangeToolsTest$' --output-on-failure > test-1-red.log` EXIT=8 -
  `FAIL! : ArrangeToolsTest::aCrossingNoteHasNoDanglingTie() '!xml.contains(QStringLiteral("<tie
  type=\"stop\"/>"))' returned FALSE. (a dangling tie stop has no tie start to match: ... <tie type="stop"/> ...)`.
- Intermediate wrong-fix attempts (recorded for honesty): a first expression tied every note in
  (`test-2-green.log` EXIT=8, `aChordOfMixedLengthsBecomesVoices` failed); corrected to
  `from > event.start && event.start >= 0` (`test-3-green.log` EXIT=8 - only my new slot's arithmetic was wrong);
  then to `from > std::max(event.start, 0)` with the bar-count fix (`test-7-green.log` EXIT=0).
- GREEN (test + fix): `cmake --build build --target zene ArrangeToolsTest -j4 > build-7-green.log` EXIT=0;
  `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-7-green.log` EXIT=0; re-verified with the trimmed
  test: `build-10-final.log` EXIT=0, `test-10-final.log` EXIT=0 (30/30 slots, including every pre-existing score
  slot).
- 4b, product patch reverted and restored: `git diff -- src/core/ScoreExport.cpp > fix.patch` EXIT=0;
  `git apply -R fix.patch` EXIT=0; `cmake --build build --target zene ArrangeToolsTest -j4 > build-8-4b-red.log`
  EXIT=0; `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-8-4b-red.log` EXIT=8 (same slot);
  `git apply fix.patch` EXIT=0; `cmake --build build --target zene ArrangeToolsTest -j4 > build-9-4b-green.log`
  EXIT=0; `ctest -R '^ArrangeToolsTest$' --output-on-failure > test-9-4b-green.log` EXIT=0.
- Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-4.log` EXIT=0 -
  fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS,
  complexity and file-length "no new item in your files" (runs 1-3 failed only on file-length, 503/501 lines of
  the test part file, fixed by trimming the new slot's assertions; see `gates-1.log`..`gates-3.log`).

## Self-check
- **Regression test fails with the product change reverted and passes with it.** Round 2 re-proved it in this
  session (logs in .../runs/new-p16-208.r2/logs): patch generated against base `be86a89e2` and reverse applied
  (EXIT=0), rebuild EXIT=0, `ctest` EXIT=8 (`test-2-4b-red.log`, the same dangling-tie assertion); patch restored
  (EXIT=0), rebuild EXIT=0, `ctest` EXIT=0 (`test-3-4b-green.log`, `test-1-green-current.log`). Round 1 showed
  the same exits (`test-8-4b-red.log` EXIT=8, `test-9-4b-green.log` EXIT=0, and the first RED `test-1-red.log`
  EXIT=8 before any product change existed).
- **The test is deterministic.** It builds `MidiClip`s in memory with fixed `TimePos` values and compares the
  string `musicXmlOf` returns. No timestamps, sleeps, threads, seeds or file-system reads.
- **The fix is at the cause and complete.** `writeSpan` is the only place tie-in is computed
  (`src/core/ScoreExport.cpp:244`), and `writeBar` is the only caller path that can cut an event at tick 0
  (`:274-283`). Sibling paths walked: values within a span (`v > 0`) still tie in; bar-line cuts inside the
  score still tie in; tie-out (`to < event.start + event.length`) is unchanged, so a crossing note still ties
  onward. `writeMeasures`' bar count is the only other place an event's extent is read for output; it now reads
  every voice. The only caller of `musicXmlOf` is `clip.export_musicxml`
  (`src/core/ControlCommandsScoreExport.cpp:64`), which turns an empty score into `Refused` - unchanged.
- **No collateral damage.** Saved data is unaffected: project load clamps note positions to
  `0..MaxSongLength-1` (`src/core/Note.cpp:677-678`, per cluster new-p10-361), so a saved project cannot carry
  the negative start this fix handles; the export is read-only. No limit or check was added, so no caller can be
  rejected. The bar-count change only adds bars a later voice already sounds in; clips whose first voice was
  non-empty export identically (held by `aClipBecomesAScore`, `aChordOfMixedLengthsBecomesVoices`, both
  unchanged and passing).
- **ALREADY-FIXED / FALSE-POSITIVE evidence** (the verdict is FIXED, so not applicable): the defect before this
  commit is `from > event.start` at `src/core/ScoreExport.cpp:240` in base `be86a89e2`, and the new test fails
  against it (`test-1-red.log`).
- **Sibling commands:** `clip.export_musicxml` is the only command in this area; it and
  `src/core/ControlCommandsScoreExport.cpp` are untouched. No command was added, so the canary does not move.
- **Realtime / undo:** nothing new on the audio thread (export runs on the control thread); the export mutates
  nothing, so no undo step is involved; no wall-clock timing anywhere in the test.

## Other findings
- The bar-count defect fixed alongside (`writeMeasures` reading only `voices.front()'s extent) is pre-existing
  and broader than this finding: any clip whose first voice is empty while a later voice runs past the first bar
  line exported short, crossing tick 0 or not. Seen in `test-6-diag.log` (one measure for a 288-tick note).
  Covered now by the new slot's second block.
- `NoteTransform::quantizePositions` and groove quantize carry the same `(pos + grid / 2) / grid` shape noted by
  cluster new-p10-361; out of scope here, unchanged.

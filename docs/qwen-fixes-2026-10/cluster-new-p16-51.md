ALREADY-FIXED

# cluster new-p16-51 - Read clips and notes can overflow their end tick

The finding says the reader clamps a clip's and a note's start and duration to `INT32_MAX`
independently and never checks their sum, so a clip at `INT32_MAX` ticks lasting one tick ends
past the signed tick type. On this branch that sum is checked, at the two places where a clip or
a note is actually built, and a reader change merged in October (cluster new-p14-89) is what put
it there. This run adds the one boundary case the existing tests do not drive - `start` exactly at
`tick_t::max`, which leaves zero room - and proves it fails with the shipped guard made vacuous.

## Evidence: the reader checks the sum (this branch)

The site the finding cites is still the clamp, and it is only the clamp:
`src/core/DawProjectReadShared.h:238-265` `ticksFromBeats()` holds one value to
`TickLimit = std::numeric_limits<std::int32_t>::max()` (`:250`, `:261`, `:264`).
The sum check lives one file over, beside the elements it guards:

- `src/core/DawProjectReadTracks.cpp:94-105` - `durationWithinTickRange(state, startTicks,
  durationTicks, kind)`: `room = qint64(tick_t::max()) - startTicks`, and a duration that does not
  fit the room sets `state.error = "the <kind> start plus duration exceeds the engine's tick
  range"` and returns 0. The subtraction and the comparison are in `qint64`, which is the wider
  type the finding asks for.
- Notes: `src/core/DawProjectReadTracks.cpp:137-140` - the start comes from `ticksFromBeats()`,
  then `durationTicks` is the guard's result, and only `:153` appends the note.
- Clips: `src/core/DawProjectReadTracks.cpp:192-194` read start and duration, and `:230-234` write
  `clip.duration` through the guard before `:234` appends the clip. A clip with no `<Notes>` is
  never appended at all - it is counted as an audio or automation clip (`:236-244`).
- Both append sites in the reader are these two (`notes.append` at `:153`, `clips.append` at
  `:234`); there is no third path that puts a clip or note into `DawProjectModel`.
- The writer side the finding compares against is `src/core/DawProjectWrite.cpp:137-143`
  `endFitsTickRange()`, which checks `startTicks <= tick_t::max() - durationTicks`.

A second, independent net sits at the apply stage, so a model built by hand cannot overflow the
engine either: `src/core/DawProjectSession.cpp:229-245` `timelineEndpointsFit()` refuses the whole
model with the same wording before anything is applied (called at `:624`), and
`:254-258` `noteSpan()`, `:313-322` `placeImportedClip()` hold the engine-side start and length to
the room after the start.

Where it came from: `8542a3192d` "fix(dawproject): cut clip and note ends to the tick range on
import" and its QA rework `65531d8532` "qa-fix(new-p14-89): refuse overflowing endpoints" (both in
`docs/qwen-fixes-2026-10/cluster-new-p14-89.md`), merged by `db341cceed`. All three are ancestors
of this branch's HEAD (`3436a808b6`); `git merge-base --is-ancestor` returned 0 for each.

Existing tests for exactly this refusal at HEAD:
`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2274`
`readerRefusesATimelineEndpointPastTheTickRange` (model level) and `:2375`
`appliedBoundaryEndpointsStayInTheTickRange` (engine level, including a `Song::lengthChanged`
observer). Both pass on the current code (`logs/test-1.log`, `logs/test-6-family.log`).

## What this run adds

The finding's own numbers are the top of the range: a start AT `INT32_MAX` ticks leaves
`room == 0`, which neither existing test drives - `readerRefusesATimelineEndpointPastTheTickRange`
starts 79 ticks below the maximum. So the new slot
`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2326`
`readerRefusesAnEndpointStartingAtTheLastTick` asserts:

1. a clip whose `time` is the last tick in beats and whose `duration` is one tick is refused, with
   `start plus duration` in the error;
2. the same shape as a note inside a fit clip is refused the same way;
3. the boundary that fits - a zero-length clip starting at the last tick - is still read, and its
   start plus duration is exactly `tick_t::max()` (a check that rejected the top of the range
   instead of the past-it would fail here).

Nothing in `src/` changes in this commit: the guard is the shipped one. The regression test is
therefore proven against that guard (below), not against a new one.

## Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| Model, normal | clip/note well inside the range round-trips unchanged | the file's round-trip slots (`test-6-family.log`) |
| Model, failure | clip at the last tick + 1 tick is refused and names the sum | new slot, case 1 |
| Model, failure | note at the last tick + 1 tick is refused and names the sum | new slot, case 2 |
| Model, boundary | zero-length clip at the last tick is accepted; its end is `tick_t::max()` | new slot, case 3 |
| Model, boundary | 79 ticks of room, exact fit kept and not counted as rounded | `readerRefusesATimelineEndpointPastTheTickRange` |
| Model, exhaustion | clip without `<Notes>` is counted as skipped, never carried | `readerRefusesATimelineEndpointPastTheTickRange` last block |
| Reconfiguration | a refused model leaves the previous session, its undo depth and the journal whole | `appliedBoundaryEndpointsStayInTheTickRange` |
| Audio thread | the reader runs on the importing (control/UI) thread; the change is a test case, so no audio-path code is added or called | by inspection; no product line changed |
| Platforms | no Qt-6-only API and no POSIX path in the added lines (`QString::number`, `QByteArray`, `QCOMPARE`, `qRound64`) | compiles in this Qt 6 GCC build; the added code is test-only |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-51.r1/logs/`. Build commands
run in the worktree, `ctest` and the test binary in `build/tests`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | build-1.log |
| 2 | `ctest -R DawProjectInterchangeRoundTripTest --output-on-failure` | 0 | test-1.log (1/1 passed) |
| 3 | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` (with the new slot) | 0 | build-2.log |
| 4 | `./DawProjectInterchangeRoundTripTest readerRefusesAnEndpointStartingAtTheLastTick readerRefusesATimelineEndpointPastTheTickRange` | 0 | test-2.log (both PASS) |
| 5 | `git diff -- src/core/DawProjectReadTracks.cpp > logs/fix.patch` (guard made vacuous in the tree: `return durationTicks`) | 0 | fix.patch (24 lines) |
| 6 | `git apply logs/fix.patch` | 0 | worktree holds the pre-fix reader |
| 7 | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | build-6-red.log |
| 8 | `./DawProjectInterchangeRoundTripTest readerRefusesAnEndpointStartingAtTheLastTick` | 1 | test-7-red.log - `FAIL! ... 'a clip starting at the last tick and lasting one tick more was read'` |
| 9 | `git apply -R logs/fix.patch` | 0 | guard restored; `git status` shows only the test file |
| 10 | `cmake --build build --target DawProjectInterchangeRoundTripTest -j4` | 0 | build-7-green.log |
| 11 | `./DawProjectInterchangeRoundTripTest readerRefusesAnEndpointStartingAtTheLastTick` | 0 | test-8-green.log (PASS) |
| 12 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | build-5-family.log |
| 13 | `ctest -R DawProject --output-on-failure` | 0 | test-6-family.log (2/2 passed) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-1.log (RESULT: PASS) |

Disclosed, not hidden: `logs/test-5-family.log` EXIT=8 was the same `ctest -R DawProject` run
before `DawProjectDeflateImportTest` had been built (`***Not Run`, "Unable to find executable");
after building it (row 12) the family passed (row 13). `logs/test-3-red.log` EXIT=1 is an earlier
run of the same RED state as row 8, kept because it was the first one taken.

## Self-check

1. **Regression test fails with the guard reverted and passes with it.** The product change under
   test is the shipped guard, so it was reverted in the build only (`logs/fix.patch` makes
   `durationWithinTickRange` return its argument, which is the reader's pre-fix behaviour of
   clamping start and duration independently). With it: build EXIT 0 (`build-6-red.log`), test
   EXIT 1 (`test-7-red.log`, the refusal assertion reports the clip "was read"). Restored with
   `git apply -R` (EXIT 0) and rebuilt (EXIT 0, `build-7-green.log`), the same slot is EXIT 0
   (`test-8-green.log`). The commit contains no `src/` line, so no product behaviour depends on
   this run.
2. **Deterministic.** No clock, no sleep, no thread. The slot injects decimal beat values built
   from `std::numeric_limits<tick_t>::max()` (`QString::number(lastTickBeats, 'g', 17)`) and one
   tick (`1.0 / DawProjectTicksPerQuarterNote`), feeds them to the reader's public
   `dawProjectModelFromXml()`, and asserts the refusal and the accepted boundary end. No test seam
   or timing is involved.
3. **At the cause and complete.** The cause is `durationWithinTickRange` and its two call sites:
   notes at `DawProjectReadTracks.cpp:139-140` (append `:153`) and clips at `:232-234`. Both append
   sites in the reader were searched (`notes.append`, `clips.append`); there is no third. The wider
   type is `qint64` throughout the guard, matching the writer's `endFitsTickRange`
   (`DawProjectWrite.cpp:137-143`) and the apply-stage `timelineEndpointsFit`
   (`DawProjectSession.cpp:229-245`, called `:624`). No sibling path was left inconsistent - and no
   product line changed in this commit, so nothing can drift.
4. **No collateral damage.** The commit touches one test file (51 added lines, `git diff --stat`).
   Old projects and saved data load through unchanged product code. The check is not over-strict:
   the accepted boundary case is a zero-length clip starting at the last tick (end == `tick_t::max()`)
   and the pre-existing exact-fit case with 79 ticks of room; both are read, and the full
   round-trip family still passes (`test-6-family.log` EXIT 0).
5. **ALREADY-FIXED evidence.** `src/core/DawProjectReadTracks.cpp:94-105` (the guard),
   `:139-140` and `:232-234` (both call sites), against the writer's contract at
   `src/core/DawProjectWrite.cpp:137-143`; the guard arrived in `8542a3192d` / `65531d8532`
   (cluster new-p14-89, report `docs/qwen-fixes-2026-10/cluster-new-p14-89.md`) and both are
   ancestors of HEAD.
6. **Registration and gates.** No new file, so `tests/fork-sources.txt` and
   `tests/upstream-modifications.txt` need no entry; the test file is already a fork source.
   `feature_check.py` printed RESULT: PASS with `complexity` and `file-length` at "no new item in
   your files" (`gate-1.log`, EXIT 0).
7. **Realtime, undo, commands.** No audio-path code, no command, no undo state: the diff is a test
   slot. Undo depth and the journal are untouched; `appliedBoundaryEndpointsStayInTheTickRange`
   (unchanged) still asserts a refused import leaves both alone.

## Other findings

Not fixed here; reported because they were seen while reading the same code, and each is a
question, not a verified defect.

- A note's `time` is relative to its clip, and neither the reader nor `timelineEndpointsFit`
  (`DawProjectSession.cpp:229-245`) checks `clip.time + note.time + note.duration`; only each
  element's own start plus duration is checked. Whether the engine sums those two in `tick_t` at
  play time was not traced in this session, so no claim is made.
- `DawProjectSession.cpp:337` casts `dawProjectTicksFromBeats(clipEntry.playStart)` straight to
  `tick_t` without the clamp the reader applies to the same value (`DawProjectReadShared.h:238-265`),
  so a model built programmatically rather than read from a document can truncate a `playStart`.
  Not reachable from a document through the reader; unverified for other callers of
  `applyDawProjectModel`.

ALREADY-FIXED

# Cluster new-p15-179-port: "Port: Extremely large time text overflows frame conversion"

Verdict: **ALREADY-FIXED** at this branch's base. Commit `4023fba21d`
("fix(gui): reject typed sample-editor times that overflow frame conversion
(cluster new-p10-350-port)") is an ancestor of HEAD
(`git merge-base --is-ancestor 4023fba21d HEAD` -> EXIT 0), and the base
already contains both the guard in `src/gui/SampleRangeFields.cpp` and the
existing regression in `tests/src/gui/SampleEditorDialogTest.cpp`. No product
code is changed for this unit.

## Round 6 send-back addressed

The round-5 proof named `tests/src/gui/SampleEditorDialogTest.cpp` as a
`test` artifact, but the branch had not changed that file yet, so the proof
did not show a test naming a file this branch added or changed. This round
adds the focused contract test `hugeTypedTimesAreRefusedWithoutChangingTheFrame`
(`tests/src/gui/SampleEditorDialogTest.cpp:491`) to that existing test file,
builds and runs it with the new `test` artifact in `logs/proof.json`, and
leaves the product files unchanged from the freshened base (`5fab30fd67`):
`git diff --name-only 5fab30fd67 -- src include plugins
tests/upstream-modifications.txt tests/src/core` is empty (`verify-1.log`).
The earlier round-5 restoration of `TempoMap.cpp`, `MusicalTime.cpp`,
`TempoMapTest.cpp`, `RecordingPassTest.cpp` and `upstream-modifications.txt`
to their base state remains in the branch history.

## Code evidence (current base tree)

- `src/gui/SampleRangeFields.cpp:68` (`checkedFrameOfSeconds`): computes
  `frames = seconds * std::max(1, context.sampleRate)` and, at `:73`, returns
  `false` unless the frames are finite, `>= 0.0` and strictly below
  `static_cast<double>(std::numeric_limits<qint64>::max())`; only then does
  `:77` call `std::llround(frames)`. An out-of-range typed time is refused
  instead of becoming a wrapped/negative frame count.
- `src/gui/SampleRangeFields.cpp:179` (`timeFrom`): parses the clock shape and
  returns `checkedFrameOfSeconds(seconds, context, frame)` at `:186`, so the
  time unit and any clock-shaped text pass through the guard.
- `src/gui/SampleRangeFields.cpp:251` (`frameFromText`): the samples branch
  uses `framesFrom` (bounded `toLongLong`), the bars branch uses `barsFrom`
  (bounded int32 tick grid), and `:263` and `:267` route style suffixes and
  `Unit::Time` through `timeFrom`.
- `src/gui/SampleRangeFields.cpp:331` and `:338`
  (`SampleFrameField::valueFromText` / `validate`): a refused parse returns
  the field's previous value / `QValidator::Intermediate`, so the real widget
  never applies a wrapped huge text as a range.
- Commit `4023fba21d` added this guard and its regression together; the commit
  is reachable from HEAD (`verify-1.log`).

## Existing and new regressions

- `tests/src/gui/SampleEditorDialogTest.cpp:454`
  (`hugeTypedTimesAreRejected`): rejects 40 nines and 400 nines, huge hours
  with one/two colons, and the exact `2^63` frame boundary just above; accepts
  the boundary just below, a large representable time
  (`999999999:00:00`), the largest bars|beats position, and a bars length;
  drives the real "Range start" field with 40 nines and verifies the range
  stays at 4410, then types `0:00.250` and verifies `Rate / 4`.
- `tests/src/gui/SampleEditorDialogTest.cpp:491`
  (`hugeTypedTimesAreRefusedWithoutChangingTheFrame`, added this round):
  fills `frame` with sentinel `1234567`; refuses
  `999999999999999999999:00:00`, 400 nines with the `" sec"` suffix, and
  `2562047788015216:00:00` at 1 frame/s, checking the sentinel survives every
  refusal; accepts the boundary below `2^63`
  (`2562047788015215:00:00` -> `9223372036854773760`); accepts `"0"` and
  replaces the sentinel with 0. Table:

  | Path | Input | Expected |
  |---|---|---|
  | exhaustion: huge clock hours | `999999999999999999999:00:00` | refused, sentinel unchanged |
  | exhaustion: 400-digit number + suffix | 400 x `'9'` + `" sec"` | refused, sentinel unchanged |
  | boundary just over `2^63` at 1 frame/s | `2562047788015216:00:00` | refused, sentinel unchanged |
  | boundary just below `2^63` at 1 frame/s | `2562047788015215:00:00` | accepted as `9223372036854773760` |
  | normal path | `"0"` | accepted as `0` |
- `tests/src/gui/SampleEditorDialogTest.cpp:419`
  (`textReadsAndTypesInEachUnit`) and `:515` (`clockShapesReadAsBefore`) keep
  the normal and sibling clock/bars/samples paths unchanged.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-179-port.r6/logs`.

| # | Command (worktree root unless noted) | EXIT | Observed |
|---|---|---|---|
| 1 | `git merge-base --is-ancestor 4023fba21d HEAD; echo EXIT=$?` | 0 | ancestor confirmed (`verify-1.log`) |
| 2 | `git show --stat --oneline 4023fba21d -- src/gui/SampleRangeFields.cpp tests/src/gui/SampleEditorDialogTest.cpp` | 0 | `SampleRangeFields.cpp` +31/-4, `SampleEditorDialogTest.cpp` +40 (`verify-1.log`) |
| 3 | `git diff --name-only 5fab30fd67 -- src include plugins tests/upstream-modifications.txt tests/src/core; echo EXIT=$?` | 0 | empty output: no product diff from the freshened base (`verify-1.log`) |
| 4 | `cmake --build build --target SampleEditorDialogTest -j4 > LOG/build-1.log 2>&1; echo EXIT=$?` | 0 | `[100%] Built target SampleEditorDialogTest` (`build-1.log`) |
| 5 | `cd build/tests && ctest -R "^SampleEditorDialogTest$" --output-on-failure -V > LOG/test-1.log 2>&1; echo EXIT=$?` | 0 | 1/1 passed, `Totals: 43 passed, 0 failed, 0 skipped` (`test-1.log`) |
| 6 | `cd build/tests && ./SampleEditorDialogTest hugeTypedTimesAreRefusedWithoutChangingTheFrame > LOG/test-2.log 2>&1; echo EXIT=$?` | 0 | `PASS : SampleEditorDialogTest::hugeTypedTimesAreRefusedWithoutChangingTheFrame()`, `Totals: 3 passed, 0 failed` (`test-2.log`) |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gate-feature-1.log 2>&1; echo EXIT=$?` | 0 | all 8 gate rows PASS, `RESULT: PASS` (`gate-feature-1.log`) |

Step 4b (reverse product patch) does not apply: this round has no product
change to reverse. The new contract test and the existing regression both ran
green against the unchanged base product code.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES
   with it (exit codes).** No product change exists on this branch: the diff
   against the freshened base `5fab30fd67` for `src/`, `include/`, `plugins/`,
   `tests/src/core/` and `tests/upstream-modifications.txt` is empty
   (`verify-1.log`). The guard and its original regression arrived at the base
   in ancestor commit `4023fba21d`; the existing slot
   `SampleEditorDialogTest::hugeTypedTimesAreRejected` and the new sentinel
   contract slot both pass on that unchanged base (`test-1.log` EXIT 0,
   `test-2.log` EXIT 0). There is nothing to revert for step 4b.
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   The new slot (`SampleEditorDialogTest.cpp:491`) uses fixed strings and
   fixed contexts (`ctx{Rate, 0}`, `perSecond{1, 0}`) with a fixed sentinel
   `1234567`, no sleeps, timers or threads. Existing slot
   `hugeTypedTimesAreRejected` likewise uses fixed contexts. The focused run
   reported `Totals: 3 passed, 0 failed, 0 skipped` (`test-2.log`), and the
   full binary reported `43 passed, 0 failed, 0 skipped` (`test-1.log`) under
   `QT_QPA_PLATFORM=offscreen`.
3. **The fix is at the cause and complete: every caller and sibling of what
   you changed was checked and stays consistent.** Nothing is changed in the
   product code this round. At the base, `checkedFrameOfSeconds` is the single
   guard used by `timeFrom` (`SampleRangeFields.cpp:186`), which is the only
   time/clock path into `frameFromText` (`:263`, `:267`); the samples sibling
   uses `toLongLong` (`:126`) and the bars sibling is bounded by the int32 tick
   parser, as pinned by the existing slot's largest-bar and `1.5 bars`
   assertions (`SampleEditorDialogTest.cpp:476-480`). Both callers of
   `frameFromText` (`valueFromText` `:331` and `validate` `:338`) refuse the
   parse and preserve the previous/acceptable value.
4. **No collateral damage: old projects and saved data still load as before,
   and any limit or check you added does not hit other callers that
   legitimately exceed it.** No product, save/load or list file is changed on
   this branch. The existing guard only refuses non-finite, negative or
   `>= 2^63` frame counts; the existing slot asserts the boundary just below
   `2^63`, a large representable time (`999999999:00:00`), the largest bars
   position and a normal typed clock still work
   (`SampleEditorDialogTest.cpp:467-486`), while the new slot confirms a
   refused input leaves the caller's frame untouched and `"0"` still parses.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
   or the intended contract that shows it.** `src/gui/SampleRangeFields.cpp:68`
   `checkedFrameOfSeconds` rejects out-of-range frames before `std::llround`
   at `:73-77`; `timeFrom` calls it at `:186`; `frameFromText` routes time
   text there at `:263` and `:267`; the real widget refuses the parse at
   `SampleRangeFields.cpp:331` / `:338`. The base ancestor is proved by
   `git merge-base --is-ancestor 4023fba21d HEAD` EXIT 0, by the commit stat
   in `verify-1.log`, and by the passing regressions in `test-1.log` and
   `test-2.log`.

## Other findings

- None in the changed paths. The branch's only net change for this unit is
  the added contract test slot in `tests/src/gui/SampleEditorDialogTest.cpp`
  and this report; the prior-round `TempoMap`/`MusicalTime` edits remain
  restored to their base state.

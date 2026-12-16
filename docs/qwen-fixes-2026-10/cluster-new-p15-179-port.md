ALREADY-FIXED

# Cluster new-p15-179-port: "Port: Extremely large time text overflows frame conversion"

Verdict: **ALREADY-FIXED** at this branch's base. Commit `4023fba21d`
("fix(gui): reject typed sample-editor times that overflow frame conversion
(cluster new-p10-350-port)") is an ancestor of HEAD
(`git merge-base --is-ancestor 4023fba21d HEAD` -> EXIT 0), and the base
already contains both the guard in `src/gui/SampleRangeFields.cpp` and the
regression in `tests/src/gui/SampleEditorDialogTest.cpp`. This round carries
no product change for the unit: the earlier `TempoMap.cpp`, `MusicalTime.cpp`,
`TempoMapTest.cpp`, `RecordingPassTest.cpp` and `upstream-modifications.txt`
edits were restored to their `9fca05a254` state.

## Code evidence (base commit `9fca05a254`)

- `src/gui/SampleRangeFields.cpp:66` (`checkedFrameOfSeconds`): computes
  `frames = seconds * std::max(1, context.sampleRate)` and, at `:71`, returns
  `false` unless the frames are finite, `>= 0.0` and strictly below
  `static_cast<double>(std::numeric_limits<qint64>::max())`; only then does
  `:75` call `std::llround(frames)`. An out-of-range typed time is refused
  instead of becoming a wrapped/negative frame count.
- `src/gui/SampleRangeFields.cpp:184` (`timeFrom`): returns
  `checkedFrameOfSeconds(seconds, context, frame)` after parsing the clock
  shape, so the time unit and any clock-shaped text pass through the guard.
- `src/gui/SampleRangeFields.cpp:249` (`frameFromText`): the samples branch
  uses `framesFrom` (bounded `toLongLong`), the bars branch uses `barsFrom`
  (bounded int32 tick grid), `:261` and `:265` route style suffixes and
  `Unit::Time` through `timeFrom`.
- `src/gui/SampleRangeFields.cpp:310` and `:317`
  (`SampleFrameField::valueFromText` / `validate`): a refused parse returns
  the field's previous value / `QValidator::Intermediate`, so the real widget
  never applies a wrapped huge text as a range.
- Commit `4023fba21d` added this guard and its regression together; the commit
  is reachable from `9fca05a254` and from HEAD.

## Existing regressions

- `tests/src/gui/SampleEditorDialogTest.cpp:344`
  (`hugeTypedTimesAreRejected`): rejects 40 nines and 400 nines, huge hours
  with one/two colons, and the exact `2^63` frame boundary just above; accepts
  the boundary just below, a large representable time
  (`999999999:00:00`), the largest bars|beats position, and a bars length;
  drives the real "Range start" field with 40 nines and verifies the range
  stays at 4410, then types `0:00.250` and verifies `Rate / 4`.
- `tests/src/gui/SampleEditorDialogTest.cpp:309`
  (`textReadsAndTypesInEachUnit`) and the clock-shape slot
  (`clockShapesReadAsBefore`) keep the normal and sibling clock/bars/samples
  paths unchanged.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-179-port.r5/logs`.

| # | Command (worktree root unless noted) | EXIT | Observed |
|---|---|---|---|
| 1 | `git merge-base --is-ancestor 4023fba21d HEAD; echo EXIT=$?` | 0 | ancestor confirmed (`verify-1.log`) |
| 2 | `git restore --source=9fca05a254 -- src/core/TempoMap.cpp src/core/MusicalTime.cpp tests/src/core/TempoMapTest.cpp tests/src/core/RecordingPassTest.cpp tests/upstream-modifications.txt` | 0 | restored to base state |
| 3 | `git diff --name-only 9fca05a254 -- src include plugins tests/upstream-modifications.txt tests/src/core` | 0 | empty output: no branch product diff (`verify-1.log`) |
| 4 | `cmake --build build --target SampleEditorDialogTest -j4 > LOG/build-1.log 2>&1; echo EXIT=$?` | 0 | `[100%] Built target SampleEditorDialogTest` (`build-1.log`) |
| 5 | `cd build/tests && ctest -R "^SampleEditorDialogTest$" --output-on-failure -V > LOG/test-1.log 2>&1; echo EXIT=$?` | 0 | 1/1 passed, `Totals: 32 passed, 0 failed, 0 skipped`; includes `PASS : SampleEditorDialogTest::hugeTypedTimesAreRejected()` and `PASS : SampleEditorDialogTest::clockShapesReadAsBefore()` (`test-1.log`) |
| 6 | `git commit -m "chore(new-p15-179-port): restore base files and record ALREADY-FIXED verdict"` | 0 | commit `bc6f77b8f1` on `bugs/qwen-new-p15-179-port-port` |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gate-feature-1.log 2>&1; echo EXIT=$?` | 0 | all 8 gate rows PASS, `RESULT: PASS` (`gate-feature-1.log`) |
| 8 | `git diff --name-only 9fca05a254..HEAD -- src include plugins tests/upstream-modifications.txt tests/src/core; echo EXIT=$?` | 0 | empty output: committed branch has no product diff; only this report differs (`verify-2.log`) |

Step 4b (reverse product patch) does not apply: this round has no product
change to reverse. The focused test above was run on the restored base state.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES
   with it (exit codes).** No product change exists on this branch: the diff
   against base `9fca05a254` for `src/`, `include/`, `plugins/`,
   `tests/src/core/` and `tests/upstream-modifications.txt` is empty
   (`verify-1.log`). The guard and its regression both arrived at the base in
   ancestor commit `4023fba21d`; the existing slot
   `SampleEditorDialogTest::hugeTypedTimesAreRejected` passes on that
   unchanged base (`test-1.log`, ctest EXIT 0). There is nothing to revert
   for step 4b.
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   `hugeTypedTimesAreRejected` uses fixed strings and fixed contexts
   (`ctx{Rate, 0}`, `perSecond{1, 0}`) at a fixed 120 BPM song-less engine,
   with no sleeps, timers or threads. The focused test binary ran under
   `QT_QPA_PLATFORM=offscreen` and reported 32 passed, 0 skipped in one run
   (`test-1.log`).
3. **The fix is at the cause and complete: every caller and sibling of what
   you changed was checked and stays consistent.** Nothing is changed in this
   round. At the base, `checkedFrameOfSeconds` is the single guard used by
   `timeFrom` (`SampleRangeFields.cpp:184`), which is the only time/clock path
   into `frameFromText` (`:261`, `:265`); the samples sibling uses
   `toLongLong` (`:124`) and the bars sibling is bounded by the int32 tick
   parser, as pinned by the existing slot's largest-bar and `1.5 bars`
   assertions (`SampleEditorDialogTest.cpp:366-371`). Both callers of
   `frameFromText` (`valueFromText` `:310` and `validate` `:317`) refuse the
   parse and preserve the previous/acceptable value.
4. **No collateral damage: old projects and saved data still load as before,
   and any limit or check you added does not hit other callers that
   legitimately exceed it.** No product, test, save/load or list file is
   changed on this branch (only this report). The existing guard only
   refuses non-finite, negative or `>= 2^63` frame counts; the slot asserts
   the largest representable frame boundary just below `2^63`, a large
   representable time (`999999999:00:00`), the largest bars position, and a
   normal typed clock still work (`SampleEditorDialogTest.cpp:355-371`).
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
   or the intended contract that shows it.** `src/gui/SampleRangeFields.cpp:66`
   `checkedFrameOfSeconds` rejects out-of-range frames before `std::llround`
   at `:71-75`; `timeFrom` calls it at `:184`; `frameFromText` routes time
   text there at `:261` and `:265`; the real widget refuses the parse at
   `SampleRangeFields.cpp:310` / `:317`. The base ancestor is proved by
   `git merge-base --is-ancestor 4023fba21d HEAD` EXIT 0 and by the passing
   regression `SampleEditorDialogTest::hugeTypedTimesAreRejected`
   (`test-1.log`).

## Other findings

- None in the changed paths. The prior-round `TempoMap`/`MusicalTime` edits
  were restored to `9fca05a254` per the diagnostic checkpoint, so the branch
  net diff is this report only.

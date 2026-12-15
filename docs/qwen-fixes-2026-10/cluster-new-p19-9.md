FIXED

# Cluster new-p19-9: infinite filter bounds are accepted and silently clamped

## Verdict: REAL

The finding's `src/core/ControlCommandsNoteShape.cpp:240-247` has moved; the defect is in
`readBound()`, `src/core/ControlCommandsNoteShape.cpp:268-283`.

Before the fix, the whole-number test at `:278` was

```cpp
if (v != std::floor(v)) { return false; }
```

`std::floor(+infinity) == +infinity` and `std::floor(-infinity) == -infinity`, so the test was
**false** for an infinite bound and the value fell through to `std::clamp` at `:279`, which turned
`+inf` into `std::numeric_limits<T>::max()` and `-inf` into `lowest()`. The filter was then accepted,
reported as success, and `action: remove` removed every note. That is the bug the finding describes,
one line further down the file than the historical line numbers.

Why the handler is the only check: the `filter` argument is declared `objectProperty()`
(`:607` for `select_where`, `:621` for `transform_where`; `ControlVocabulary.cpp:103-106` is a bare
`{"type":"object"}`), so the registry's schema
validation (`ControlRegistry.cpp:255`) never looks inside it. `readBound` is the sole reader of the
bounds and its sole caller is `readRanges` (`:286`, called at `:371` from `filterFrom`, `:368`).

Reachability, measured this session with a throwaway Qt probe
(`logs/scratch-qjson/probe.cpp`, deleted afterwards):

```
constructed: isDouble=1 toDouble=inf finite=0 floor_eq=1
parse 1e999: error=7 (illegal number)
```

So the wire path cannot carry an infinity - Qt's JSON parser refuses the literal - and the reachable
surface is an in-process caller handing a `QJsonValue` to `ControlRegistry::invoke`, which is the
same surface every test and the GUI use. That is a validation hole against the documented contract
("filter bounds are whole numbers", `:373`) and the same class of defect the codebase already refuses
elsewhere: `ControlCommandsDeviceParams.cpp:306-318` refuses a non-finite `amount` rather than
clamping it. It is not the wire-only attack the finding's "when" implies; it is an accepted value
that must be refused.

## The fix

`src/core/ControlCommandsNoteShape.cpp:280` - one guard, at the cause, before the integrality check
and before `std::clamp`:

```cpp
if (!std::isfinite(v) || v != std::floor(v)) { return false; }
```

The two comment lines at `:272-273` record why. Finite values keep the old, intended behaviour
(an out-of-range whole number is still held to the type's endpoint); NaN was already refused by the
old test and stays refused; `null`, a string, or a fraction is refused as before.

## Regression test

`tests/src/core/NoteShapeValidationTest.cpp:292-337`,
`NoteShapeValidationTest::aNonFiniteFilterBoundIsRefusedNotClamped`. It drives the commands, not a
helper, and uses no timing, no sleeps and no threads:

- (a) the outward side of every range (`key_min` -inf, `key_max` +inf, `velocity_min`/`_max`,
  `position_min`/`_max`, `length_min`/`_max`) is refused with `InvalidArgs` and no note is removed.
  Before the fix each one was clamped to the endpoint and matched all three notes.
- (b) `note.select_where` reads the same filter through `filterFrom`, so it refuses `key_max: +inf`
  too and leaves every note unselected.
- (c) negative control: `key_max: 1e300` - finite - is still clamped and accepted, and removes all
  three notes. The refusal is on non-finite values only, not on a large but finite one.
- (d) NaN stays refused.

Determinism: the values are injected as `QJsonValue` constants
(`std::numeric_limits<double>::infinity()` / `quiet_NaN()`), the clip is rebuilt by `freshClip()` per
case, and nothing waits on a clock, a thread or a device.

Test matrix:

| Path | What it covers | Where |
| --- | --- | --- |
| normal | a finite in-range bound still filters (`key_max 61`) | existing cases in the same file, green in `test-7` |
| normal, at the limit | a finite bound beyond the type still clamps to the endpoint | new test (c) |
| failure | +inf / -inf on all four ranges, both sides, refused, notes intact | new test (a) |
| failure | `select_where` refuses the same filter, selection untouched | new test (b) |
| failure | NaN stays refused | new test (d) |
| exhaustion / reconfiguration | N/A: filter parsing is pure and per-call, no pool, no reload state | - |
| audio thread | N/A: the handler runs on the UI thread via `runOnUiThread` (`ControlRegistry.cpp:274`); the fix adds no allocation, lock, wait or log | - |
| platform | `std::isfinite` from `<cmath>` (C++11, MSVC and gcc alike); no Qt-6-only API added; the test uses `QVector`/`QPair`/`QJsonValue`, all Qt 5 and Qt 6 | - |

## Commands and exit codes (all logs in `.../runs/new-p19-9.r1/logs/`)

| Step | Command | EXIT |
| --- | --- | --- |
| build (test added) | `cmake --build build --target zene NoteShapeValidationTest -j4` > `build-1.log` | 0 |
| **RED** | `cd build/tests && ctest -R NoteShapeValidationTest --output-on-failure` > `test-1.log` | **8** (1 failed of 1) |
| build (fix) | `cmake --build build --target zene NoteShapeValidationTest -j4` > `build-2.log` | 0 |
| **GREEN** | `cd build/tests && ctest -R NoteShapeValidationTest --output-on-failure` > `test-2.log` | **0** (100% passed) |
| build (family, wrong goal name `ControlCommandsSnapshot`) | `cmake --build build --target NoteTransformTest NoteEditingCommandsTest NoteEditRangeTest NoteNoOpEditUndoStepTest ControlCommandsSnapshot -j4` > `build-3.log` | 2 (no rule for that goal; the four real targets built) |
| build (family, retried) | `cmake --build build --target NoteTransformTest NoteEditingCommandsTest NoteEditRangeTest NoteNoOpEditUndoStepTest -j4` > `build-4.log` | 0 |
| family, before its binaries existed | `cd build/tests && ctest -R '^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteNoOpEditUndoStepTest\|NoteTransformTest\|NoteEditRangeTest\|ControlCommandsSnapshot)$' --output-on-failure` > `test-3.log` | 8 (4 "Not Run") |
| family | same `ctest` > `test-4.log` | 0 (6/6) |
| 4b, reverse the product change | `git diff -- src/core/ControlCommandsNoteShape.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b build without the fix | `cmake --build build --target zene NoteShapeValidationTest -j4` > `build-5.log` | 0 (`BUILD_EXIT=0`) |
| **4b RED** | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > `test-5.log` | **8** (0% passed) |
| 4b restore the fix | `git apply .../logs/fix.patch` | 0 |
| 4b build with the fix | `cmake --build build --target zene NoteShapeValidationTest -j4` > `build-6.log` | 0 (`BUILD_EXIT=0`) |
| **4b GREEN** | `cd build/tests && ctest -R '^NoteShapeValidationTest$' --output-on-failure` > `test-6.log` | **0** (100% passed) |
| family again | same six-test `ctest` > `test-7.log` | 0 (6/6) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `gates-1.log` | 0 (`RESULT: PASS`) |
| gates, re-run with this report in the tree | same command > `gates-2.log` | 0 (`RESULT: PASS`, 8/8 PASS) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p19-9` > `submit-2.log` | 0 (`RESULT: PASS - submit`) |

The RED failure, verbatim from `test-1.log` and `test-5.log`:

```
FAIL!  : NoteShapeValidationTest::aNonFiniteFilterBoundIsRefusedNotClamped() 'transform(filter, "remove") == ControlErrorKind::InvalidArgs' returned FALSE. (key_min: a non-finite bound is refused, not clamped)
```

## Callers and siblings checked

- `readBound` -> `readRanges` (`:286`) -> `filterFrom` (`:368`) -> `select_where` (`:480`) and
  `transform_where` (`:554`). Both commands are in the test, and both refuse before
  `checkpointNoteEdit` (`:571`), so a refused filter takes no undo step and changes nothing.
- The other JSON whole-number readers were checked for the same non-finite hole:
  `readAmount` (`:529-543`) already refuses it (the range comparisons reject +/-inf, the floor test
  rejects NaN); `ControlCommandsNoteStep.cpp:110,254` reject it through their `range.first`/`range.second`
  comparisons; `ControlCommandsNoteEdit.cpp:131` uses schema-bounded `minimum`/`maximum`.
- No header changed, so no extra target needed rebuilding beyond `zene` and the test binaries.
- Both touched files are already registered: `tests/fork-sources.txt:1878`
  (`src/core/ControlCommandsNoteShape.cpp`) and `:2989` (`tests/src/core/NoteShapeValidationTest.cpp`).
  No list file needed an edit; the registration gate passes.

## Collateral damage

- Nothing on the save/load path is touched: `readBound` runs only inside a control-command handler,
  so no project file, journal or persisted data changes shape.
- A limit was not tightened for anyone else: finite values, including finite values beyond the
  target type's range, behave exactly as before (test (c)).
- No control command, description, schema or snapshot changed, so the
  `ControlCommandsSnapshot` canary is unmoved - it passes in `test-4.log`/`test-7.log`.
- No allocation, lock, wait or log was added anywhere; the audio thread is not on this path.

## Self-check

- **Regression test fails with the product change reverted and passes with it.**
  Reverted: `test-5.log`, EXIT 8, `FAIL! NoteShapeValidationTest::aNonFiniteFilterBoundIsRefusedNotClamped()`.
  Restored: `test-6.log`, EXIT 0, "100% tests passed out of 1". The reverse and re-apply commands and
  their EXIT codes (0 and 0) are in the table above.
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  It injects `std::numeric_limits<double>::infinity()` and `quiet_NaN()` as `QJsonValue` constants and
  drives `note.transform_where` / `note.select_where` synchronously through `ControlRegistry::invoke`;
  `freshClip()` rebuilds the clip in each case. No clock, sleep, timer, thread, file or device is used.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause is the integrality test in `readBound` (`src/core/ControlCommandsNoteShape.cpp:280`); it is
  the single reader of all eight bounds, and its only consumers are `readRanges`/`filterFrom`, shared by
  `select_where` and `transform_where` - both in the test. The sibling readers listed above either
  already refuse non-finite values or are bounded by their schema; none was left inconsistent.
- **No collateral damage.**
  Only command handlers call the changed function, so saved projects and old data load exactly as
  before. Finite out-of-range bounds are still clamped (new test (c)), so no legitimate caller that
  exceeds a type's range is newly rejected. Everything outside the non-finite case is unchanged.
- **Verdict evidence (not ALREADY-FIXED / FALSE-POSITIVE).** The verdict is REAL, shown above by the
  pre-fix code at `src/core/ControlCommandsNoteShape.cpp:278-279` and the failing run in `test-1.log`.
- **Final confirmation after the last commit at the time of writing:** `feature_check.py` EXIT 0 with
  8/8 PASS (`gates-3.log`), `submit_check.py` EXIT 0 with `RESULT: PASS - submit` (`submit-3.log`), and
  `git status --short` empty (`status-3.log`).

## Other findings

- `ControlSchema.cpp:52` types an `"integer"` argument with `std::floor(v) == v`, which is true for
  +/-infinity, so an infinite number passes the schema's integer check. Any handler that reads such a
  parameter with `toInt()` would see 0. Not fixed here: outside this finding's file and not the
  reported defect.
- The finding's line numbers (240-247) point at `restoreTiming`; the defect is `readBound`
  (`:268-283`). Patrol line drift, not a separate bug.

FALSE-POSITIVE

# Cluster new-p22-79 - "subscene creation accepts fractional track indices and truncates them"

Finding: `src/core/ControlCommandsSessionSubScenes.cpp:69` (still line 69). Claim: `tracks` is an untyped
`arrayProperty()` and `value.toInt(-1)` truncates `1.5` to `1`, so `session.subscene_create {scene:0, tracks:[1.5]}`
creates a sub-scene on column 1. Reported confidence: `medium`. Branch `bugs/qwen-new-p22-79`, base `005dcb217`.

## Why it is not real

1. **`QJsonValue::toInt()` does not truncate a fraction - it returns its default.** Qt 6 documents exactly this
   (`qjsonvalue.html`, `QJsonValue::toInt`: "If type() is not Double or the value is not a whole number, the defaultValue
   will be returned"), read with the Qt documentation tools. Qt 5.15 implements the same rule:
   `https://code.qt.io/cgit/qt/qtbase.git/plain/src/corelib/serialization/qjsonvalue.cpp?h=5.15` returns
   `dbl == dblInt ? dblInt : defaultValue`. Both supported Qt lines behave this way.
2. **Measured on the Qt this tree links** (6.12.0, `pkg-config --modversion Qt6Core`). A probe parsed the exact wire
   document `{"tracks":[1.5, 1.0, 2, 1e30, -0.5, "2", true]}` and called `toInt(-1)` on every element (`probe-2.log`):
   `[1.5] isDouble=1 toDouble=1.5 toInt(-1)=-1`, `[1e+30] ... -1`, `[-0.5] ... -1`, `[1] ... 1`, `[2] ... 2`,
   `["2"] ... -1`, `[true] ... -1`. A fractional value never becomes a column integer.
3. **The handler already refuses that default.** `columnsOf` (`src/core/ControlCommandsSessionSubScenes.cpp:64-79`):
   `const int track = value.toInt(-1);` (`:69`), then `if (track < 0 || track >= model.trackCount())` (`:70`) answers
   `InvalidArgs` ("column %1 is outside the grid's %2 tracks", `:72`). `1.5` arrives as `-1` and is refused before
   `SubScene::normalised` (`:78`); `createSubScene` calls `columnsOf` at `:89` and returns that error at `:90`, before it
   reads the sub-scene limit (`:91-94`) or records an undo step (`:99-103`).
4. **Not "already fixed" either.** The file has a single commit, `2ecec758f8` (the 0.5.0 L02 feature that added
   sub-scenes), so `:69` is exactly the code the finding quoted and nothing was changed afterwards to close it. The
   mechanism described never existed on this branch.
5. **The untyped schema is not the defect the finding says it is.** `tracks` is declared `arrayProperty()`
   (`ControlCommandsSessionSubScenes.cpp:190`), which is only `{"type":"array"}` (`src/core/ControlVocabulary.cpp:98-101`);
   `items` would be validated if declared (`src/core/ControlSchema.cpp:114-127`). It cannot bound the columns, because
   the bound is the live grid height (`model.trackCount()`), which a static command schema does not know; the handler is
   the only place that can check it, and `:70` does. No schema change was made: it would move the command snapshot for
   no behavioural gain and rule 5 of the brief forbids that.

## Test matrix (procedure step 3)

| path | behaviour checked | covered by |
| --- | --- | --- |
| normal | `tracks:[0,2]` creates the sub-scene on columns 0 and 2, sorted, each once | `makingRenamingAndDeletingAreOneStepEach` (existing) |
| normal, JSON number type | `tracks:[1.0]` is column 1 (JSON's only spelling of a whole number) | `aFractionalColumnIsRefusedNotTruncated` (new, `:171-176`) |
| failure | `1.5`, `-0.5`, `1e30`, `"1"` are `InvalidArgs`, no sub-scene is written, undo depth is unchanged | new test, `:162-169` |
| failure, empty list / outside grid | `tracks:[]`, `tracks:[7]`, `scene:9` refused | existing `makingRenamingAndDeletingAreOneStepEach` |
| exhaustion | the sub-scene count limit (`SubScene::MaxCount`, `ControlCommandsSessionSubScenes.cpp:91-94`) refuses the 11th | existing `clearingTheProjectSectionsEmptiesTheModelRows` seeds `SubScene::MaxCount` |
| reconfiguration | a grid shrunk under an existing sub-scene reports those columns as `skipped`, does not invent columns | `skippedColumns` (`:141-149`), existing launch test |
| audio thread | `session.subscene_create` is a control-thread command; the branch change is a test file only, so no audio-path code changed and nothing new allocates, locks, waits or logs | diff is `tests/src/core/SessionSubSceneTest.cpp` (+25) |
| platforms | the behaviour is Qt's documented contract on Qt 5.15 and Qt 6; the test uses Qt 5-compatible API (`QJsonArray`, `QCOMPARE`) | step 1, list item 1 |

No prerequisite was missing: `SessionSubSceneTest` already exists, is registered in `tests/CMakeLists.txt:1101`,
`tests/all-sources.txt:3343` and `tests/upstream-modifications.txt:5557`, so no registration list changed.

## Test added (a pin, not a regression test - there is no product change)

`tests/src/core/SessionSubSceneTest.cpp:158-177` `aFractionalColumnIsRefusedNotTruncated()` (+25 lines, the only changed
file):

- drives the command end to end through `ControlRegistry::instance()->invoke` with `tracks:[1.5]`, `[-0.5]`, `[1e30]` and
  `["1"]`; each must answer `ControlErrorKind::InvalidArgs` (`:166-167`);
- the sub-scene count and `control.undo_depth` are the same before and after the refusals (`:168-169`), so a refused
  create writes nothing;
- `tracks:[1.0]` is accepted and reports `tracks == [1]` (`:171-174`), so the check does not reject JSON's whole-number
  spelling; the case deletes the sub-scene it made and restores the count (`:175-176`);
- deterministic: no clock, sleep, thread or file; the inputs are literal JSON values and the assertions are on the
  command reply and the model's list.

## Proof the pin is not vacuous (the FALSE-POSITIVE analogue of step 4b)

The finding's mechanism was substituted for one build: line 69 became
`const int track = value.isDouble() ? static_cast<int>(value.toDouble()) : -1;` (a truncating conversion). The object was
rebuilt (`mutation-build-1.log`: `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsSessionSubScenes.cpp.o`)
and the test failed as it must:

```
FAIL!  : SessionSubSceneTest::aFractionalColumnIsRefusedNotTruncated() Compared values are not the same
   Actual   (refused(column))              : 0
   Expected (ControlErrorKind::InvalidArgs): 3
   Loc: [../../tests/src/core/SessionSubSceneTest.cpp(166)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted
```

(`mutation-test-1.log`, EXIT 1: `1.5` was truncated to column 1 and the create succeeded.) The file was restored with
`git checkout -- src/core/ControlCommandsSessionSubScenes.cpp` (EXIT 0) and its sha256 is unchanged from before the probe
(`7adf2095f25f2f35eac77b395627a25933158457f1011d8da62d6380c812e186`). Rebuilt and rerun: the case passes and the whole
`SessionSubScene` family is green (`test-3.log`: `100% tests passed out of 2`, EXIT 0).

## Callers and siblings checked

- The only caller of `columnsOf` is `createSubScene` (`:83-84`), the handler of `session.subscene_create`.
- GUI caller: `SessionGridView::selection()` builds `tracks` from `std::vector<int>` columns
  (`src/gui/SessionGridSelect.cpp:59-73`), appended as integers, so the menu action at
  `src/gui/SessionGridMenus.cpp:282` cannot send a fraction.
- Siblings in the same file - `subscene_rename`, `subscene_delete`, `subscene_launch` - take `subscene`, `name`, `mode`
  and `quantisation`, all declared with `integerProperty` / `stringProperty` / `enumProperty` (`:186-203`), so the
  registry's type check already refuses a fraction before the handler. The same holds for `session.set_grid`, whose
  `tracks`/`scenes` are integer counts.
- Project files do not carry columns through a JSON conversion at all: `SubScene::restoreState` reads an XML attribute
  through `QString::toInt(&ok)` and checks `ok` (pinned by `aNonNumericSubSceneRowIsRefusedNotSceneZero`).

## Commands run

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-79.r1/logs`.

| step | command | EXIT | log / result |
| --- | --- | --- | --- |
| probe build (first try) | `g++ -std=c++20 -fPIC $(pkg-config --cflags Qt6Core) logs/probe/probe.cpp -o logs/probe/probe $(pkg-config --libs Qt6Core)` | 1 | probe-build-1.log: my probe missed `#include <QJsonObject>` |
| probe build | same command, source fixed | 0 | probe-build-2.log |
| probe run | `./logs/probe/probe` | 0 | probe-2.log: the `toInt(-1)` table above |
| build (test only) | `cmake --build build --target SessionSubSceneTest -j4` | 0 | build-1.log |
| ctest family | `cd build/tests && ctest -R 'SessionSubScene' --output-on-failure` | 8 | test-1.log: `SessionSubSceneTest Passed`; `SessionSubSceneGridTest` `Not Run` because its binary was not built in this tree yet |
| new case alone | `cd build/tests && ./SessionSubSceneTest aFractionalColumnIsRefusedNotTruncated -v1` | 0 | test-2-newfunction.log: `PASS : SessionSubSceneTest::aFractionalColumnIsRefusedNotTruncated()` |
| mutation build | `cmake --build build --target SessionSubSceneTest -j4` (line 69 replaced by a truncating cast) | 0 | mutation-build-1.log |
| mutation run | `cd build/tests && ./SessionSubSceneTest aFractionalColumnIsRefusedNotTruncated` | 1 | mutation-test-1.log: `FAIL!`, excerpt above |
| restore | `git checkout -- src/core/ControlCommandsSessionSubScenes.cpp` | 0 | `git status --porcelain` then shows only `M tests/src/core/SessionSubSceneTest.cpp`; sha256 back to `7adf2095...` |
| rebuild (restored) | `cmake --build build --target SessionSubSceneTest SessionSubSceneGridTest -j4` | 0 | build-2.log |
| ctest family | `cd build/tests && ctest -R 'SessionSubScene' --output-on-failure` | 0 | test-3.log: `100% tests passed out of 2` |
| wider session regex | `cd build/tests && ctest -R 'SessionCommandArgs\|SessionTransitions\|SessionSubScene\|SessionGrid\|SessionLaunch' --output-on-failure` | 8 | test-4.log: `SessionSubSceneTest` passed; five binaries `Not Run` (not built in this tree); `ControlSessionTransitions` failed its audible-output checks - environmental, see Other findings |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-feature-check-1.log: the table below |
| gates (report added) | same command, after the report was written | 0 | gate-feature-check-2.log: identical table, `2 changed files`, `RESULT: PASS` |
| pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-79` | 0 | submit-check-1.log: `RESULT: PASS - submit`, five `PASS` rows and five ASK items (answered in Self-check) |

## Gates

`feature_check.py` (EXIT 0, `gate-feature-check-1.log`):

```
feature-check kads-new-p22-79 (base 005dcb217, 1 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

`tests/src/core/SessionSubSceneTest.cpp` is 477 lines after the change (under the 500-line limit) and the new slot's CCN is
2 (one `for`), so both ratchets stay green without touching a baseline.

## Self-check

**Q: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
There is no product change to revert: the verdict is FALSE-POSITIVE, the branch's product code is unmodified
(`git diff` touches only `tests/src/core/SessionSubSceneTest.cpp`, and the product file's sha256 is
`7adf2095f25f2f35eac77b395627a25933158457f1011d8da62d6380c812e186` before and after my work). The pin passes on that code
(EXIT 0, `test-2-newfunction.log`) and fails against the truncating conversion the finding describes (EXIT 1,
`mutation-test-1.log`: `Actual 0`, `Expected 3`, `SessionSubSceneTest.cpp(166)`), then passes again after the file was
restored and rebuilt (EXIT 0, `test-3.log`). The pin therefore detects exactly the defect the finding claims.

**Q: The test is deterministic: no wall-clock timing, sleeps or races.**
It uses literal JSON values, `ControlRegistry::invoke` and the model's own list; no clock, no sleep, no thread, no file.
The only state it reads around the refusals (`subScenes().size()`, `control.undo_depth`) cannot change between two
commands in one thread.

**Q: The fix is at the cause and complete: every caller and sibling checked and consistent.**
There is no fix (the check at `:70` already refuses the value `toInt(-1)` returns). Section "Callers and siblings checked"
lists the single caller, the GUI caller and the sibling commands; none of them can carry a fraction into a column, and no
schema change was needed (section "Why it is not real", item 5).

**Q: No collateral damage.**
No product code changed, so no project, save format, command schema or reply changed; the command snapshot is untouched.
The pin adds one case to an existing test binary and does not alter another case (`SessionSubScene` 2/2 passed, EXIT 0).

**Q: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
`src/core/ControlCommandsSessionSubScenes.cpp:69` (`toInt(-1)`) together with `:70-74` (the `< 0`/`>= trackCount()`
refusal); Qt 6 `qjsonvalue.html` `QJsonValue::toInt` ("If type() is not Double or the value is not a whole number, the
defaultValue will be returned") and the Qt 5.15 implementation of the same rule; the measured `toInt(-1) == -1` for
`1.5` on the linked Qt 6.12.0 (`probe-2.log`); and the end-to-end pin passing on the unmodified branch.

## Other findings

- `ControlSessionTransitions` (`test-4.log`) failed the two audible-output checks ("the launched MIDI cell sounds",
  "the landed clip sounds in the arrangement"). Cause by evidence: this targeted build has no instrument plug-in module -
  `build/plugins/TripleOscillator/` holds only CMake files, no `.so` - so the fixture's TripleOscillator cannot sound.
  The same failure is recorded as environmental in `docs/qwen-fixes-2026-10/cluster-new-p10-62.md:69`. My change is a
  test source file that this binary does not compile, so it cannot reach that test. I did not re-run it on the base
  commit, so treat the missing module as the likely cause, not a measured one.
- Five binaries in the wider `Session*` regex (`SessionGridViewTest`, `SessionGridRecordTest`, `SessionTransitionsTest`,
  `SessionCommandArgsTest`, and the launch test) have no executable in this tree and were `Not Run`; I did not build them,
  so they are not claimed as passing.
- `QJsonValue::toInt()` returning its default for a fraction is the same contract that
  `ControlCommandsSessionFollow.cpp:128-149` (`intField`) hardens for Follow Action fields; that helper is file-local, so
  the next command group that reads an integer out of an untyped array still has to check `floor()` itself. Not changed
  here (no defect in the reported command, and it would add product code to a false-positive report).

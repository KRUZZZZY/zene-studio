FALSE-POSITIVE

new-p22-41: FALSE-POSITIVE

The finding says `note.pitch_curve_set` accepts `{"tick": true, "semitones": false}` and writes tick 1 / 0 semitones, because `QJsonValue::toDouble()` converts booleans to `1.0`/`0.0`. On this branch the two reads pass a sentinel default (`toDouble(-1.0)` and `toDouble(1e9)`), and `QJsonValue::toDouble(default)` answers *its default* for any type that is not `Double` — booleans, strings, null, a non-object element, a missing key. Both fields therefore land outside the accepted range, and `readCurve` refuses the point before anything is written. The reported write does not happen, through any caller.

## Evidence

- The code at the reported line is [ControlCommandsNoteCurves.cpp:87-89](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlCommandsNoteCurves.cpp:87): `const QJsonObject point = value.toObject();` then `const double at = point.value("tick").toDouble(-1.0);` and `const double semitones = point.value("semitones").toDouble(1e9);`. The defaults are out of range by construction: `-1.0 < 0.0`.
- The range check that consumes them is at [ControlCommandsNoteCurves.cpp:92-98](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlCommandsNoteCurves.cpp:92): `at < 0.0 || at > (relative ? 1.0 : MaxSongLength) || std::abs(semitones) > MaxDetuning` (`MaxDetuning = 60`, `include/Note.h:99`). A boolean tick arrives as `-1.0` (refused by `at < 0.0`), a boolean `semitones` as `1e9` (refused by `|1e9| > 60`). Nothing is converted to `1.0`/`0.0` on the way.
- The Qt contract says so explicitly. `QJsonValue::toDouble(double defaultValue = 0)`: "Converts the value to a double and returns it. If type() is not Double, the defaultValue will be returned." (official Qt 6.12 documentation, `qjsonvalue.html`, read through the Qt documentation tool this session). The conversion the finding describes (`true` → `1.0`) exists only through `QVariant::toDouble`, which this code does not use: measured on this box's Qt 6.12.0, `QJsonValue(true).toDouble(-1.0)` is `-1`, `toDouble()` is `0`, and only `toVariant().toDouble()` is `1` (log `qt-todouble-check-1.log`).
- The schema does not pre-empt the handler, so the handler is what decides: `points` is declared `arrayProperty()` at [ControlCommandsNoteCurves.cpp:203](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlCommandsNoteCurves.cpp:203), which is `{"type":"array"}` ([ControlVocabulary.cpp:98-101](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlVocabulary.cpp:98)), and `checkType` accepts any array ([ControlSchema.cpp:56](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlSchema.cpp:56)). An array of booleans reaches `readCurve`, and `readCurve` refuses it.
- Measured in the app this session, through `ControlRegistry::invoke` (temporary probe, source patch kept as `probe-test.patch`, output in `test-probe-1.log`): every non-numeric point below was refused with `InvalidArgs` (`kind=3`), the note kept no curve (`curve=0`) and no journal checkpoint was taken (`undo=0`):

  | `points` element | result |
  | --- | --- |
  | `{"tick": true, "semitones": false}` (the finding's input) | `ok=0 kind=3 curve=0 undo=0` |
  | `{"tick": true, "semitones": 0}` | `ok=0 kind=3 curve=0 undo=0` |
  | `{"tick": 0, "semitones": false}` | `ok=0 kind=3 curve=0 undo=0` |
  | `{"tick": "12", "semitones": 1}` | `ok=0 kind=3 curve=0 undo=0` |
  | `{"tick": 0, "semitones": "1"}` | `ok=0 kind=3 curve=0 undo=0` |
  | `null`, `true` (element of the wrong shape) | `ok=0 kind=3 curve=0 undo=0` |

  The refusal message is the one from `readCurve` (`a point needs tick 0..1919808 … |semitones| <= 60`), so the refusal came from the code at `:90-98`, not from the schema.
- History rules out ALREADY-FIXED: `git blame -L 86,90` attributes lines 88-89 to `b46eb050f0` (2026-10-03), the commit that created the file, and `git log -S 'toDouble(1e9)'` lists that commit alone. The branch never had the no-default read the finding describes, so the reported defect never existed here.
- Sibling checked: `note.expression_stream_set` reads its curve points the same way, with the same sentinels, at [ControlCommandsNoteExpression.cpp:211-212](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlCommandsNoteExpression.cpp:211). Its scalar `pitch`/`pressure`/`timbre` arguments are `integerProperty(...)` ([ControlCommandsNoteExpression.cpp:120-123](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-41/src/core/ControlCommandsNoteExpression.cpp:120)), so the schema rejects non-numbers there. No sibling of `readCurve` converts a boolean to a number.

## Why no product change

The reported input is already refused, so there is no behaviour to fix. The finding's suggested change (`isDouble()` before the conversion) would alter nothing a caller can observe except the wording of the error for these inputs; making it would be a hardening of unreachable behaviour, not a fix, and would break the rule that only the buggy behaviour changes. I did not make it. The guard test below is the durable pin: it drives the exact inputs the finding names and would fail if the sentinels were ever dropped (mutation proof).

## What is committed

- `tests/src/core/NoteCurvesAcrossTest.cpp`: new case `aNonNumericCurvePointIsRefused`. Existing file, already registered in `tests/CMakeLists.txt` and listed in `tests/fork-sources.txt`; no product file, no new file, no control command.
- This report.

## Commands and results

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-41.r1/logs`

| Step | Command | Result |
| --- | --- | --- |
| Qt semantics, standalone | `g++ -std=c++17 -fPIC t.cpp -o t $(pkg-config --cflags --libs Qt6Core) && QT_QPA_PLATFORM=offscreen ./t > ../qt-todouble-check-1.log; echo EXIT=$?` | EXIT=0; `toDouble(-1)=-1` for `true`/`false`/`"5"`/`null`, `toVariant().toDouble=1` |
| Probe run (unchanged product code, temporary case) | `cmake --build build --target NoteCurvesAcrossTest -j4 > $L/build-probe-1.log 2>&1; echo EXIT=$?` then `cd build/tests && ctest -R NoteCurvesAcrossTest -V > $L/test-probe-1.log 2>&1; echo EXIT=$?` | build EXIT=0, test EXIT=0 (1/1); `PROBE` lines above |
| Probe removed | `git checkout -- tests/src/core/NoteCurvesAcrossTest.cpp` | EXIT=0, `git status --short` empty |
| Rebuild the area's tests | `cmake --build build --target NoteCurvesAcrossTest UndoHonestyTest -j4 > $L/build-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Guard added (test only) | `cmake --build build --target NoteCurvesAcrossTest -j4 > $L/build-2-guard.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Guard, unchanged product code (GREEN) | `cd build/tests && ctest -R "NoteCurvesAcrossTest\|UndoHonestyTest" --output-on-failure > $L/test-1-green-guard.log 2>&1; echo EXIT=$?` | EXIT=0, 2/2 passed |
| Guard case alone (GREEN) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteCurvesAcrossTest aNonNumericCurvePointIsRefused > $L/run-guard-1-green.log 2>&1; echo EXIT=$?` | EXIT=0; `PASS : NoteCurvesAcrossTest::aNonNumericCurvePointIsRefused()`, `Totals: 3 passed, 0 failed, 0 skipped` |
| Mutation: the finding's premise (`toDouble()` without a default) | `cp src/core/ControlCommandsNoteCurves.cpp $L/ControlCommandsNoteCurves.orig.cpp && sed -i 's/\.toDouble(-1\.0)/.toDouble()/; s/\.toDouble(1e9)/.toDouble()/' src/core/ControlCommandsNoteCurves.cpp && git diff -- src/core/ControlCommandsNoteCurves.cpp > $L/mutation-no-default.patch` | EXIT=0; saved as `mutation-no-default.patch` |
| Mutation build | `cmake --build build --target NoteCurvesAcrossTest -j4 > $L/build-3-mutation.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Guard against the premise (RED) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteCurvesAcrossTest aNonNumericCurvePointIsRefused > $L/run-guard-2-mutation-red.log 2>&1; echo EXIT=$?` | EXIT=1; `FAIL! : ...aNonNumericCurvePointIsRefused() '!set.ok' returned FALSE. (accepted a non-numeric point: [{"semitones":false,"tick":true}])` at `NoteCurvesAcrossTest.cpp(335)` |
| Mutation reverted | `git checkout -- src/core/ControlCommandsNoteCurves.cpp` | EXIT=0; `git diff -- src/core/ControlCommandsNoteCurves.cpp` empty, `git status --short` shows only the test file |
| Rebuild after revert | `cmake --build build --target NoteCurvesAcrossTest -j4 > $L/build-4-restored.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Family after revert (GREEN) | `cd build/tests && ctest -R "NoteCurvesAcrossTest\|UndoHonestyTest" --output-on-failure > $L/test-2-green-restored.log 2>&1; echo EXIT=$?` | EXIT=0, 2/2 passed |
| Guard case alone after revert (GREEN) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteCurvesAcrossTest aNonNumericCurvePointIsRefused > $L/run-guard-3-green-restored.log 2>&1; echo EXIT=$?` | EXIT=0; `PASS`, `Totals: 3 passed, 0 failed` |
| Gates (test only) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; echo EXIT=$?` | EXIT=0; all eight rows PASS, `RESULT: PASS` |
| Gates (test + this report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-2-with-report.log 2>&1; echo EXIT=$?` | EXIT=0; all eight rows PASS, `RESULT: PASS` |

Procedure step 4b (revert the product fix, rebuild, watch the test fail) does not apply: there is no product fix. The mutation above is its equivalent — it introduces the finding's premise into the product and the guard fails, then the revert makes it pass again.

## Self-check

- *The regression test FAILS with your product change reverted and PASSES with it.* There is no product change. On the unchanged product code the guard passes (`run-guard-1-green.log`, EXIT=0; `test-1-green-guard.log`, EXIT=0). With the finding's premise introduced — `toDouble()` without the sentinel defaults — it fails (`run-guard-2-mutation-red.log`, EXIT=1, FAIL at `NoteCurvesAcrossTest.cpp:335`). With the product file restored byte-identical to HEAD (`git diff` empty) it passes again (`run-guard-3-green-restored.log`, EXIT=0; `test-2-green-restored.log`, EXIT=0).
- *The test is deterministic.* No timing, sleeps, threads, files or wall clock. It builds a clip and one note in memory, calls `note.pitch_curve_set` through `ControlRegistry::invoke` with nine fixed JSON values, and compares the reply kind, the note's detuning state, `ProjectJournal::undoDepth()` and the `control.transactions` count. No injected time or seam is needed.
- *The fix is at the cause and complete.* Not applicable: no fix. The cause of the refusal is the pair of sentinel defaults at `ControlCommandsNoteCurves.cpp:88-89` plus the range check at `:92-98`. `readCurve` (defined at `:78`) has exactly one caller, `setCurve` (defined at `:147`, the call at `:157`), and the sibling reader `note.expression_stream_set` (`ControlCommandsNoteExpression.cpp:211-212`) was checked and uses the same pattern; its scalar arguments are schema-typed `integerProperty`. The GUI path (`NoteEditorMenus.cpp:325`) builds numeric points only.
- *No collateral damage.* No product code changed, no limit or check added. Valid points, fractional ticks, `relative` points and the 256-point cap are untouched; the existing cases (`aNoteCarriesItsOwnPitchCurve`, `aRelativeShapeFitsEveryNoteInOneStep`, `aNonFiniteCurvePointIsRefused`) still pass in the same binary, and `UndoHonestyTest` (which drives `note.pitch_curve_set` for its before-state) passes too.
- *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.* `src/core/ControlCommandsNoteCurves.cpp:88-89` read both fields with a sentinel default; the check at `:92-98` refuses the resulting `-1.0`/`1e9`; Qt's documented contract for `QJsonValue::toDouble(default)` returns the default for a non-Double; measured in-app: every non-numeric point returns `InvalidArgs` with no write and no undo step.
- *Realtime, undo and commands.* No product code changed. The test runs on the control thread; nothing was added to an audio-path function. No command was added or changed, so `ControlCommandsSnapshot` and the reversibility table are untouched, and undo behaviour is unchanged (the guard asserts the refused calls add no journal checkpoint).
- *Registration.* No new file. The changed test file is the existing `tests/src/core/NoteCurvesAcrossTest.cpp`, already in `tests/CMakeLists.txt` and `tests/fork-sources.txt`; no inherited product file was modified, so `tests/upstream-modifications.txt` is unchanged. The gates (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) all PASS.

## Other findings

None worth a separate report. Note for the record: `clip.gain_envelope_set`'s `readPoint` (`src/core/ControlCommandsClipEnvelope.cpp:99-125`) refuses a non-numeric field with a dedicated `isDouble()` check and a specific message; the note-curve reader relies on sentinel defaults instead. Both refuse the same inputs; only the message differs.

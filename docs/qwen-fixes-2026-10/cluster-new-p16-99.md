FIXED

# Cluster new-p16-99: an LCD float's update() cast values it cannot show

`update()` converted the model's float value to `int` for the fractional display, and
`LcdWidget::setValue(float)` converted it again, without checking finiteness or range: NaN, an
infinity or any value past 2^31 reached an undefined conversion and the field painted its result
(`-2147483648` on x86-64). Both now check first and paint the no-number text the rest of the
interface uses, and every showable value renders exactly as before.

## Verdict: REAL

- **The cast is unchecked.** `LcdFloatSpinBox::update()` computed the fractional display with
  `static_cast<int>(value)` and converted the rounded product to `int` without looking at the value
  (`src/gui/widgets/LcdFloatSpinBox.cpp:138-167`, pre-fix line 142 for the cast). The same value then
  went to `m_wholeDisplay.setValue(value)`, whose float overload cast it a second time
  (`src/gui/widgets/LcdWidget.cpp:118`, pre-fix `:92`).
- **A model can hold such a value.** `FloatModel` stores what `AutomatableModel::fittedValue()` returns,
  and that clamps with `std::clamp(value, m_minValue, m_maxValue)` (`src/core/AutomatableModel.cpp:637-650`).
  `std::clamp` passes NaN through (both comparisons with NaN are false), which the suite already records
  as a fact: "fittedValue() does not clamp NaN, so a malformed project or a NaN controller output can
  leave the numerator model holding NaN" (`tests/src/core/TapTempoTest.cpp:94-95`). A model whose range
  is wider than int (`LcdFloatSpinBox` is `LMMS_EXPORT` and takes any model) reaches the second half of
  the range the same way.
- **It is reached in the product path, not just in theory.** With the product fix reverted and only the
  test in place, the field painted `-2147483648` for a NaN model - the result of x86-64's
  `cvttss2si` on NaN, i.e. exactly the undefined conversion (`test-2-red.log`, `test-6-mutant-red.log`).
- **The safe fallback already exists in this UI.** The unset value of an LCD number is the text `---`
  (`src/gui/instrument/InstrumentMidiIOView.cpp:66,111`,
  `src/gui/modals/ControllerConnectionDialog.cpp:149,155`); the fix uses the same text.

## Fix (at the cause)

- `src/gui/widgets/LcdWidget.cpp:103-109` **`canShowAsInteger()`** is the one definition of "an int cast
  of this float is defined": finite and `|value| < 2^31`. Declared at `include/LcdWidget.h:55`.
- `src/gui/widgets/LcdWidget.cpp:111-116` **`setValueUnavailable()`** paints the no-number text
  (`:50`); declared at `include/LcdWidget.h:58`.
- `src/gui/widgets/LcdWidget.cpp:118-142` **`setValue(float)`** asks `canShowAsInteger()` before its cast
  and paints `---` when the answer is no. The int entry point (`:83-101`) and the `(-1, 0)` "-0" branch
  are untouched, so every showable value renders exactly as before.
- `src/gui/widgets/LcdFloatSpinBox.cpp:138-167` **`update()`** validates the model's value and the
  fraction's digit count before its own casts; on failure both halves call `setValueUnavailable()` and
  the function returns. The scale is now `static_cast<int>(fastPow10f(digits))` for a checked `digits`,
  so the `10^digits` float-to-int conversion that `fastPow10f()` returns into an `int` can no longer run
  past 9 digits either (a field built with more fraction digits shows `---`, where before its scale was
  itself undefined).
- `include/LcdWidget.h:60-66`: `displayTextForTest()` is the `LMMS_TESTING`-only seam the regression
  reads (committed first as `ff7284a3bc`, so the revert in 4b removes only the fix); it is compiled out
  of a build without tests and changes no behaviour.

## Test matrix

| Path | Test | Result |
| --- | --- | --- |
| Normal path: whole + fraction | `lcdFloatShowsWholeAndFractionalParts` (12.375 -> "12"/"375"; -0.5 -> "-0"/"500") | pass before and after (the contract is unchanged) |
| Failure: non-finite | `lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues` (NaN, +/-inf) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Failure: past the int range | same test (1e10, -1e10, 2^31) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Failure at the field's own float entry point | `lcdFieldRefusesToCastAFloatItCannotShow` (NaN, +/-inf, +/-1e12; 2.5 -> "2", -3.5 -> "-3", int 42 -> "42") | RED `EXIT=8` -> GREEN `EXIT=0` |
| Reconfiguration: model replaced after NaN | `lcdFloatFollowsAModelThatChanges` (NaN model -> "---", then a 3.75 model -> "3"/"750", model not written back) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Exhaustion / other LCD users | `LcdSpinBox` (int), `MixerChannelView`'s channel number, `MicrotunerScaleFileTest`, `AccessibilityWalkTest`, `MixerModesTest`, `SfzPlayerTest`, `MainWindowTest` | 6/6 pass (`test-4-family.log`) |
| Audio thread | no audio-path file touched; `update()` is a GUI slot reached from model signals | not applicable |
| Platform/build | Qt 6 offscreen, `zene` + six GUI test targets rebuilt from the changed header | `EXIT=0` (`build-3-green.log`) |
| Real GUI entry point | Microtuner window opened over the control socket, `window.screenshot` (the only product host of `LcdFloatSpinBox`: `src/gui/MicrotunerConfig.cpp:178`) | `EXIT=0`, `microtuner-base-note-freq.png` shows "BASE NOTE FREQ" = 440.000 |

## Commands and EXIT codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-99.r1/logs`)

| # | Command (from the worktree unless noted) | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target KnobKeyboardTest -j4` (baseline, before any edit) | 0 | `build-1-baseline.log` |
| 2 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (baseline) | 0 | `test-1-baseline.log` (1/1 passed) |
| 3 | `cmake --build build --target KnobKeyboardTest -j4` (test + seam, **no fix**) | 0 | `build-2-red.log` |
| 4 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**RED**) | **8** | `test-2-red.log`: `the whole field shows '-2147483648' for nan Hz`, `Totals: 40 passed, 3 failed` |
| 5 | `git add include/LcdWidget.h && git commit` (the seam only, `ff7284a3bc`) | 0 | `commit-1-seam.log` |
| 6 | `cmake --build build --target zene KnobKeyboardTest MicrotunerScaleFileTest AccessibilityWalkTest MixerModesTest SfzPlayerTest MainWindowTest -j4` (GREEN) | 0 | `build-3-green.log` |
| 7 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**GREEN**) | 0 | `test-3-green.log` |
| 8 | `cd build/tests && ctest -R '^(KnobKeyboardTest\|MicrotunerScaleFileTest\|AccessibilityWalkTest\|MixerModesTest\|SfzPlayerTest\|MainWindowTest)$' --output-on-failure` | 0 (6/6) | `test-4-family.log` |
| 9 | `cd build/tests && ./KnobKeyboardTest lcdFloatShowsWholeAndFractionalParts lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues lcdFieldRefusesToCastAFloatItCannotShow lcdFloatFollowsAModelThatChanges` | 0 | `test-5-green-named.log` (6 passed, 0 failed) |
| 10 | `git diff -- src/gui/widgets/LcdFloatSpinBox.cpp src/gui/widgets/LcdWidget.cpp include/LcdWidget.h > .../logs/fix.patch` | 0 | `fix.patch` (107 lines) |
| 11 | `git apply -R .../logs/fix.patch` (revert the fix, keep the test and the seam) | 0 | tool output |
| 12 | `cmake --build build --target zene KnobKeyboardTest -j4` (mutant) | 0 | `build-4-mutant.log` |
| 13 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**RED again**) | **8** | `test-6-mutant-red.log`: the same three failures, `Totals: 40 passed, 3 failed` |
| 14 | `git apply .../logs/fix.patch` (restore) | 0 | tool output |
| 15 | `cmake --build build --target zene KnobKeyboardTest -j4` (restored) | 0 | `build-5-restored.log` |
| 16 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (**GREEN again**) | 0 | `test-7-restored-green.log` |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` (all 8 rows PASS) |
| 18 | `QT_QPA_PLATFORM=offscreen python3 <logs>/lcd-gui-evidence.py <worktree> build/zene <logs>/gui` (GUI harness: `window.toggle {editor: microtuner}` then `window.screenshot {window: active}`) | 0 | `gui-1-harness.log`; PNGs in `gui/` |
| 19 | `git add <the six paths above> && git commit` (this fix) | 0 | `commit-2-fix.log` (commit `6229d9cb09`) |
| 20 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the commit) | 0 | `gate-2-after-commit.log` (all 8 rows PASS) |
| 21 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-99` | 0 | `submit-1.log` and `submit-2-after-commit.log`: every row PASS, only the five ASK items (answered under Self-check) |

## Gates (row by row, from `gate-1.log`)

`fork-sources` 0, `all-sources-reproduce` 0, `no-upstream-regression` 0, `check-namespace` 0,
`no-tautology` 0, `doc-figures` 0, `complexity` no new item in my files, `file-length` no new item in my
files, `RESULT: PASS`, unpiped `EXIT=0`.

## Registration

- `tests/upstream-modifications.txt` (three new lines, file ends with a newline): `include/LcdWidget.h`,
  `src/gui/widgets/LcdWidget.cpp`, `src/gui/widgets/LcdFloatSpinBox.cpp`, each with this cluster's reason.
  All three are inherited files that already had ledger entries; the gate matches on the path.
- No new product file, so `tests/fork-sources.txt` is unchanged. `tests/src/gui/KnobKeyboardTest.cpp` is
  an existing test file and `tests/**` is allowed by gate 6.
- The header changed, so every target that includes it was rebuilt: `zene` plus the six GUI test
  binaries in row 6, and the tests in rows 7-9 and 16 run against those objects.

## Files committed

- `include/LcdWidget.h`
- `src/gui/widgets/LcdWidget.cpp`
- `src/gui/widgets/LcdFloatSpinBox.cpp`
- `tests/src/gui/KnobKeyboardTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p16-99.md` (this report)

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Row 11
  reverted the fix (`EXIT=0`), row 12 rebuilt (`EXIT=0`), row 13 ran the same ctest command and it exited
  **8** with `lcdFloatShowsNoNumberInsteadOfCastingUnrepresentableValues`,
  `lcdFieldRefusesToCastAFloatItCannotShow` and `lcdFloatFollowsAModelThatChanges` failing on
  `'-2147483648'` (`test-6-mutant-red.log`); row 14 re-applied (`EXIT=0`), row 15 rebuilt (`EXIT=0`) and
  row 16 exited **0**. Before the fix ever existed the same test also failed (row 4, `EXIT=8`) while the
  baseline suite passed (row 2, `EXIT=0`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the model itself:
  each case calls `FloatModel::setValue()` with an exact float (NaN, +/-inf, 1e10, 2^31, 12.375, -0.5)
  and reads the painted text through `displayTextForTest()`. There is no timer, no `QTest::qWait`, no
  event-loop wait, no file or network input; `initTestCase()` already initialises the engine for the
  suite. The fields are found by their digit counts, not by child order.
- **The fix is at the cause and complete.** The cast happened twice: in `update()`
  (`LcdFloatSpinBox.cpp:142` pre-fix) and in `LcdWidget::setValue(float)` (`:92` pre-fix). Both are
  guarded by the same predicate, so the value cannot reach an undefined cast on either path. Callers and
  siblings checked: `setValue(float)`'s only product caller is `LcdFloatSpinBox::update()`
  (`:163`); the other `LcdWidget` users pass ints (`LcdSpinBox`, `MixerChannelView.cpp:117`), and
  `LcdWidget::setValue(int)` is untouched. `LcdFloatSpinBox`'s only product host is
  `MicrotunerConfig.cpp:178`; its other uses are tests. The accessible value text
  (`AccessibleWidgets.cpp:305-309`) reads the model, not the painted text, so it is not a second
  consumer of this cast (see Other findings). The scale conversion `10^digits`, the other float-to-int
  conversion in `update()`, is bounded with it.
- **No collateral damage.** The diff is display-only: no serialization, model, undo, command or
  audio-path change, so old projects load and render exactly as before. Every value whose int cast is
  defined renders the same text as before - the "-0" whole part for a negative fraction is kept
  explicitly (`lcdFloatShowsWholeAndFractionalParts`) and the whole `KnobKeyboardTest` binary (43 cases, 40 of them older than this change)
  plus the five neighbouring GUI binaries pass (`test-4-family.log`). The only newly rejected input is a
  value whose cast was undefined (NaN, +/-inf, |value| >= 2^31) and a field constructed with more than
  9 fraction digits, whose scale `fastPow10f()` could not return into an int at all.
- **Not ALREADY-FIXED / FALSE-POSITIVE.** The verdict is FIXED, and rows 4 and 13 show the defect
  reproduced on the unmodified product code (`-2147483648` painted for NaN).

## Other findings

- `lcdText()` (`src/gui/AccessibleWidgets.cpp:305-309`) reports the model's value as
  `QString::number(value, 'f', digits)`, so a NaN model still reads "nan" to a screen reader while the
  field now paints `---`. Not changed here: it is a different display path from the int cast this
  finding names, and changing it would alter what assistive technology hears beyond the bug.

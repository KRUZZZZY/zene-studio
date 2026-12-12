FALSE-POSITIVE

new-p10-130: FALSE-POSITIVE

Finding: "Keyboard fader edits bypass undo checkpoints" - the new key handlers in
`src/gui/widgets/Fader.cpp` (historically line 596) and
`src/gui/widgets/FloatModelEditorBase.cpp` (historically line 400) call model edits
directly without creating a journal checkpoint, unlike the mouse fader path, so a
focused fader/knob edited with Up/Home/End changes value without a corresponding
undo step.

## Evidence that it is not a bug

Every keyboard edit in both handlers ends in `AutomatableModel::setValue()`, and
`setValue()` creates the journal checkpoint itself before changing the value:

- `src/core/AutomatableModel.cpp:495-525` - `AutomatableModel::setValue(const float,
  const bool isAutomated, const bool journal)`. At `:507`: `if (journal) {
  addJournalCheckPoint(); }`, reached for every non-automated write when `journal`
  is true (the default, `include/AutomatableModel.h:315`). The early return at
  `:498` fires only when the fitted value is unchanged, in which case there is no
  edit to undo. `git blame` shows the checkpoint call and its guard are inherited
  LMMS code (the `journal` parameter from commit `ad8cb6c122`), not a recent addition:
  the keyboard handlers were never bypassing anything.
- `src/core/JournallingObject.cpp:71-78` - `addJournalCheckPoint()` forwards to
  `Engine::projectJournal()->addJournalCheckPoint(this)` when journalling;
  `src/core/ProjectJournal.cpp:260-279` captures the pre-change state and pushes one
  undo step. Engine journalling is switched on at startup (`src/core/Engine.cpp:89`).
- The mouse paths are not the missing piece Luna took them for - they need the
  explicit checkpoint *because* they suppress journalling for the rest of the
  gesture: `src/gui/widgets/Fader.cpp:227-228` and
  `src/gui/widgets/FloatModelEditorBase.cpp:228-229` call `addJournalCheckPoint()`
  then `saveJournallingState(false)`, so the many `setValue()` calls of a drag add
  no further steps; `restoreJournallingState()` on release
  (`src/gui/widgets/Fader.cpp:291`, `src/gui/widgets/FloatModelEditorBase.cpp:280`)
  re-enables it. A keyboard press is a single atomic edit, so `setValue()`'s own
  checkpoint is its one step. Adding an explicit checkpoint plus a
  journalling-state boundary around each keypress (the finding's suggested fix)
  would only duplicate what `setValue()` already does, and adding a checkpoint
  *without* the suppression would record two steps per keypress.

The keyboard paths themselves, all ending in `setValue()` (`journal=true`):

- `src/gui/widgets/Fader.cpp:603-622` - Up/Down go to `adjust()` →
  `adjustByDecibelDelta()` → `adjustModelByDBDelta()` → `model()->setValue(...)`
  (`:351`, `:361`, `:368`); PageUp/PageDown the same with Shift; Home/End go to
  `a11y::applyKeyStep()` (`src/gui/AccessibleWidgets.cpp:334-348`), which calls
  `model->setValue(...)` at `:340-345`.
- `src/gui/widgets/FloatModelEditorBase.cpp:423-440` - Up/Right/Down/Left/PageUp/
  PageDown go to `nudge()` → `model()->incValue(inc)` (`:419`) →
  `AutomatableModel::incValue` (`include/AutomatableModel.h:317-320`) →
  `setValue()`; Home/End call `model()->setValue(min/max)` directly (`:434-435`).
- Siblings checked, same funnel: `LcdSpinBox` / `LcdFloatSpinBox` keyboard steps go
  through `a11y::spinKey()` → `applyKeyStep()` (`src/gui/AccessibleWidgets.cpp:350-355`);
  `ComboBox::keyPressEvent` calls `applyKeyStep()` (`src/gui/widgets/ComboBox.cpp:185`);
  the accessible increase/decrease actions call `applyKeyStep()` or
  `model->setValue()` (`src/gui/AccessibleWidgets.cpp:161-180`). `BarModelEditor`
  inherits `FloatModelEditorBase::keyPressEvent` (`include/BarModelEditor.h:36`)
  and does not override it. The double-click/dialog entry points
  (`Fader::adjustByDialog`, `FloatModelEditorBase::enterValue`) also end in
  `setValue()` and were not part of the finding.

## Regression test (characterization, added to the existing file for the area)

`tests/src/gui/KnobKeyboardTest.cpp`, two new slots that drive the real widgets
with `QTest::keyClick` and assert on `Engine::projectJournal()->undoDepth()` and
on undo restoring the value:

| Function | Path | Expected |
| --- | --- | --- |
| `keyboardEditsAreUndoableSteps` | Fader Up, End, Home, each from a cleared journal | exactly one undo step each; `undo()` restores the pre-edit value; End at the maximum adds no step |
| `knobKeyboardEditsAreUndoableSteps` | Knob Up, PageUp, Home, each from a cleared journal | exactly one undo step each; `undo()` restores the pre-edit value |

Deterministic: no timers, sleeps, threads or wall-clock values; values are read
back synchronously after each `keyClick`. The tests pass on the unmodified
product - that is the point for this verdict: the behaviour Luna reported missing
is already there, and the tests now pin it so a future refactor of `setValue()`
cannot silently remove it. No product code changed.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-130.r1/logs`.
`$L` below is that folder. Builds use `CCACHE_TEMPDIR=$TMPDIR/ccache-tmp`
(precedent cluster new-p14-108, same sandbox).

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build test (product unchanged) | `CCACHE_TEMPDIR=$TMPDIR/ccache-tmp cmake --build build --target KnobKeyboardTest -j4 > $L/build-1.log 2>&1` | 0 | build-1.log |
| Run the two new slots | `./KnobKeyboardTest keyboardEditsAreUndoableSteps knobKeyboardEditsAreUndoableSteps > $L/test-1-baseline.log 2>&1` (from `build/tests`) | 0 (both PASS) | test-1-baseline.log |
| Whole family | `ctest -R '^KnobKeyboardTest$' --output-on-failure > $L/test-2-family.log 2>&1` (from `build/tests`) | 0 | test-2-family.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-130 > $L/gates-1.log 2>&1` | 0 (RESULT: PASS) | gates-1.log |

The RED/GREEN reversal of procedure step 4b does not apply: there is no product
change to revert. The equivalent evidence is the baseline run above - the new
tests pass against the unfixed product because the product was never broken.

## Files committed

- `tests/src/gui/KnobKeyboardTest.cpp`: `#include "ProjectJournal.h"` and the two
  slots above. The file was already registered (`tests/CMakeLists.txt`,
  `tests/fork-sources.txt`); per the new-p14-108 precedent a test-only edit to a
  registered test file needs no new registration line.
- `docs/qwen-fixes-2026-10/cluster-new-p10-130.md`: this report.

## Self-check

Completion check run after the commit:
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-130 new-p10-130 > $L/submit-check-1.log 2>&1` → EXIT=0, RESULT: PASS, no FAIL. PASS: commits on the branch, working tree clean, report, tests added or changed, gates (feature_check.py). Its five ASK items are answered below (items 1-5; item 6 answers the report's GUI-harness ask, which the checker did not raise because no product code changed).

1. **Regression FAILS without the fix / PASSES with it.** Not applicable as stated -
   there is no fix, because the verdict is FALSE-POSITIVE. The equivalent proof:
   the two new slots pass on the unmodified product (EXIT 0, `test-1-baseline.log`),
   which is impossible if keyboard edits bypassed the journal. They would fail the
   moment `setValue()` stopped checkpointing, which is the regression they guard.
2. **Deterministic.** No timers, sleeps, threads or wall-clock values. `QTest::keyClick`
   delivers the key synchronously; the journal is cleared and read back immediately.
   Test file: `tests/src/gui/KnobKeyboardTest.cpp` (`keyboardEditsAreUndoableSteps`,
   `knobKeyboardEditsAreUndoableSteps`). No skip added anywhere.
3. **Fix at the cause, every caller and sibling checked.** No product change. Every
   keyboard path into a model value was traced to `AutomatableModel::setValue()`:
   Fader (`Fader.cpp:603-622`), FloatModelEditorBase/knobs/bars
   (`FloatModelEditorBase.cpp:423-440`), LCD spin boxes and ComboBox via
   `a11y::spinKey`/`applyKeyStep` (`AccessibleWidgets.cpp:334-355`,
   `ComboBox.cpp:185`), accessible value actions (`AccessibleWidgets.cpp:161-180`).
4. **No collateral damage.** Only a test file changed; no product code, no save/load,
   no limit and no behaviour outside the (non-)bug. Gates PASS (`gates-1.log`, EXIT 0):
   fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
   no-tautology, doc-figures, complexity, file-length.
5. **Verdict FALSE-POSITIVE, with code evidence.** `src/core/AutomatableModel.cpp:507`
   (`if (journal) { addJournalCheckPoint(); }` inside `setValue()`),
   `src/core/JournallingObject.cpp:71-78`, `src/core/ProjectJournal.cpp:260-279`;
   mouse contrast at `src/gui/widgets/Fader.cpp:227-228` and
   `src/gui/widgets/FloatModelEditorBase.cpp:228-229`. Empirically confirmed by
   `test-1-baseline.log` (EXIT 0 on the unmodified product).
6. **GUI screenshot/harness.** Not applicable: no product code under `src/gui`
   changed, so there is no changed entry point to drive or photograph. The widgets
   are driven by the two new test slots instead (`test-1-baseline.log`).
7. **Realtime/undo.** Nothing on the audio thread changed; no new undo steps were
   added anywhere (the tests prove the existing one-per-keypress behaviour).

## Other findings

- None.

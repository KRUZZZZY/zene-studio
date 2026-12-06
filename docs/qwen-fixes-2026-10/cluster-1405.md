FALSE-POSITIVE

# Cluster 1405: Keyboard edits bypass the undo checkpoint

## Verdict evidence

The finding claims arrow/Page/Home/End on a float control create no journal
checkpoint. They do, through the model they write, not through the widget:

- `src/gui/widgets/FloatModelEditorBase.cpp:428-435` — `keyPressEvent`:
  Up/Right/Down/Left/PageUp/PageDown call `nudge(...)`; Home calls
  `model()->setValue(model()->minValue())`, End `setValue(maxValue())`.
- `src/gui/widgets/FloatModelEditorBase.cpp:419` — `nudge()` ends in
  `model()->incValue(inc)`.
- `include/AutomatableModel.h:317-320` — `incValue()` is
  `setValue(publishedValue() + steps * m_step)`, and `:315` declares
  `setValue(const float value, const bool isAutomated = false, const bool journal = true)`.
- `src/core/AutomatableModel.cpp:495-520` — `setValue`: a write whose fitted
  value equals the current one returns early (no change, no step); otherwise,
  when not automated and `journal` is set, it calls `addJournalCheckPoint()`
  *before* writing the new value (line 507).
- `src/core/JournallingObject.cpp:71-78` — `addJournalCheckPoint()` checks the
  object (and the project journal) in while journalling.
- `include/ProjectJournal.h:208-221` documents the same contract: "AutomatableModel::setValue()
  pushes a checkpoint of its own on every non-automated write".

The mouse-drag pattern at `FloatModelEditorBase.cpp:228-229` (checkpoint +
`saveJournallingState(false)` on press, `restoreJournallingState()` at
`:280` on release) exists to coalesce the *many* writes of one drag into one
step. A single key press makes exactly one write, so the checkpoint
`setValue` already takes is the one honest step; wrapping it in the drag
pattern would add a spurious step for presses that cannot change the value
(at the maximum), which the current code correctly records as no step at all.

Siblings checked while auditing: `wheelEvent` (`FloatModelEditorBase.cpp:376`,
same `nudge`), `enterValue` (`:589`), `dropEvent` (`:205`) all write via the
same journalled `setValue`. The other keyboard-operable controls reach the
same default: `Fader::keyPressEvent` (`src/gui/widgets/Fader.cpp:603-622`) and
`ComboBox::keyPressEvent` (`src/gui/widgets/ComboBox.cpp:175-191`) via
`a11y::applyKeyStep`, `LcdSpinBox`/`LcdFloatSpinBox` via `a11y::spinKey`
(`src/gui/AccessibleWidgets.cpp:334-355`) — every path ends in
`AutomatableModel::setValue(value)` with the default `journal = true`. No
sibling bypass was found.

Regression guard added at `tests/src/gui/KnobKeyboardTest.cpp:486-537`
(`keyboardEditsAreUndoableOneStepEach`): drives a real focused `Knob` with
`QTest::keyClick` and asserts, per press family (Up, PageUp, Home, End),
value change plus exactly +1 `undoDepth`; that a no-change Up at the maximum
and a passed-on Space push no step; and that `undo()` walks the four edits
back one at a time (100 → 0 → 61 → 51 → 50) with `redo()`/`undo()` symmetric.

## Commands and exit codes (logs in the run log folder)

- Baseline (before the test): `cmake --build build --target KnobKeyboardTest -j4` EXIT=0
  (`build-1-baseline.log`); `ctest -R KnobKeyboardTest` EXIT=0 (`test-1-baseline.log`).
- With the new test, product untouched: build EXIT=0 (`build-2-test.log`);
  `ctest -R KnobKeyboardTest` EXIT=0 (`test-2-keyboard-undo.log`). This is the
  empirical proof the finding does not reproduce.
- Mutation proving the test detects the claimed bug: temporarily changed the
  three keyboard writes to `setValue(..., false, false)` (saved to
  `mutation-1405.patch`); build EXIT=0 (`build-3-mutation.log`);
  `ctest -R KnobKeyboardTest` EXIT=8, failing exactly at
  `KnobKeyboardTest.cpp:504` — `Actual (journal->undoDepth()): 1`,
  `Expected (depth + 1): 2` (`test-3-mutation-red.log:109-112`).
- `git apply -R .../mutation-1405.patch` EXIT=0 (product file clean again);
  rebuild EXIT=0 (`build-4-restored.log`); `ctest -R KnobKeyboardTest` EXIT=0
  (`test-4-restored-green.log`).
- Family: first `ctest -R Knob` EXIT=8 only because the
  `CarlaKnobCleanupTest` executable had not been built in this tree
  (`test-5-knob-family.log:40,47`); after building that target (EXIT=0,
  `build-5-carlaknob.log`), `ctest -R Knob` EXIT=0 (`test-6-knob-family.log`),
  all four Knob tests passing.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT=0, all eight rows PASS (`gates-1.log`).

## Test matrix

- Normal path: Up/PageUp/Home/End each change the value and add exactly one
  undo step; Undo/Redo retrace them in order.
- Failure path: a press that cannot change the value (Up at the maximum) and
  a key the knob does not take (Space, passed to the parent) add no step.
- Exhaustion: four undos return to the exact starting value and depth;
  redo/undo symmetry asserted afterwards.
- Reconfiguration: not applicable to this stateless path; the detached-model
  and passthrough behaviours are covered by the pre-existing slots in the
  same binary, which still pass.
- Audio thread: no product code changed; the test runs on the GUI thread and
  adds nothing anywhere near the render path.
- Platform: `QTest::keyClick` and `QScopeGuard` are already used throughout
  the tree (Qt 5.15+/6); no Qt-6-only API, no new file.

## Self-check

- Regression test fails with the product change reverted / passes restored:
  there is no product change to revert (FALSE-POSITIVE). Instead, the
  mutation above reproduced the exact claimed behaviour by suppressing the
  journal flag on precisely the paths the finding names: EXIT=8 at the
  depth assertion. Restored product: EXIT=0. The detecting test is committed
  (`tests/src/gui/KnobKeyboardTest.cpp:486`).
- Deterministic: synchronous `QTest::keyClick` on the focused widget and
  direct journal `undo()`/`redo()` calls; no sleeps, wall-clock timing or
  races. Journalling is explicitly enabled for the slot and restored by
  `QScopeGuard` (`:498-499`), so the slot does not depend on test order.
- At the cause, complete: the cause is absent. Every caller/sibling of the
  keyboard paths was walked (wheel, type-in dialog, drop, accessible
  `applyKeyStep`/`spinKey`, Fader/ComboBox/LCD key handlers); all funnel into
  the same journalled `setValue` default, and their existing slots
  (`aFaderAnswersTheSliderKeys`, `anLcdNumberAnswersTheSliderKeys`,
  `aComboBoxStepsLikeAList`) pass unchanged in the same binary.
- No collateral damage: no product, format or limit changed; old projects
  load and save exactly as before because nothing in the product moved. The
  only diff is the added test slot and its two includes.
- FALSE-POSITIVE evidence: `AutomatableModel.h:315,317-320`,
  `AutomatableModel.cpp:507`, `FloatModelEditorBase.cpp:419,428-435`, cited
  above, plus the passing empirical test.
- GUI request: the test drives the visible knob widget itself
  (`QTest::keyClick(&knob, ...)`, `KnobKeyboardTest.cpp:502-518`) and checks
  the resulting state (model value and `undoDepth` +1 per press, then
  `undo()`/`redo()` values), not a handler or registry call.

## Other findings

- `FloatModelEditorBase::toggleScale()` (`src/gui/widgets/FloatModelEditorBase.cpp:185-189`,
  context-menu path, not keyboard) changes the model's scale type with no
  journal checkpoint of its own. Observed while auditing siblings; outside
  this finding, not verified by a test here, and deliberately not changed.

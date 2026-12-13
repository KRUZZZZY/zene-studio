FALSE-POSITIVE

# Cluster 4546 - Wheel and arrow edits to readouts are not undoable

## Verdict evidence

The reported symptom is that `ReadoutField::step()` changes the model without a
journal checkpoint. That reading overlooks that the checkpoint is made inside
the model setter, by default:

- `src/gui/shell/TransportReadouts.cpp:214-234` - `wheelEvent` and
  `keyPressEvent` call `step(±1)`; `step()` is only
  `m_model->setValue(static_cast<float>(m_model->value() + delta))` with no
  explicit checkpoint of its own.
- `include/AutomatableModel.h:315` - `void setValue(const float value,
  const bool isAutomated = false, const bool journal = true)`, so that call
  journals by default.
- `src/core/AutomatableModel.cpp:495-507` - `setValue()` calls
  `addJournalCheckPoint()` (line 507) before `setValueInternal` (line 520),
  pushing the pre-change state; the `fittedValue(value) == m_value` early
  return at line 498 correctly skips a checkpoint when the step cannot move
  the value (at min/max).
- `src/core/JournallingObject.cpp:71-78` - `addJournalCheckPoint()` pushes
  whenever `isJournalling()`, which is true outside a drag; the drag path
  suppresses per-move journalling via `saveJournallingState(false)`
  (`TransportReadouts.cpp:192`, restored at `:210`), so wheel and arrow steps,
  which run outside that suppression, each journal exactly one step.
- The bound models are AutomatableModels: tempo at
  `TransportReadouts.cpp:463`, master volume at `:509`, transpose at `:510`,
  so all three go through the journalling `setValue()`.
- `src/gui/widgets/LcdSpinBox.cpp:160` is the established sibling: the wheel
  does `model()->setValue(model()->value() + direction * model()->step<int>())`
  with no explicit checkpoint, relying on the same implicit journalling.

Adding the explicit checkpoint the report suggests would double-push (two
identical undo steps per tick; the first Ctrl+Z would appear to do nothing).
`commitTyped()` at `TransportReadouts.cpp:276-277` already has that
double-checkpoint shape today - an existing quirk, left untouched here
because changing it is outside this finding.

## Regression test

`tests/src/gui/TransportTempoReadoutTest.cpp::wheelAndArrowStepsAreUndoable`:

- clears the journal via the test's existing `init()`
  (`Engine::projectJournal()->clearJournal()`, `TransportTempoReadoutTest.cpp:139`)
  and sets the tempo mid-range (128);
- sends one `+120` wheel event (`wheelUp`, the helper the file already uses)
  and one `QTest::keyClick` `Key_Up` to `readouts.tempo()`;
- asserts the tempo advances by one per step and `undoDepth()` advances by
  exactly one per step, then that two `ProjectJournal::undo()` calls restore
  128 - i.e. each discrete step is one honest undo step.

On the current code this passes. As the procedure's 4b proof required a
regression test that fails without the fix, and there is no product change to
revert for a false positive, the reported bug was reproduced by mutation:
`step()` was temporarily changed to `setValue(..., false, false)` (journalling
off), which is exactly the reported defect, and the test failed at the
undoDepth assertion; the mutation was then reverted
(`git diff --stat` shows only the test file changed).

## Commands run (EXIT codes)

| Step | Command | EXIT |
|---|---|---|
| Build test on current code | `cmake --build build --target TransportTempoReadoutTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| Test on current code | `ctest -R TransportTempoReadoutTest --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) | 0 |
| Build with mutation (`setValue(..., false, false)` in `step()`) | `cmake --build build --target TransportTempoReadoutTest -j4 > .../logs/build-2-mutant.log 2>&1` | 0 |
| Test with mutation | `ctest -R TransportTempoReadoutTest --output-on-failure > .../logs/test-2-mutant.log 2>&1` | 8 |
| Build restored | `cmake --build build --target TransportTempoReadoutTest -j4 > .../logs/build-3-green.log 2>&1` | 0 |
| Test restored | `ctest -R TransportTempoReadoutTest --output-on-failure > .../logs/test-3-green.log 2>&1` | 0 |
| Sibling build | `cmake --build build --target KnobKeyboardTest -j4 > .../logs/build-5-knob.log 2>&1` | 0 |
| Sibling test | `ctest -R KnobKeyboardTest --output-on-failure > .../logs/test-5-knob.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1` | 0 (RESULT: PASS, all 8 gates) |

The mutation-test failure, verbatim (`test-2-mutant.log`):

```
FAIL!  : TransportTempoReadoutTest::wheelAndArrowStepsAreUndoable() Compared values are not the same
   Actual   (Engine::projectJournal()->undoDepth()): 1
   Expected (depthBefore + 1)                      : 2
   Loc: [../../tests/src/gui/TransportTempoReadoutTest.cpp(235)]
Totals: 8 passed, 1 failed, 0 skipped, 0 blacklisted, 1300ms
```

Notes:

- The first sibling run (`test-4-sibling.log`, EXIT=8) was "executable not
  found" - `KnobKeyboardTest` had never been built in this tree; after
  building it (`build-5-knob.log`, EXIT=0) it passes (`test-5-knob.log`,
  EXIT=0). It is untouched by this change either way.
- No product file is changed in the commit: only
  `tests/src/gui/TransportTempoReadoutTest.cpp` (already registered in
  `tests/fork-sources.txt` and `tests/CMakeLists.txt`; not in
  `tests/upstream-modifications.txt`, and no product file was edited, so no
  registration entry is owed) and this report. No GUI entry point changed, so
  no screenshot/recording or harness run applies.
- No realtime, persistence, or saved-project impact: no `src/core/*`,
  `include/` or audio-path file is touched, and no control command is added.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES
  with it (exit codes).** There is no product change (FALSE-POSITIVE): the
  test passes on the current code (`test-1.log`, EXIT=0), and fails when the
  reported defect is introduced by mutation - `setValue(..., false, false)`
  in `ReadoutField::step()` (`test-2-mutant.log`, EXIT=8, undoDepth assertion
  at `TransportTempoReadoutTest.cpp:235`), then passes again restored
  (`test-3-green.log`, EXIT=0). The exact-`+1` assertion also fails the naive
  explicit-checkpoint fix, which would double-push.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It
  drives a synthetic `QWheelEvent` (`wheelUp` helper) and `QTest::keyClick`,
  reads `undoDepth()` and calls `undo()` synchronously on the GUI thread;
  the journal is cleared in `init()` and the tempo is set mid-range, so no
  timing, rendering or engine state is involved.
- **The fix is at the cause and complete: every caller and sibling of what
  you changed was checked.** No product code changed. Callers of `step()`
  (`wheelEvent` `:214`, `keyPressEvent` `:222`) and siblings were checked:
  `LcdSpinBox` wheel/keys (`LcdSpinBox.cpp:149-176`) use the same
  `setValue`-only path; the drag path's one-step suppression
  (`TransportReadouts.cpp:187-212`) is intact and the file's existing drag
  cases still pass; `DeviceCard` binds arbitrary `IntModel`s to `ReadoutField`,
  so the same `step()` serves it; text-bound fields (`bindText`/`bindTextResult`) have
  `m_model == nullptr`, so `step()` returns early at TransportReadouts.cpp:232 by design.
- **No collateral damage.** No product file changed: old projects, saved
  data and the audio thread are untouched; no limit or check was added.
  `TransportTempoReadoutTest` and `KnobKeyboardTest` both pass.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code
  (file:line) or the intended contract that shows it.** FALSE-POSITIVE:
  `AutomatableModel::setValue` journals by default
  (`include/AutomatableModel.h:315`, `src/core/AutomatableModel.cpp:507`
  before `:520`), so each wheel/arrow `step()` already pushes exactly one
  undo step; proven by the passing test above.

## Other findings

- `ReadoutField::commitTyped()` (`src/gui/shell/TransportReadouts.cpp:276-277`)
  explicitly calls `addJournalCheckPoint()` and then `setValue()`, which
  journals again by default - the typed edit likely creates two undo steps
  for one change (the second Ctrl+Z is a no-op). Not changed here: it is
  outside this finding, and the scoping brief flagged it as an existing
  quirk. Worth a separate finding.

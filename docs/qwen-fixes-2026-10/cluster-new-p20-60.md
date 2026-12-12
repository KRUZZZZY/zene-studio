FALSE-POSITIVE

# Cluster new-p20-60 — removing a linked control can delete it twice

Finding (Luna patrol, `src/gui/LinkedModelGroupViews.cpp:~151` historical): `removeControl()` deletes the
layout's widget and then erases a `unique_ptr<Control>`. If the control is that widget or its child, deleting
the widget destroys the control before the `unique_ptr` deletes it again.

## Verdict

FALSE-POSITIVE. The report mistook the wrapper for the widget. `lmms::gui::Control` is a plain, non-Qt C++
holder: the `unique_ptr<Control>` alone owns and frees the wrapper object exactly once, while `delete wdg` in
`removeControl()` destroys only the layout box-widget subtree (`topWidget()` and its children). Every
in-tree `Control` subclass returns a separate widget object from `topWidget()` and has a defaulted destructor
that deletes nothing, so no allocation is freed twice. No product code was changed.

## Evidence (file:line, read this session)

Ownership split — wrapper vs widget:

- `include/Controls.h:55-66` — `class Control` is a plain polymorphic C++ class (no `QObject`/`QWidget` base),
  `virtual ~Control() = default;` at `:65`. Qt parent-child deletion of the box widget therefore cannot
  destroy the `Control` allocation.
- `include/LinkedModelGroupViews.h:93-99` — `ControlEntry` holds `std::unique_ptr<class Control> control;`
  at `:95`; this `unique_ptr` is the sole owner of the wrapper. It is taken at
  `src/gui/LinkedModelGroupViews.cpp:115` (`m_widgets.emplace(id, ControlEntry{std::unique_ptr<Control>(ctrl), display})`).
- `src/gui/LinkedModelGroupViews.cpp:89-91` — `addControl()` creates the box `new QWidget(this)`, then
  `boxLayout->addWidget(ctrl->topWidget())` reparents the separate top widget into the box. The box subtree
  is what `delete wdg` destroys at `:139`; `m_widgets.erase(itr)` at `:143` only afterwards destroys the
  `unique_ptr<Control>` wrapper.

Every stock subclass returns a separate widget and has a defaulted destructor:

- `include/Controls.h:69` `KnobControl : public Control`, `~KnobControl() override = default;` at `:82`;
  `src/gui/Controls.cpp:46` `topWidget() { return m_knob; }`, allocated separately at `:57-58` (`new Knob(...)`).
- `include/Controls.h:86` `ComboControl : public Control`, `~ComboControl() override = default;` at `:101`;
  `include/Controls.h:94` `topWidget() override { return m_widget; }`, allocated at
  `src/gui/Controls.cpp:73` (`new QWidget(parent)`).
- `include/Controls.h:105` `LcdControl : public Control`, `~LcdControl() override = default;` at `:118`;
  `src/gui/Controls.cpp:114` `topWidget() { return m_lcd; }`, allocated at `:126` (`new LcdSpinBox(...)`).
- `include/Controls.h:122` `CheckControl : public Control`, `~CheckControl() override = default;` at `:137`;
  `src/gui/Controls.cpp:88` `topWidget() { return m_widget; }`, allocated at `:100` (`new QWidget(parent)`).

No in-tree subclass is itself a widget:

- A search for `topWidget` this session returns exactly the base declaration
  (`include/Controls.h:58`), the four stock implementations above, and the test double
  `tests/src/gui/LinkedModelGroupViewLifetimeTest.cpp:142` (`QWidget* topWidget() override { return new QWidget; }`,
  a separate widget; `TestControl` at `:139-147` is `final : public Control`, not a `QWidget`). No
  implementation returns `this`.
- The only production `addControl` caller creates stock controls only:
  `src/gui/Lv2ViewBase.cpp:73` (`new KnobControl`), `:81` (`new LcdControl`), `:85` (`new ComboControl`),
  `:88` (`new CheckControl`), passing `false` for removable at `:119-123`. The remove-button path at
  `src/gui/LinkedModelGroupViews.cpp:93-108` is therefore latent from production code.

Existing exercise of the exact path:

- `tests/src/gui/LinkedModelGroupViewLifetimeTest.cpp:164-181` already calls `view.removeControl(...)` on a
  `TestControl` under the file's operator-delete allocation-tracking probe (`:56-62`) with no double-free,
  and `:183-202` / `:204-215` cover the id-vs-display-name and unknown-id cases. Rebuilt and rerun this
  session: EXIT=0 (see Commands).

Between `src/gui/LinkedModelGroupViews.cpp:139` (`delete wdg;`) and `:143` (`m_widgets.erase(itr);`) the
still-live wrapper holds widget pointers that the box deletion has just destroyed. This is safe today only
because every stock `Control` destructor is defaulted and nothing touches the wrapper during widget
destruction (the remove button, when present, is a `QPushButton` child of the box; destroying it does not
emit `clicked`, so its lambda capturing `ctrl` at `:97-106` does not run). A hypothetical future subclass
that is-a `QWidget` and returns `this` from `topWidget()` would violate this contract — no such subclass
exists in-tree, and hardening against it (erasing the entry before deleting the box, and documenting the
ownership contract on `Control`) is a possible follow-up, not a fix for a defect in the current code.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-60.r1/logs`. No product or test file was
changed, so there is no RED/GREEN pair and no `fix.patch` reversal (step 4b does not apply to a not-real
verdict). The existing regression for this function was rebuilt and rerun unchanged:

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build existing test | `cmake --build build --target LinkedModelGroupViewLifetimeTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` (from the worktree) | build-1.log | 0 |
| Run existing test | `ctest -R LinkedModelGroupViewLifetimeTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | test-1.log | 0 (1/1 passed; also test-existing-1.log, EXIT=0, before the rebuild) |
| Gates (clean tree, pre-report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-60 > .../logs/feature-base-1.log 2>&1; echo EXIT=$?` | feature-base-1.log | 0 (all PASS, `RESULT: PASS`, 0 changed files vs base `be86a89e2`) |
| Gates (report present) | same `feature_check.py` command, log `gates-1.log` | gates-1.log | 0 (all PASS, `RESULT: PASS`) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-60 new-p20-60 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | submit-1.log | 0 (`RESULT: PASS - submit`; `tests added or changed` PASS via claim-only closure) |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: the verdict is FALSE-POSITIVE and no product change was made, so there is no patch to
  revert. As empirical support, the pre-existing `LinkedModelGroupViewLifetimeTest` — which already drives
  `removeControl()` under allocation tracking (`tests/src/gui/LinkedModelGroupViewLifetimeTest.cpp:164-181`)
  — was rebuilt and passed on the unchanged code (`build-1.log` EXIT=0, `test-1.log` EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The existing test uses fixed
  id/display strings and the operator-delete addressed-recording probe (`:38-76`); no sleeps, timers or
  threads. No new test was added.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix. Every
  sibling was checked against the verdict: all four stock `Control` subclasses and the test double
  (defaulted destructors, separate `topWidget()` allocations — Evidence above); the only production
  `addControl` caller (`src/gui/Lv2ViewBase.cpp:73-123`, stock controls, `removable=false`); and
  `LinkedModelGroupView::removeControl` has no production caller (`src/gui/LinkedModelGroupViews.cpp:124`
  is its only definition outside the test).
- **No collateral damage: old projects and saved data still load as before.** No product, schema or test
  file changed — this commit touches only this report — so loading, saving, realtime and undo behaviour
  are unchanged by construction. No limit or check was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it.** `include/Controls.h:55,65` (plain non-Qt `Control`, defaulted destructor);
  `include/Controls.h:82,94,101,118,137` and `src/gui/Controls.cpp:46,57-58,73,88,100,114,126` (separate
  widget per subclass, defaulted destructors); `include/LinkedModelGroupViews.h:95` +
  `src/gui/LinkedModelGroupViews.cpp:115,139,143` (sole `unique_ptr` owner; box deleted before the
  wrapper is erased, each freed once by its own owner).

## Other findings

- Latent, separate wiring gap (not this finding, not changed): the remove button at
  `src/gui/LinkedModelGroupViews.cpp:97-105` calls `m_model->removeControl(controlModel)` and deletes the
  model, with a comment claiming the UI removal follows, but no `src/` subscriber connects
  `LinkedModelGroup::modelRemoved` to the view's `removeControl(QString)`. The view therefore never
  learns of that removal through this path. Production passes `removable=false`
  (`src/gui/Lv2ViewBase.cpp:119-123`), so the path is currently unreachable.
- Contract-hardening follow-up (not applied): erasing/releasing the `ControlEntry` before `delete wdg`
  in `removeControl()` and documenting on `class Control` (`include/Controls.h:55`) that the
  `unique_ptr` owns the wrapper while Qt owns `topWidget()` would make the order independent of the
  defaulted destructors and prevent a future widget-owning subclass from reintroducing a real double-free.
  The header comment at `include/LinkedModelGroupViews.h:78` ("This widget will own this control")
  should be clarified to match the `unique_ptr` ownership when that is done.

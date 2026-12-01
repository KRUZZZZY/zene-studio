FIXED

# Cluster new-p14-111 - Rebinding a model does not re-enable its editor

## Verdict and what was real

`FloatModelEditorBase` disables itself when the model it is bound to is destroyed, so that no input
path reads the dead pointer (`src/gui/widgets/FloatModelEditorBase.cpp:82-88` before this fix), and
`setModel()` never undid that disable. A control handed a live model afterwards stayed disabled for
good: `isEnabled()` false with `model() != nullptr`, and Qt drops every mouse and wheel event aimed at
a disabled widget, so the control was dead while the interface showed it bound and (because
`Knob::paintEvent` paints the same either way) looking alive.

The pre-fix code, on this branch's parent commit `697aa92bb9` (`git show HEAD:src/gui/widgets/FloatModelEditorBase.cpp`):

```cpp
void FloatModelEditorBase::setModel(Model* model, bool isOldModelValid)   // :75
{
	FloatModelView::setModel(model, isOldModelValid);
	watchModelLifetime(this->model());
}


void FloatModelEditorBase::watchModelLifetime(Model* boundModel)          // :82
{
	if (boundModel == nullptr) { return; }
	QObject::connect(boundModel, &QObject::destroyed, this, [this] {
		if (model() == nullptr) { setEnabled(false); }                    // :86  the only setEnabled in the file
	});
}
```

Nothing else in `src/gui/widgets/FloatModelEditorBase.cpp` (654 lines, read end to end) calls
`setEnabled`, and no subclass overrides `setModel` (`grep` for `::setModel` finds only
`AutomatableModelView::setModel`, `InstrumentView::setModel`, `RowTableView::setModel` and this one), so
the disable was permanent for `Knob`, `Draggable` and `BarModelEditor` alike.

A null model is not meant to mean "disabled" on its own: `InstrumentTrackWindow::modelChanged()`
clears the pitch knob's model with `setModel(nullptr)` (`src/gui/instrument/InstrumentTrackWindow.cpp:373`)
and leaves the widget enabled - the existing regression `VcaStripLifetimeTest::anUnboundEditorIgnoresWheelAndPassesItOn`
asserts exactly that. So "bound to a live model" and "usable" must agree, and they did not.

Rebinding callers that inherit the stale disable, all of which bind a live model by hand:
`LfoControllerDialog::modelChanged()` (`src/gui/LfoControllerDialog.cpp:248-261`, five knobs re-pointed at
the new controller's models), `InstrumentTrackWindow::modelChanged()`
(`src/gui/instrument/InstrumentTrackWindow.cpp:355-356`, volume and panning knobs re-pointed at the
selected track's models, and `:362` the pitch knob), `InstrumentTrackView`'s own `m_volumeKnob` / `m_panningKnob`
(`src/gui/tracks/InstrumentTrackView.cpp:90-96`), `MixerChannelView`'s pan knob and every plugin
control dialog's `modelChanged()`. None of them re-enables the control, and none should have to: the
widget made the disable, the widget must undo it.

## The fix

`src/gui/widgets/FloatModelEditorBase.cpp:75-99` and `include/FloatModelEditorBase.h:237-242`:

```cpp
void FloatModelEditorBase::setModel(Model* model, bool isOldModelValid)
{
	FloatModelView::setModel(model, isOldModelValid);
	watchModelLifetime(this->model());
	// Rebinding: the disable watchModelLifetime applied when the previous model died is undone here, so
	// the control works again. A disable the interface made was never recorded and is left in place.
	if (this->model() != nullptr && m_disabledByModelLoss)
	{
		m_disabledByModelLoss = false;
		setEnabled(true);
	}
}

void FloatModelEditorBase::watchModelLifetime(Model* boundModel)
{
	if (boundModel == nullptr) { return; }
	QObject::connect(boundModel, &QObject::destroyed, this, [this] {
		if (model() != nullptr) { return; }
		// Remembered before disabling: only a control this callback took out of use is brought back
		// when a model is bound again (Qt::WA_ForceDisabled is the interface's own explicit disable).
		m_disabledByModelLoss = !testAttribute(Qt::WA_ForceDisabled);
		setEnabled(false);
	});
}
```

- The disable itself is unchanged: the control is still taken out of use the moment its model dies
  (that is the crash guard of cluster new-p9-172 and its regression keeps passing).
- Only a disable the control made is undone: `Qt::WA_ForceDisabled` is Qt's own record of an
  *explicit* disable of that widget ("Indicates that the widget is explicitly disabled, i.e. it will
  remain disabled even when all its ancestors are set to the enabled state ... set/cleared by
  QWidget::setEnabled()", Qt 6.12 `Qt::WidgetAttribute`, https://doc.qt.io/qt-6/qt.html#WidgetAttribute-enum),
  so a control its interface disabled keeps that state, and a control disabled only through an
  ancestor is not recorded either (`setEnabled(true)` on such a child clears the force flag and Qt
  keeps it disabled while the parent is: "It is not possible to explicitly enable a child widget which
  is not a window while its parent widget remains disabled", QWidget::enabled,
  https://doc.qt.io/qt-6/qwidget.html#enabled-prop). `QWidget::isEnabled()` would have conflated the
  two, which is why the attribute is read instead.
- `this->model() != nullptr` is checked in `setModel` rather than the parameter: `ModelView::setModel`
  stores the model and `FloatModelView::model()` is `castModel<FloatModel>()`, so a model of another
  type is not a model this control can drive. Binding `nullptr` therefore never re-enables it.
- The flag is cleared as it is consumed, so it cannot leak into a later, unrelated disable, and a
  model bound in place of a dead one is watched in its turn (`watchModelLifetime` runs on every
  `setModel`), so that model's own destruction disables the control again.

## Regression test

`tests/src/gui/VcaStripLifetimeTest.cpp` - the existing file for this area (it already holds the
cluster new-p9-172 and new-p21-166 regressions for the same widget). Matrix:

| Path | Case (line) | What it asserts |
|---|---|---|
| normal (the reported sequence) | `aRebindingAModelReenablesTheEditor` (310) | bind, destroy the model (`model()` null, control disabled), bind a live model: `model()` is the new one, `isEnabled()` true, and a wheel notch moves the new model - the control works again |
| failure | `rebindingToNoModelKeepsTheEditorDisabled` (330) | after the model died, `setModel(nullptr)` leaves it disabled and model-less |
| intended-disabled state | `anEditorItsOwnerDisabledStaysDisabledWhenAModelIsRebound` (344) | a control its interface disabled (`setEnabled(false)`) whose model then dies stays disabled when a model is bound |
| reconfiguration | `aReboundEditorWatchesItsNewModel` (359) | the replacement model is watched: destroying it disables the control again |
| the other path into `setModel` | `rebindingToALiveModelKeepsTheEditorEnabled` (375) | rebinding while the old model is alive keeps the control enabled, and the old model's later death does not disable it |
| GUI capture | `theReboundControlIsCapturedByTheScreenshotCommand` (394) | the product's `Knob` driven through the sequence inside the real main window, rendered by the product's own `window.screenshot` command, with the states it reports |

No skip, no sleep, no wall-clock bound: every case is a fixed sequence of `setModel`, `delete` and one
`QWheelEvent` at fixed coordinates, and the oracle is `isEnabled()` and the model's value.
`KnobKeyboardTest` (the knob's own suite) stays green.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-111.r1/logs`. Builds ran from the
worktree root, CTest from `build/tests`. Each log's last line is the captured `EXIT=`.

| Step | Command | EXIT |
|---|---|---|
| RED build (test only, product unchanged) | `cmake --build build --target VcaStripLifetimeTest -j4` - `build-1.log` | 0 |
| **RED** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure` - `test-red-1.log` | **8** (3 cases FAIL: `aRebindingAModelReenablesTheEditor` `'editor.isEnabled()' returned FALSE`, `aReboundEditorWatchesItsNewModel` likewise, `theReboundControlIsCapturedByTheScreenshotCommand` `'enabledAfterRebind' returned FALSE`) |
| GREEN build (product + tests; the header is included by `src/gui` and the plugins) | `cmake --build build --target zene VcaStripLifetimeTest KnobKeyboardTest -j4` - `build-2.log` | 0 |
| **GREEN** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^(VcaStripLifetimeTest\|KnobKeyboardTest)$' --output-on-failure` - `test-green-1.log` | **0** (2/2) |
| GUI capture (the driven control, rendered by `window.screenshot`) | `QWEN_CAPTURE_DIR=<logs> ./VcaStripLifetimeTest theReboundControlIsCapturedByTheScreenshotCommand aRebindingAModelReenablesTheEditor` - `gui-capture-2.log` | 0 (4 passed; `captured .../cluster-new-p14-111-rebound-knob.png enabled with a model true after model loss false after rebind true value after the wheel 0.51`) |
| 4b save product diff | `git diff -- src/gui/widgets/FloatModelEditorBase.cpp include/FloatModelEditorBase.h > <logs>/fix.patch` - `step4b-1.log` | 0 (`DIFF_EXIT=0`) |
| 4b reverse it | `git apply -R <logs>/fix.patch` - `step4b-1.log` | 0 (`REVERSE_EXIT=0`) |
| 4b build without the fix | `cmake --build build --target zene VcaStripLifetimeTest -j4` - `build-4-reversed.log` | 0 |
| **4b RED** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure` - `test-red-2-reversed.log` | **8** (the same three cases, the same assertions) |
| 4b restore | `git apply <logs>/fix.patch` - `step4b-2.log` | 0 (`APPLY_EXIT=0`) |
| 4b build with the fix | `cmake --build build --target zene VcaStripLifetimeTest -j4` - `build-5-restored.log` | 0 |
| **4b GREEN** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^(VcaStripLifetimeTest\|KnobKeyboardTest)$' --output-on-failure` - `test-green-2-restored.log` | **0** (2/2) |
| header rebuild, all targets | `cmake --build build -j4` - `build-6-all-targets.log` | **97** - refused by the shared guard: `bunny-guard: build a named target: cmake --build build --target <zene\|SomeTest> (full builds are the parent's job)` |
| header rebuild, named targets that include it | `cmake --build build --target sid slewdistortion slicert stereoenhancer stereomatrix tripleoscillator vst3effect vst3instrument vstbase waveshaper xpressive zynaddsubfx -j4` - `build-7-plugins.log` | 0 (210 `Built target` lines, 0 `error:`) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-1.log` | **0** (`RESULT: PASS`, all eight rows PASS, both ratchets "no new item in your files") |
| capture regenerated from the committed code | `QWEN_CAPTURE_DIR=<logs> ./VcaStripLifetimeTest theReboundControlIsCapturedByTheScreenshotCommand` - `gui-capture-3.log` | 0 (3 passed, 0 failed) |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-111` - `submit-1.log` | 0 (`RESULT: PASS - submit`, no FAIL) |

The capture is a 1600x1000 PNG, 120606 bytes, sha256
`b4fbe2df195ff00448c6098e9ee1581209f57e99945934210c3e6a1b6997f440`
(`<logs>/cluster-new-p14-111-rebound-knob.png`). Every test run regenerates it, so it was taken once
more after the commit, from the committed product code, with
`QWEN_CAPTURE_DIR=<logs> ./VcaStripLifetimeTest theReboundControlIsCapturedByTheScreenshotCommand` -
`gui-capture-3.log`, EXIT 0 (`Totals: 3 passed, 0 failed`) - and this is the hash of that file.

## Self-check

1. **The regression test fails with the product change reverted and passes with it (exit codes).**
   Proven twice. First RED: `test-red-1.log` EXIT 8 with the three assertions quoted above, while the
   product files were untouched (`build-1.log` EXIT 0 built the test against them). Step 4b then
   reversed only the two product files (`step4b-1.log`: `DIFF_EXIT=0`, `REVERSE_EXIT=0`), rebuilt
   (`build-4-reversed.log` EXIT 0) and reran: `test-red-2-reversed.log` EXIT 8, the same three
   failures. Restored (`step4b-2.log` `APPLY_EXIT=0`), rebuilt (`build-5-restored.log` EXIT 0), reran:
   `test-green-2-restored.log` EXIT 0. The three cases that pass in both runs are the guards
   (null rebind, owner disable, rebinding a live model): they must pass before the fix, and do.
2. **The test is deterministic.** No sleep, no timer, no wall clock, no thread: each case is
   `setModel`, `delete`, `setModel`, then one `QWheelEvent` at fixed coordinates sent with
   `QCoreApplication::sendEvent`; the oracle is `isEnabled()`, `model()` and the model's value
   (0.5 -> 0.51 for one notch on a 0..2/0.01 model). Nothing is injected because nothing is timed.
3. **The fix is at the cause and complete.** The disable and its undo are the same two functions; the
   callers listed under "Verdict" need no change because the widget now repairs its own state, and the
   siblings were checked: `Knob`, `Draggable`, `BarModelEditor` inherit `setModel` and the watcher and
   none overrides them; `Fader` and `LcdFloatSpinBox` are `FloatModelView` (not this class) and never
   disable themselves on model loss, so nothing there to keep consistent. The second path into
   `setModel` - rebinding while the old model is alive - has its own case.
4. **No collateral damage.** Nothing is added to any save: no model, serialisation or command code is
   touched, so projects load and render exactly as before (the diff is a widget state flag plus the
   code that sets and clears it). No limit or check is added, so no other caller is affected. The
   disable still happens on model loss, so the crash guard of new-p9-172 is unchanged and its
   regression (`aFloatModelEditorWhoseModelDiesPaintsNothing`) still passes.
5. **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable: the verdict is FIXED, and the defect was
   reproduced at `test-red-1.log` on the unmodified product code.

- **Realtime.** GUI-thread only: `setModel`, the `destroyed` callback and `setEnabled` run on the
  control thread when a model is bound or dies. No audio-path file is touched, nothing allocates,
  locks, waits, logs or emits on a render path, and no control command was added, so
  `ControlCommandsSnapshot` cannot move.
- **Undo.** No undo step is created or coalesced here; binding a model is not a journal operation, and
  the diff contains no `ProjectJournal` call.
- **Registration.** `tests/upstream-modifications.txt:1157-1158` carry the new-p14-111 reasons for
  `src/gui/widgets/FloatModelEditorBase.cpp` and `include/FloatModelEditorBase.h` in this commit; no
  new product file was added, and the list still ends with a newline (checked).
- **GUI path and capture.** The changed entry point is a widget method, so the driven interaction is
  the product's own `Knob` taken through the reported sequence inside the real `GuiApplication` main
  window (`theReboundControlIsCapturedByTheScreenshotCommand`), rendered by the product's
  `window.screenshot` command (`src/gui/ControlCommandsShell.cpp:393`, invoked through
  `ControlRegistry` exactly as the control socket invokes it): `gui-capture-2.log` EXIT 0. The PNG
  shows the real interface with the knob and the state read from the widget itself - "enabled with a
  model: yes / after its model died: no / after rebinding a live model: yes / wheel taken: yes - value
  0.51". A `Knob` paints identically enabled or not (`Knob::paintEvent` reads no enabled state), so the
  state is written beside it; the assertions in the same case carry the machine-checked version.
- **Portability (Qt 5.15 / MSVC / macOS).** Only `QWidget::setEnabled`, `QWidget::isEnabled`,
  `QWidget::testAttribute(Qt::WA_ForceDisabled)` and `QObject::connect` with a lambda - all present
  since Qt 4/Qt 5 and not Qt-6-only. The test case uses `QWheelEvent`'s existing constructor form
  (already used by three cases in this file) and `QWidget::grab()` through the product command.
- **Header rebuild.** `include/FloatModelEditorBase.h` gained a private member, so it was rebuilt
  through every named target that includes it: `zene` (all of `src/gui` and `src/core`, `build-2.log`,
  `build-5-restored.log`) and the twelve plugin modules that include it (`build-7-plugins.log`, EXIT
  0). A full-tree build is refused by the shared guard (`build-6-all-targets.log`, EXIT 97, message
  quoted above), so plugin targets not present in this configuration (spectrumanalyzer, mallets,
  vibed, wasmeffect) could not be built here; they are built from scratch by CI.

## Other findings (not changed here)

- The mouse handlers are still unguarded for a null model: `contextMenuEvent` reads
  `model()->displayName()` (`FloatModelEditorBase.cpp:186`), `mouseDoubleClickEvent` -> `enterValue`
  reads the model, and `dropEvent` writes through it. Cluster new-p21-166 recorded the same class of
  gap for the wheel path (fixed) and left these for their own finding; this fix does not widen scope
  to them.
- `MixerOverlays.cpp:100` rebinds a `Fader` after a model's destruction with its own guard. `Fader` is
  a `FloatModelView`, not this class, and never disables itself on model loss, so it is not affected
  by (and does not need) this fix.

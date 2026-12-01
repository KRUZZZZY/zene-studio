FIXED

# Cluster new-p14-111 - Rebinding a model does not re-enable its editor

(Round 2. Round 1 fixed the reported sequence; the review found that the re-enable also overrode an
interface disable applied *after* the model loss. That is fixed here, with its own deterministic
coverage, and the round-1 regression and capture are unchanged.)

## Verdict and what was real

`FloatModelEditorBase` disables itself when the model it is bound to is destroyed, so that no input
path reads the dead pointer (`src/gui/widgets/FloatModelEditorBase.cpp:82-88` before this fix), and
`setModel()` never undid that disable. A control handed a live model afterwards stayed disabled for
good: `isEnabled()` false with `model() != nullptr`, and Qt drops every mouse and wheel event aimed at
a disabled widget, so the control was dead while the interface showed it bound and (because
`Knob::paintEvent` paints the same either way) looking alive.

The pre-fix code, on this branch's parent commit `697aa92bb9` (`git show HEAD~2:src/gui/widgets/FloatModelEditorBase.cpp`):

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

Nothing else in `src/gui/widgets/FloatModelEditorBase.cpp` calls `setEnabled`, and no subclass
overrides `setModel`, so the disable was permanent for `Knob`, `Draggable` and `BarModelEditor` alike.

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

## What round 1 left open, and what round 2 fixes

Round 1 undid the disable whenever a live model was bound. That also overrode a disable the interface
applied **after** the model loss, which the reviewer reproduced:

```
FAIL!  : VcaStripLifetimeTest::anOwnerDisableAfterModelLossIsKeptWhenAModelIsRebound() '!editor.isEnabled()' returned FALSE.
```

Qt's own record cannot tell the two disables apart on its own, so the mechanism was measured first
(temporary probe case, run and then removed; `r2-probe.log`, Qt 6.12, this build - the numbers are
`WA_ForceDisabled`, `WA_Disabled`, `isEnabled()`):

| Probe | What was done | Result |
|---|---|---|
| A | `setEnabled(false)` on an enabled widget | 1 `EnabledChange`, force=1 kernel=1 isEnabled=0 |
| B | `setEnabled(false)` again (already disabled) | **0 events**, force stays 1 |
| C | clear `WA_ForceDisabled` while disabled | 0 events, force=0 kernel=1 isEnabled=0 (still disabled) |
| D | `setEnabled(false)` after C - the interface's disable | **0 events but force=1** |
| E | `setEnabled(true)` | 1 event, force=0 kernel=0 isEnabled=1 |
| F | child of a disabled parent (implicit disable) | force=0 kernel=1 isEnabled=0 |
| G | parent re-enabled, child's force record clear | child **enabled** (kernel=0) |
| H | parent re-enabled, child disabled by itself | child stays disabled (force=1) |

So: a disable the control applies itself must **not** leave the `WA_ForceDisabled` record (C), because
that record is exactly how a later `setEnabled(false)` from the interface becomes visible (D). What C
costs is G - an ancestor's enable could put a model-less control back in use - so the control takes
itself out of use again while it still has no model (see `event()` below).

The fix (`src/gui/widgets/FloatModelEditorBase.cpp:75-124`, `include/FloatModelEditorBase.h:103-105, 239-248`):

```cpp
void FloatModelEditorBase::setModel(Model* model, bool isOldModelValid)
{
	FloatModelView::setModel(model, isOldModelValid);
	watchModelLifetime(this->model());
	// Rebinding: the disable this control applied when its previous model died is undone here, so the
	// control works again. An explicit disable the interface applied after that - Qt::WA_ForceDisabled,
	// which disableForLostModel() deliberately does not leave behind - is the interface's, and stays.
	if (this->model() != nullptr && m_disabledByModelLoss)
	{
		m_disabledByModelLoss = false;
		if (!testAttribute(Qt::WA_ForceDisabled)) { setEnabled(true); }
	}
}

void FloatModelEditorBase::watchModelLifetime(Model* boundModel)
{
	if (boundModel == nullptr) { return; }
	QObject::connect(boundModel, &QObject::destroyed, this, [this] {
		if (model() != nullptr) { return; }
		// A disable that is already in place and explicit is the interface's own: it is kept, and the
		// control is not brought back when a model is bound later.
		if (testAttribute(Qt::WA_ForceDisabled)) { setEnabled(false); return; }
		m_disabledByModelLoss = true;
		disableForLostModel();
	});
}

void FloatModelEditorBase::disableForLostModel()
{
	setEnabled(false);
	// Disabled, but not "explicitly disabled" in Qt's sense: that record (Qt::WA_ForceDisabled) is what
	// tells a disable the interface applies LATER - Qt sets it again - apart from this one, so binding a
	// model undoes this disable and nothing else. Qt clears it on setEnabled(true) alone.
	setAttribute(Qt::WA_ForceDisabled, false);
}

bool FloatModelEditorBase::event(QEvent* event)
{
	// A control whose model died stays out of use: if anything enables it while the model is still
	// missing (an ancestor coming back, an interface enabling its controls), take it out of use again.
	// The model-loss record stays set, so binding a live model still brings the control back.
	if (event->type() == QEvent::EnabledChange && model() == nullptr && m_disabledByModelLoss && isEnabled())
	{
		disableForLostModel();
	}
	return QWidget::event(event);
}
```

- The hook is `event()`, not `changeEvent()`: `Knob::changeEvent` (`src/gui/widgets/Knob.cpp:502-523`)
  handles `EnabledChange` itself and does **not** chain to the base class, so a `changeEvent` guard
  would silently skip every plain knob. No subclass of `FloatModelEditorBase` overrides `event()`.
- The disable itself is unchanged: the control is still taken out of use the moment its model dies
  (the crash guard of cluster new-p9-172, whose regression keeps passing).
- Semantics now: an interface disable that was already in place at model loss is kept (case B path);
  an interface disable applied *after* the loss is kept (probe D); the control's own disable is undone
  by binding a live model (probe E); with no model it stays out of use however it is enabled (probe G,
  guarded); `setModel(nullptr)` re-enables nothing.
- Qt references for the two attributes: `Qt::WA_ForceDisabled` ("Indicates that the widget is explicitly
  disabled, i.e. it will remain disabled even when all its ancestors are set to the enabled state",
  https://doc.qt.io/qt-6/qt.html#WidgetAttribute-enum) and `QWidget::enabled` ("It is not possible to
  explicitly enable a child widget which is not a window while its parent widget remains disabled",
  https://doc.qt.io/qt-6/qwidget.html#enabled-prop).

## Regression tests

`tests/src/gui/VcaStripLifetimeTest.cpp` - the existing file for this area (it already holds the
cluster new-p9-172 and new-p21-166 regressions for the same widget). Matrix:

| Path | Case (line) | What it asserts |
|---|---|---|
| normal (the reported sequence) | `aRebindingAModelReenablesTheEditor` (310) | bind, destroy the model (`model()` null, control disabled), bind a live model: `model()` is the new one, `isEnabled()` true, and a wheel notch moves the new model - the control works again |
| failure | `rebindingToNoModelKeepsTheEditorDisabled` (330) | after the model died, `setModel(nullptr)` leaves it disabled and model-less |
| intended-disabled state, before the loss | `anEditorItsOwnerDisabledStaysDisabledWhenAModelIsRebound` (344) | a control its interface disabled whose model then dies stays disabled when a model is bound |
| **intended-disabled state, after the loss (round 2, the reviewer's case)** | `anOwnerDisableAfterModelLossIsKeptWhenAModelIsRebound` (390) | `setEnabled(false)` applied between the model's death and the rebind survives the rebind: the new model is bound and the control is still disabled |
| **no model, enabled by the interface (round 2)** | `anOwnerEnableAfterModelLossLeavesTheControlOutOfUseUntilAModelIsBound` (407) | with no model an enable is not honoured (the control takes itself out of use again); binding a live model afterwards enables it |
| reconfiguration | `aReboundEditorWatchesItsNewModel` (359) | the replacement model is watched: destroying it disables the control again |
| the other path into `setModel` | `rebindingToALiveModelKeepsTheEditorEnabled` (375) | rebinding while the old model is alive keeps the control enabled, and the old model's later death does not disable it |
| GUI capture | `theReboundControlIsCapturedByTheScreenshotCommand` (428) | the product's `Knob` driven through the sequence inside the real main window, rendered by the product's own `window.screenshot` command, with the states it reports |

No skip, no sleep, no wall-clock bound: every case is a fixed sequence of `setModel`, `setEnabled`,
`delete` and one `QWheelEvent` at fixed coordinates; the oracle is `isEnabled()`, `model()` and the
model's value. `KnobKeyboardTest` (the knob's own suite) stays green.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-111.r2/logs` (round 2; round 1's logs
are in `.../new-p14-111.r1/logs`). Builds ran from the worktree root, CTest from `build/tests`. Each
log's last line is the captured `EXIT=`.

| Step | Command | EXIT |
|---|---|---|
| RED build, round 2 (tests only, product unchanged) | `cmake --build build --target VcaStripLifetimeTest -j4` - `r2-build-red.log` | 0 |
| **RED, round 2** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^VcaStripLifetimeTest$' --output-on-failure` - `r2-test-red.log` | **8** - `anOwnerDisableAfterModelLossIsKeptWhenAModelIsRebound` (`'!editor.isEnabled()' returned FALSE`, line 401) and `anOwnerEnableAfterModelLossLeavesTheControlOutOfUseUntilAModelIsBound` (line 415) fail |
| GREEN build (product + tests) | `cmake --build build --target zene VcaStripLifetimeTest KnobKeyboardTest -j4` - `r2-build-green.log` | 0 |
| **GREEN** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^(VcaStripLifetimeTest\|KnobKeyboardTest)$' --output-on-failure` - `r2-test-green.log` | **0** (`100% tests passed out of 2`) |
| 4b save the whole fix, against the branch base | `git diff 697aa92bb9 -- src/gui/widgets/FloatModelEditorBase.cpp include/FloatModelEditorBase.h > <logs>/fix.patch` - `r2-4b.log` | 0 (`DIFF_EXIT=0`) |
| 4b reverse it | `git apply -R <logs>/fix.patch` | 0 (`REVERSE_EXIT=0`) |
| 4b build without the fix | `cmake --build build --target VcaStripLifetimeTest -j4` - `r2-build-4b-full.log` | 0 |
| **4b RED, whole fix gone** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^VcaStripLifetimeTest$' --output-on-failure` - `r2-test-4b-full.log` | **8** - `aRebindingAModelReenablesTheEditor`, `aReboundEditorWatchesItsNewModel`, `anOwnerEnableAfterModelLossLeavesTheControlOutOfUseUntilAModelIsBound`, `theReboundControlIsCapturedByTheScreenshotCommand` fail |
| 4b restore | `git apply <logs>/fix.patch` | 0 (`APPLY_EXIT=0`) |
| 4b build with the fix | `cmake --build build --target VcaStripLifetimeTest -j4` - `r2-build-4b-restored.log` | 0 |
| 4b GREEN | `QWEN_CAPTURE_DIR=<logs> ctest -R '^VcaStripLifetimeTest$' ...` - `r2-test-4b-restored.log` | **0** |
| 4b save only the round-2 delta | `git diff -- src/gui/widgets/FloatModelEditorBase.cpp include/FloatModelEditorBase.h > <logs>/fix-round2.patch` - `r2-4b.log` | 0 (`DIFF2_EXIT=0`) |
| 4b reverse the round-2 delta (round 1 stays) | `git apply -R <logs>/fix-round2.patch` | 0 (`REVERSE2_EXIT=0`) |
| 4b build | `cmake --build build --target VcaStripLifetimeTest -j4` - `r2-build-4b-round2.log` | 0 |
| **4b RED, round-1 code only** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^VcaStripLifetimeTest$' ...` - `r2-test-4b-round2.log` | **8** - exactly the two round-2 cases fail; the reported rebind regression passes |
| 4b restore round 2 | `git apply <logs>/fix-round2.patch` | 0 (`APPLY2_EXIT=0`) |
| 4b build | `cmake --build build --target VcaStripLifetimeTest -j4` - `r2-build-4b-final.log` | 0 |
| **4b GREEN** | `QWEN_CAPTURE_DIR=<logs> ctest -R '^VcaStripLifetimeTest$' ...` - `r2-test-4b-final.log` | **0** |
| header rebuild, named targets that include it | `cmake --build build --target sid slewdistortion slicert stereoenhancer stereomatrix tripleoscillator vst3effect vst3instrument vstbase waveshaper xpressive zynaddsubfx -j4` - `r2-build-plugins.log` | 0 (210 `Built target` lines, 0 `error:`); `zene` rebuilt in `r2-build-green.log`. A full-tree build is refused by the shared guard (`build-6-all-targets.log` in round 1: `bunny-guard: build a named target: cmake --build build --target <zene\|SomeTest> (full builds are the parent's job)`, EXIT 97) |
| GUI capture (the driven control, rendered by `window.screenshot`) | `QWEN_CAPTURE_DIR=<logs> ./VcaStripLifetimeTest theReboundControlIsCapturedByTheScreenshotCommand` - `r2-capture.log` | 0 (`captured .../cluster-new-p14-111-rebound-knob.png enabled with a model true after model loss false after rebind true value after the wheel 0.51`; `Totals: 3 passed, 0 failed`) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `r2-gates.log` | **0** (`RESULT: PASS`, all eight rows PASS, both ratchets "no new item in your files") |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-111` - `r2-submit.log` | 0 (`RESULT: PASS - submit`, no FAIL) |

The capture is a 1600x1000 PNG, 120606 bytes, sha256
`b4fbe2df195ff00448c6098e9ee1581209f57e99945934210c3e6a1b6997f440`
(`<logs>/cluster-new-p14-111-rebound-knob.png`, `sha256sum` in `r2-capture.log`). It is byte-identical
to round 1's capture, which is expected: the rendered state is the same and the drawn content is
deterministic.

Round 1's own red/green record (the reported sequence against the untouched product) is in
`.../new-p14-111.r1/logs`: `test-red-1.log` EXIT 8, `test-green-2-restored.log` EXIT 0, with the
reversal and restore commands `DIFF_EXIT=0`/`REVERSE_EXIT=0`/`APPLY_EXIT=0` in `step4b-1.log` and
`step4b-2.log`. The round-2 whole-fix reversal above (`r2-test-4b-full.log`, EXIT 8) re-proves the same
regression from the base commit.

## Self-check

1. **The regression test fails with the product change reverted and passes with it (exit codes).**
   Proven at two levels. The reported sequence: round 1 `test-red-1.log` EXIT 8 with the product
   untouched, and again in round 2 with the whole fix reversed to the base commit -
   `r2-test-4b-full.log` EXIT 8, `aRebindingAModelReenablesTheEditor` among the failures - then
   restored (`r2-build-4b-restored.log` EXIT 0, `r2-test-4b-restored.log` EXIT 0). The reviewer's
   case: `r2-test-red.log` EXIT 8 against the round-1 product code with the message quoted in "What
   round 1 left open", and `r2-test-4b-round2.log` EXIT 8 when only the round-2 delta is reversed
   (`DIFF2_EXIT=0`, `REVERSE2_EXIT=0`, `APPLY2_EXIT=0`), while the reported rebind regression passes
   there - which is exactly the distinction the review asked for. The final restored run is
   `r2-test-4b-final.log` EXIT 0.
2. **The test is deterministic.** No sleep, no timer, no wall clock, no thread, no event loop turn:
   each case is `setModel`, `setEnabled`, `delete`, `setModel`, then one `QWheelEvent` at fixed
   coordinates sent with `QCoreApplication::sendEvent`; the oracle is `isEnabled()`, `model()` and the
   model's value (0.5 -> 0.51 for one notch on a 0..2/0.01 model). The Qt behaviour the mechanism
   relies on was measured directly, not assumed (probe table above, `r2-probe.log`).
3. **The fix is at the cause and complete.** The disable and its undo live in the same two functions;
   the three states are now distinguished by Qt's own record - an explicit disable already in place
   (kept), an explicit disable applied later (kept, probe D), the control's own disable (undone) - and
   the interface can re-enable or disable the control afterwards without the widget fighting it. The
   callers listed under "Verdict" need no change because the widget repairs its own state; the
   siblings were checked: `Knob`, `Draggable`, `BarModelEditor` inherit `setModel`, the watcher and
   `event()` and none overrides them (`Knob::changeEvent` does not chain to the base, which is why the
   guard is in `event()`); `Fader` and `LcdFloatSpinBox` are `FloatModelView`, not this class, and
   never disable themselves on model loss, so there is nothing to keep consistent. The second path
   into `setModel` - rebinding while the old model is alive - has its own case.
4. **No collateral damage.** Nothing is added to any save: no model, serialisation or command code is
   touched, so projects load and render exactly as before. No limit or check is added, so no caller is
   rejected. The disable still happens on model loss, so the crash guard of new-p9-172 is unchanged and
   its regression (`aFloatModelEditorWhoseModelDiesPaintsNothing`) still passes in every GREEN run.
   The one behaviour the mechanism could have opened - an ancestor's enable putting a model-less
   control back in use - is closed by the `event()` guard and covered by the second round-2 case.
5. **ALREADY-FIXED / FALSE-POSITIVE item.** Not applicable: the verdict is FIXED, and both defects
   (the stale disable, and the owner's disable being overridden) were reproduced from the logs above.

- **Realtime.** GUI-thread only: `setModel`, the `destroyed` callback, `disableForLostModel` and the
  `event()` guard run on the control thread when a model is bound, dies, or is enabled. No audio-path
  file is touched, nothing allocates, locks, waits, logs or emits on a render path, and no control
  command was added, so `ControlCommandsSnapshot` cannot move.
- **Undo.** No undo step is created or coalesced here; binding a model is not a journal operation and
  the diff contains no `ProjectJournal` call.
- **Registration.** `tests/upstream-modifications.txt:1157-1158` carry the new-p14-111 reasons for
  `src/gui/widgets/FloatModelEditorBase.cpp` and `include/FloatModelEditorBase.h` (round 1 and the
  round-2 mechanism) in this commit; no new product file was added, and the list still ends with a
  newline.
- **GUI path and capture.** The changed entry point is a widget method, so the driven interaction is
  the product's own `Knob` taken through the reported sequence inside the real `GuiApplication` main
  window (`theReboundControlIsCapturedByTheScreenshotCommand`), rendered by the product's
  `window.screenshot` command (`src/gui/ControlCommandsShell.cpp:393`, invoked through
  `ControlRegistry` exactly as the control socket invokes it): `r2-capture.log` EXIT 0. The PNG shows
  the real interface with the knob and the state read from the widget itself - "enabled with a model:
  yes / after its model died: no / after rebinding a live model: yes / wheel taken: yes - value 0.51".
  A `Knob` paints identically enabled or not (`Knob::paintEvent` reads no enabled state), so the state
  is written beside it; the assertions in the same case carry the machine-checked version.
- **Portability (Qt 5.15 / MSVC / macOS).** Only `QWidget::setEnabled`, `QWidget::isEnabled`,
  `QWidget::testAttribute`/`setAttribute(Qt::WA_ForceDisabled)`, `QWidget::event` and
  `QObject::connect` with a lambda - all present since Qt 4/Qt 5, none Qt-6-only. The test case uses
  `QWheelEvent`'s existing constructor form (already used by three cases in this file) and
  `QWidget::grab()` through the product command. The `WA_ForceDisabled` semantics were re-checked
  against the Qt 6.12 documentation pages named above, and are unchanged since Qt 5.
- **Header rebuild.** `include/FloatModelEditorBase.h` gained `event()` and `disableForLostModel()`,
  so it was rebuilt through every named target that includes it: `zene` and the two GUI test binaries
  (`r2-build-green.log`), and the twelve plugin modules that include it (`r2-build-plugins.log`, EXIT
  0). A full-tree build is refused by the shared guard (round 1's `build-6-all-targets.log`, EXIT 97),
  so plugin targets not present in this configuration (spectrumanalyzer, mallets, vibed, wasmeffect)
  could not be built here; they are built from scratch by CI.
- **Review note: `Testing/`.** No untracked `Testing/` directory exists in this worktree now
  (`git status --porcelain --ignored` lists only `build/`, which is ignored); it is not part of this
  change and was not created by it.

## Other findings (not changed here)

- The mouse handlers are still unguarded for a null model: `contextMenuEvent` reads
  `model()->displayName()` (`FloatModelEditorBase.cpp:186`), `mouseDoubleClickEvent` -> `enterValue`
  reads the model, and `dropEvent` writes through it; `VolumeKnob::currentValueToText()`
  (`src/gui/widgets/Knob.cpp:524-530`) dereferences `model()` without a check as well. Cluster
  new-p21-166 recorded the same class of gap for the wheel path (fixed) and left these for their own
  finding; this fix does not widen scope to them.
- `MixerOverlays.cpp:100` rebinds a `Fader` after a model's destruction with its own guard. `Fader` is
  a `FloatModelView`, not this class, and never disables itself on model loss, so it is not affected
  by (and does not need) this fix.

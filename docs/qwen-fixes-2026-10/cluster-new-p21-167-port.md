FIXED

new-p21-167-port: `currentValueToText()`/`accessibleValueText` dereferenced `model()` without a null check - FIXED (REAL defect, latent in the product today); the `accessibleValueText()` half was ALREADY-FIXED on this branch. Port of commit `2399110bcc` (`fix(new-p21-167)`) from the `new-p21-167` lane, which is not an ancestor of this branch (verified: `git merge-base --is-ancestor 2399110bcc HEAD` -> ANCESTOR_NO).

## Verdict and evidence

All line numbers are on this branch after the fix.

- **`accessibleValueText()` - already guarded.** `src/gui/widgets/FloatModelEditorBase.cpp:669-675`; the guard is line 671, `if (model() == nullptr) { return QString(); }`.
- **`currentValueToText()` - real, unguarded pre-fix.** Pre-fix `src/gui/widgets/FloatModelEditorBase.cpp:656-660` was `return QString::number(model()->getRoundedValue());` with no guard, while every sibling guards: `paintEvent` `src/gui/widgets/FloatModelEditorBase.cpp:361-362`, `wheelEvent` `:385`, `keyPressEvent` `:461`, `friendlyUpdate` `:632`.
- **Callers.** `showTextFloat()` (`:144-175`, `:169` `currentValueToText()`), reached from `enterEvent` (`:328-335`), `mousePressEvent`, `mouseMoveEvent`, `wheelEvent`; `friendlyUpdate()` via `currentValueToTextUpdate()` (`:645`); `accessibleValueText()` (`:672`). The screen reader path is `src/gui/AccessibleWidgets.cpp:360` -> `accessibleValueText()`.
- **Sibling override.** `VolumeKnob::currentValueToText()` (`src/gui/widgets/Knob.cpp:524-527`) read `m->getRoundedValue()` with no guard either. It is an override, so a guard in the base does not cover it. Fixed in the same change (`Knob.cpp:527`).
- **Reachability.** A null model comes from `setModel(nullptr)` - `src/gui/instrument/InstrumentTrackWindow.cpp` clears a knob's model that way - or from the model being destroyed (`ModelView::m_model` is a `QPointer`; `watchModelLifetime` `FloatModelEditorBase.cpp:90-101`). The one production null-model path hides the control today, so the defect is latent.
- **Crash reproduced this session, before the fix:** `test-1.log` `Received signal 11 (SIGSEGV), code SEGV_MAPERR ... accessing address 0x0000000000000330`, frame `#6 lmms::gui::FloatModelEditorBase::currentValueToText()`, from `VcaStripLifetimeTest::anUnboundEditorReportsNoValueText()`; `test-13.log` the same fault in `VolumeKnob::currentValueToText`.
- **Fix.** One line each, at the cause: `src/gui/widgets/FloatModelEditorBase.cpp:658` and `src/gui/widgets/Knob.cpp:527`, both a null guard returning an empty `QString`. Matches the sibling guard style.

## Regression tests (`tests/src/gui/VcaStripLifetimeTest.cpp`)

The existing test file for this area, which already hosts the `FloatModelEditorBase` lifetime tests (new-p9-172, new-p21-166, new-p14-111). New helpers: `ValueTextProbeEditor` (`:89`), `ValueTextProbeVolumeKnob` (`:97`), `CaptureKnob` (`:105`), `moveThePointerOnto` (`:120`), `ValueTextCapturePanel` (`:135`); `capture()` helper at `:676` (adapted to this branch's pre-existing `captureDir()` helper).

| Test | Path it covers |
| --- | --- |
| `anUnboundEditorReportsNoValueText` | **failure**: `setModel(nullptr)`, the production way; value text and screen-reader text empty |
| `anEditorWhoseModelDiesReportsNoValueText` | **failure, other cause**: the model is deleted, the `QPointer` goes null |
| `aLiveEditorReportsItsValueText` | **normal** and **reconfiguration**: clear, then re-bind, the value comes back |
| `anUnboundEditorHoversWithoutAValue` | **failure through the tooltip**: `enterEvent` -> `showTextFloat` -> `currentValueToText` |
| `anUnboundVolumeKnobHoversWithoutAValue` | the same for the `VolumeKnob` override |
| `aLiveVolumeKnobStillNamesItsValue` | **normal**: a live volume knob still reports a value, never an empty string |
| `aHoverOnAClearedControlShowsNoValue` | GUI capture harness: hovers a real `Knob` with no model and one with a model, asserts the tooltip and the screen-reader text, renders both with the product's `window.screenshot` |

No exhaustion case exists: the change adds no limit, counter or capacity. Nothing here is on the audio thread (a `QWidget` subclass and its tooltip), so no audio-thread test applies. `QEnterEvent` is behind `#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))`.

**GUI artifact** (src/gui change): `aHoverOnAClearedControlShowsNoValue` drives the changed entry point (a hover `QEnterEvent` on a real `Knob`), not a control command, and captures the resulting state with `window.screenshot`. Log `test-17.log` (EXIT=0) records the driven state:

```
live:    "hovered "Cutoff": tooltip "Cutoff 440 Hz"   screen reader "440 Hz""
cleared: "hovered "Pitch": tooltip "Pitch  st"   screen reader """
```

`float-editor-value-text-live.png` sha256 `b5e567d46c119cd8d3afad3c8dd425fe92d7e9f50887395f7ddb396e41779e78`, `float-editor-value-text-cleared.png` sha256 `eb465c943d109b24c5b6ac8749663c5b1a09176b8177996ae68de7e718e44164`, both in the log folder. Both images were opened this session and checked: the live capture shows `hovered "Cutoff": tooltip "Cutoff 440 Hz" screen reader "440 Hz"`; the cleared capture shows `hovered "Pitch": tooltip "Pitch st" screen reader ""` (the tooltip word is `Pitch  st` with the empty value between the two spaces; rendered single-spaced in the label). The interaction is the hover on the widget itself.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-167-port.r2/logs`. Run from the worktree unless noted; tests from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| Build test (RED) | `cmake --build build --target VcaStripLifetimeTest -j4 > logs/build-1.log 2>&1` | 0 |
| **RED family** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure > logs/test-1.log 2>&1` | **8** (SegFault, `currentValueToText`, address 0x330) |
| Build with fix | `cmake --build build --target zene VcaStripLifetimeTest -j4 > logs/build-2.log 2>&1` | 0 |
| **GREEN family** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure > logs/test-2.log 2>&1` | **0** |
| GREEN, new slots only | `./VcaStripLifetimeTest anUnboundEditorReportsNoValueText anEditorWhoseModelDiesReportsNoValueText aLiveEditorReportsItsValueText anUnboundEditorHoversWithoutAValue anUnboundVolumeKnobHoversWithoutAValue aLiveVolumeKnobStillNamesItsValue > logs/test-3.log 2>&1` | 0 |
| Capture harness (final) | `QWEN_CAPTURE_DIR=<logs> ./VcaStripLifetimeTest aHoverOnAClearedControlShowsNoValue > logs/test-17.log 2>&1` | 0 |
| 4b: save product diff | `git diff -- src/gui/widgets/FloatModelEditorBase.cpp src/gui/widgets/Knob.cpp > logs/fix.patch` | 0 |
| 4b: reverse the fix | `git apply -R logs/fix.patch` | 0 |
| 4b: build without fix | `cmake --build build --target zene VcaStripLifetimeTest -j4 > logs/build-10.log 2>&1` | 0 |
| **4b: RED family** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure > logs/test-10.log 2>&1` | **8** (SegFault) |
| **4b: RED slot 1** | `./VcaStripLifetimeTest anUnboundEditorReportsNoValueText > logs/test-11.log 2>&1` | **139** (SIGSEGV in `FloatModelEditorBase::currentValueToText`) |
| **4b: RED slot 2** | `./VcaStripLifetimeTest anUnboundEditorHoversWithoutAValue > logs/test-12.log 2>&1` | **139** (SIGSEGV) |
| **4b: RED slot 3** | `./VcaStripLifetimeTest anUnboundVolumeKnobHoversWithoutAValue > logs/test-13.log 2>&1` | **139** (SIGSEGV in `VolumeKnob::currentValueToText`) |
| 4b: reapply the fix | `git apply logs/fix.patch` | 0 |
| 4b: build with fix | `cmake --build build --target zene VcaStripLifetimeTest -j4 > logs/build-11.log 2>&1` | 0 |
| **4b: GREEN family** | `ctest -R '^VcaStripLifetimeTest$' --output-on-failure > logs/test-14.log 2>&1` | **0** |
| **4b: GREEN slots** | `./VcaStripLifetimeTest anUnboundEditorReportsNoValueText anUnboundEditorHoversWithoutAValue anUnboundVolumeKnobHoversWithoutAValue > logs/test-15.log 2>&1` | **0** |
| **Gates** | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | **0** |

Gate table (`logs/feature-check-1.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in my files), file-length PASS (no new item in my files), `RESULT: PASS`.

## Registration

- `src/gui/widgets/FloatModelEditorBase.cpp` and `src/gui/widgets/Knob.cpp` are inherited upstream files: the `new-p21-167-port` reason was appended to their existing entries in `tests/upstream-modifications.txt`. No new source file was added, so `tests/fork-sources.txt` and `tests/all-sources.txt` are unchanged; `tests/src/gui/VcaStripLifetimeTest.cpp` was already registered.
- No header changed, so no target beyond `zene` and `VcaStripLifetimeTest` needed rebuilding.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Yes, both directions run in this session. Reverted: `test-10.log` EXIT=8 (SegFault, family), `test-11.log` EXIT=139, `test-12.log` EXIT=139, `test-13.log` EXIT=139 - the last three each reproduce the fault inside `currentValueToText` (base and `VolumeKnob`). Restored: `test-14.log` EXIT=0, `test-15.log` EXIT=0. The patch is `logs/fix.patch`; both `git apply` exit codes are 0 (recorded above).
2. **Deterministic.** No sleep, timer wait or wall-clock assertion is added. The hover is a `QEnterEvent` built from fixed coordinates and delivered with `QCoreApplication::sendEvent`; the floating text is filled synchronously by `enterEvent` (only its display is delayed, and nothing waits for it). The capture harness uses `window.screenshot`, which renders synchronously with `QWidget::grab()`.
3. **Fix at the cause; callers and siblings.** The single cause - `currentValueToText()` returning a number it can only get from the model - is guarded once, which covers `showTextFloat` (the tooltip), `accessibleValueText` (the screen reader) and `currentValueToTextUpdate`. The one override that repeats the dereference, `VolumeKnob::currentValueToText`, is guarded too and has its own RED/GREEN slot (`test-13.log` EXIT=139 / `test-15.log` EXIT=0). `VstPluginKnob::currentValueToText` (`plugins/VstBase/VstPlugin.cpp:892`) reads no model. **Not changed, and open** (a different entry point, outside this finding): `enterValue()` (`FloatModelEditorBase.cpp:607`, `Knob.cpp:554`) and `contextMenuEvent`/`mousePressEvent` still read `model()` unguarded - the class new-p21-166 / new-p21-167 already recorded as open.
4. **No collateral damage.** The guards fire only when `model()` is null, which crashed before; a live editor and a live volume knob are asserted unchanged (`aLiveEditorReportsItsValueText`, `aLiveVolumeKnobStillNamesItsValue`, and the capture harness's `tooltip "Cutoff 440 Hz"` / `screen reader "440 Hz"` in `test-17.log`). Nothing touches save data, project files, tempo maps or any other caller's limits - no limit is added. Everything else in the files, including `accessibleValueText`'s own guard, is untouched.
5. **Verdict evidence.** FIXED, not ALREADY-FIXED: the unguarded dereference was on this branch (pre-fix `FloatModelEditorBase.cpp:658`, crash at `test-1.log`/`test-11.log`), and ALREADY-FIXED applies only to the `accessibleValueText` half (`FloatModelEditorBase.cpp:671`, already guarded on this branch).
6. **Realtime, undo, commands.** GUI thread only: no audio-path function is touched, nothing allocates, locks, waits or logs on a render path. No undo step is involved and no control command is added, so the ControlCommandsSnapshot canary does not move.
7. **GUI artifact.** `test-17.log` EXIT=0 drives the changed entry point (a hover on a real `Knob` via `QEnterEvent`) and captures the resulting state with `window.screenshot`; the two PNGs, their sha256 and the exact strings they show are listed above, and both images were opened and checked this session. This is not a claim about pixels alone: the log records the exact strings the product reports for each control.

## Other findings

- `FloatModelEditorBase::enterValue()` (`src/gui/widgets/FloatModelEditorBase.cpp:607`) and `VolumeKnob::enterValue()` (`src/gui/widgets/Knob.cpp:554`) dereference `model()` without a guard; reached from `mouseDoubleClickEvent` and the context menu's "Set value". Same class, same latent reachability. (Also recorded by the original new-p21-167 lane.)
- `FloatModelEditorBase::contextMenuEvent` (`:203`) and `mousePressEvent` (`:255`) read `model()` unguarded (new-p21-166 already listed them; unchanged here).
- `showTextFloat()` formats "description + space + empty value + unit" for a null-model control, so the tooltip reads `"Pitch  st"` (two spaces). Harmless and only reachable in the state that used to crash; left as it is. The screen-reader text is empty either way.

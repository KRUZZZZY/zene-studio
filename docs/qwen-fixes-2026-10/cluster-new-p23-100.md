FIXED

cluster new-p23-100 — `FloatModelEditorBase::wheelEvent` mishandled non-Alt horizontal wheel events.

## Verdict

FIXED. REAL bug: direction came from `deltaY` alone (`-1` when `deltaY == 0`) and the `deltaX`
fallback was gated on an exact Alt modifier, so any horizontal-only wheel/trackpad scroll
without Alt always stepped the value down regardless of the sign of `deltaX` (and `inverted()`
then flipped that wrong sign).

## Evidence

- `src/gui/widgets/FloatModelEditorBase.cpp:391-405` (before fix):
  `float direction = deltaY > 0 ? 1 : -1;` then `if (modKeys == Qt::AltModifier && deltaY == 0)`
  was the only path consulting `deltaX`. Non-Alt horizontal-only events never reached it.
- Siblings inherit the fix with no `wheelEvent` override: `include/Knob.h:46`
  (`class Knob : public FloatModelEditorBase`), `include/BarModelEditor.h:36`,
  `include/Draggable.h:36`. `Fader` has its own `wheelEvent` (`src/gui/widgets/Fader.cpp:309-313`)
  and is out of scope.
- Deliberately divergent siblings left unchanged: `LcdFloatSpinBox`/`LcdSpinBox` ignore
  horizontal turns (held by `KnobKeyboardTest::horizontalWheelEventIsIgnoredBy*`), and
  `TransportReadouts.cpp:216-218` documents ignoring horizontal scrolls. The same
  `deltaY`-only ternary also exists in `MidiClipView.cpp:660` and `PianoRoll.cpp:4225` —
  noted as follow-ups, not this unit's file.
- Correct unconditional pattern elsewhere: `SampleSelectionView.cpp:284`
  (`angleDelta().y() != 0 ? y : x`) — vertical wins on a diagonal event; the fix follows it.

## Fix

`src/gui/widgets/FloatModelEditorBase.cpp` `wheelEvent`: widen the `deltaY == 0` / `deltaX`
fallback from exact-Alt to all modifiers, keeping `inverted()` applied after it and
`nudge(direction, modKeys)` (exact Shift/Ctrl/Alt step sizing) untouched. A both-zero event
keeps the old default step (`deltaX != 0` guard preserved); the null-model guard at the top
of `wheelEvent` is untouched. Registration: appended the change to the existing
`src/gui/widgets/FloatModelEditorBase.cpp` entry in `tests/upstream-modifications.txt`
(file ends with newline, verified with `od`).

## Regression test

`tests/src/gui/KnobKeyboardTest.cpp`:
- `aHorizontalWheelTurnStepsTheKnobByItsOwnDirection` — `FloatModel(50,0,100,1)` on a real
  `Knob`, `QWheelEvent` via `QApplication::sendEvent`: `QPoint(120,0)` NoModifier → 51;
  `QPoint(-120,0)` → 49; `QPoint(120,0)` inverted → 49; Alt `QPoint(120,0)` → 51 (fine-step
  quirk kept); diagonal `QPoint(-120,120)` → 51 (vertical wins); `QPoint(0,0)` → 49 (old
  default). Deterministic, no sleeps/timing.
- `aHorizontalWheelTurnIsDrawnOnTheKnob` — same turn on a `BarModelEditor` (same inherited
  `wheelEvent`; a `Knob` draws from its embedded pixmap which loads 1x1 in this headless
  suite, `Knob.cpp:140,451`), rendered with `QWidget::render()` into a dark image at 4x:
  shows "horizontal wheel +120: value 6" with the bar filled to 60% (value 6 of 0..10).
  This suite starts no `GuiApplication`, so `window.screenshot` has no main window —
  the same reason the suite's existing `aReplacedPixmapIsDrawnOnTheValueAtItsOwnSize`
  capture uses `QWidget::grab()`.

Screenshot artifact: `knob-horizontal-wheel.png` in the run log folder,
sha256 `80a8d826b7c319dbb6cddd2392b5fc939d973a32e9236644322a717db2fda298` (opened and
inspected this session: label and 60% bar visible). Driver command:
`QWEN_CAPTURE_DIR=<r2 logs> QT_QPA_PLATFORM=offscreen ctest -R KnobKeyboardTest --output-on-failure`
from `build/tests`, EXIT=0 (`test-9-green.log`).

## Commands and EXIT codes

- RED (test added, product untouched):
  `cmake --build build --target KnobKeyboardTest -j4` → EXIT=0 (`build-1.log`);
  `ctest -R KnobKeyboardTest --output-on-failure` from `build/tests` → EXIT=8 (`test-1-red.log`):
  52 passed, 2 failed — `Actual (model.value()): 49 Expected (51.f)` and `Actual: 4 Expected (6.f)`.
- GREEN: `cmake --build build --target KnobKeyboardTest zene -j4` → EXIT=0 (`build-2-green.log`);
  `ctest -R KnobKeyboardTest --output-on-failure` → EXIT=0 (`test-2-green.log`, later `test-9-green.log`).
- Step 4b proof: `git diff -- src/gui/widgets/FloatModelEditorBase.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-8-reverted.log`);
  `ctest -R KnobKeyboardTest` → EXIT=8 (`test-8-reverted.log`, same 49-vs-51 / 4-vs-6 failures);
  `git apply .../logs/fix.patch` EXIT=0; rebuild `KnobKeyboardTest zene` EXIT=0 (`build-9-green.log`);
  `ctest -R KnobKeyboardTest` → EXIT=0 (`test-9-green.log`).
- Sibling family: `cmake --build build --target VcaStripLifetimeTest -j4` EXIT=0 (`build-10-vca.log`);
  `ctest -R VcaStripLifetimeTest --output-on-failure` from `build/tests` → EXIT=0 (`test-12-vca.log`).
  (An earlier `test-11-vca.log` EXIT=97 was the bunny-guard refusing ctest outside `build/tests`;
  rerun from the correct directory passed.)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → EXIT=0, RESULT: PASS, all 9 gates PASS (`feature-1.log`).
- Screenshot capture iterations (all EXIT=0 builds/tests): `build-3-shootfix.log`/`test-3-green.log`,
  `build-4-shootfix.log`/`test-4-green.log`, `build-5.log`/`test-5-green.log`, `build-6.log`/`test-6-green.log`,
  `build-7.log`/`test-7-green.log` — earlier captures were blank/incomplete (plain QWidget, then
  `render()` of the parent, then knob pixmap sized 1x1 offscreen); the final `test-7-green.log`
  capture is the one named above.

## Self-check

- REAL with evidence: `FloatModelEditorBase.cpp:391-405` before fix (quoted above); RED run
  showed 49 where 51 was expected from a positive horizontal turn. Not ALREADY-FIXED
  (the Alt-only gate was present on this branch) and not FALSE-POSITIVE (contract: a
  horizontal-only turn carries its direction in `deltaX`, per `SampleSelectionView.cpp:284`).
- Regression test fails without the fix and passes with it: proven by the 4b revert/re-apply
  cycle (EXIT=8 without, EXIT=0 with). No sleeps, wall-clock timing, or races: events are
  sent synchronously with `QApplication::sendEvent`.
- Fix at the cause, siblings checked: `Knob`/`BarModelEditor`/`Draggable` inherit it;
  `Fader` (own `wheelEvent`), LCD spin boxes (intentionally ignore horizontal), and
  `TransportReadouts` (documented ignore) are consistent or out of scope. The parallel
  ternary in `MidiClipView.cpp:660` / `PianoRoll.cpp:4225` is noted below, not changed.
- No collateral damage: vertical/diagonal/both-zero behavior preserved by construction and
  asserted in the new slot; null-model guard untouched (`VcaStripLifetimeTest` passes);
  no save-format, journal, or registration behavior change beyond the required
  `upstream-modifications.txt` line.
- Realtime/undo/commands: change is in GUI event handling only (`wheelEvent` → existing
  `nudge()` → `incValue()`, no checkpoint added, exactly as before); nothing on the audio
  thread; no new control commands.
- Registration and gates: `feature_check.py` EXIT=0, RESULT: PASS (see `feature-1.log`).
- GUI screenshot: captured via the test's own `QWidget::render()` (this suite has no
  `GuiApplication` for `window.screenshot`), opened and visually verified — bar at 60%
  and value label "6" after the horizontal turn. sha256 recorded above.
- TSan: does not run on this box (per brief); the change is a pure GUI-thread branch
  widening with no shared state, so no new race surface. Verified by code reading.

## Other findings

- `src/gui/clips/MidiClipView.cpp:660` and `src/gui/editors/PianoRoll.cpp:4225` use the same
  `(angleDelta().y() > 0 ? 1 : -1)` ternary with the same `deltaY == 0` flaw; out of this
  unit's file, proposed as a follow-up.
- `src/gui/widgets/Fader.cpp:311` has its own `wheelEvent` with the same ternary; a
  horizontal-only turn there also always decrements. Out of scope for this unit.

FIXED

# Cluster new-p17-75: LCD spin boxes ignore vertical pixel-only wheel events

Branch `bugs/qwen-new-p17-75`. Verdict: REAL, fixed at the cause in both named handlers.

## Verdict evidence

- **The defect.** Before this fix, `src/gui/widgets/LcdSpinBox.cpp:151` (in `LcdSpinBox::wheelEvent`, `:149`)
  ignored every event whose `angleDelta().y()` was zero, and `src/gui/widgets/LcdFloatSpinBox.cpp:235`
  (in `LcdFloatSpinBox::wheelEvent`, `:233`) did the same — even when `pixelDelta().y()` was nonzero.
  A trackpad or high-resolution device that reports vertical scrolling as pixel deltas only
  therefore never moved the value.
- **The Qt contract.** `QWheelEvent::pixelDelta()` "holds the scrolling distance in pixels"
  and, per the Qt 6.12 docs `pixelDelta` example, a widget must branch on it first:
  `if (!numPixels.isNull()) { scrollWithPixels(...); } else if (!numDegrees.isNull()) {...}`.
  The finding's premise is exactly that contract; dropping the event is wrong.
- **Observed on this tree (RED).** With the product unchanged, the new tests fail:
  `pixelWheelStepsIntegerLcdSpinBox` — `'small.isAccepted()' returned FALSE` (the 4px event was
  ignored); `pixelWheelStepsFloatLcdSpinBox` — `Actual 50 / Expected 50.5`; and the capture
  harness left the model at 50 instead of 53 (`test-1-red.log`, `test-2-red.log`, EXIT 8 each).

## Fix

- `src/gui/widgets/LcdSpinBox.cpp:149-175` and `src/gui/widgets/LcdFloatSpinBox.cpp:233-264`:
  an event is ignored only when **both** `angleDelta().y()` and `pixelDelta().y()` are zero.
  - Angle path unchanged: one step per event, direction from `angleDelta().y()` honoring
    `inverted()` (cluster new-p10-189), and it clears any pixel carry.
  - Pixel path: `pixelDelta().y()` (honoring `inverted()`) accumulates into
    `m_pixelWheelRemainder` (`include/LcdSpinBox.h:79`, `include/LcdFloatSpinBox.h:83`),
    stepped at one model step per 10px (`pixelsPerStep`, `:158` / `:246`); a direction
    reversal discards the partial carry. Below threshold the event is accepted but the
    value does not move, so small trackpad gestures are not lost.
  - `LcdFloatSpinBox` keeps its whole/fraction step choice by cursor x, set before either path,
    so pixel events step by the same `getStep()` an angle event would.
- Nothing else changes: the vertical-only rule is preserved (horizontal pixel/angle events are
  still ignored), no loader/save/command/undo/audio change, GUI-thread only.

### Siblings checked (same pattern, deliberately not changed)

- `src/gui/widgets/FloatModelEditorBase.cpp:383-418` (knobs), `src/gui/widgets/Fader.cpp:309-318`,
  `src/gui/widgets/ComboBox.cpp:248-257`, `src/gui/shell/TransportReadouts.cpp:214-220` also read
  `angleDelta()` only. They are outside this finding's named files; `FloatModelEditorBase` even
  accepts and nudges on a zero delta. Noted under "Other findings", not fixed here.

## Regression test

`tests/src/gui/KnobKeyboardTest.cpp` (existing file, registered) plus the capture harness
`tests/src/gui/LcdPixelWheelCaptureTest.cpp` (new).

- `pixelWheelStepsIntegerLcdSpinBox` — 4px accepted, no step; +6px completes one step (51);
  -25px reversal steps two down (49); 10px inverted steps one down (48); horizontal pixel
  ignored, value unchanged.
- `pixelWheelStepsFloatLcdSpinBox` — +10px steps by the model step (50.5), -10px back (50),
  horizontal pixel ignored.
- `floatPixelWheelKeepsThePositionStepChoice` — a shown float box steps by 1 in its whole
  half (51) / by the model step otherwise, proving the position choice survives the pixel path.
- `pixelWheelChangesTheNumberInTheShell` (capture harness) — a real `LcdSpinBox` in the real
  shell, one +30px pixel event, model 50 -> 53, rendered before/after via `window.screenshot`.
- Determinism: constructed `QWheelEvent`s sent with `QCoreApplication::sendEvent`; no sleeps,
  timers or wall-clock reads. The float case's expected step is read from the widget's own
  geometry (`show()` + `processEvents()`), not from timing.
- Registration: `tests/src/gui/LcdPixelWheelCaptureTest.cpp` added to `tests/CMakeLists.txt`
  (with its `QT_QPA_PLATFORM=offscreen` property) and to `tests/all-sources.txt` in recipe
  order; the four inherited product files (`include/LcdSpinBox.h`, `include/LcdFloatSpinBox.h`,
  `src/gui/widgets/LcdSpinBox.cpp`, `src/gui/widgets/LcdFloatSpinBox.cpp`) carry new-p17-75
  reasons in `tests/upstream-modifications.txt`.

## Commands and exit codes

LOGDIR = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-75.r1/logs`. Every command was
redirected to the named log and followed by `; echo EXIT=$?` (unpiped); the code shown is that echo.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (tests only) | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest -j4` | 0 | `build-3.log` |
| RED | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 8 | `test-1-red.log` |
| RED (capture) | `cd build/tests && ctest -R '^LcdPixelWheelCaptureTest$' --output-on-failure` | 8 | `test-2-red.log` |
| GREEN build | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest zene -j4` | 0 | `build-4-green.log` |
| GREEN | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 0 | `test-4-green.log` |
| GREEN (capture) | `cd build/tests && ctest -R '^LcdPixelWheelCaptureTest$' --output-on-failure` | 0 | `test-5-green.log` |
| 4b patch | `git diff -- include/LcdSpinBox.h include/LcdFloatSpinBox.h src/gui/widgets/LcdSpinBox.cpp src/gui/widgets/LcdFloatSpinBox.cpp tests/upstream-modifications.txt > LOGDIR/fix.patch` | 0 | `step4b-clean.log` (`DIFF_EXIT=0`) |
| 4b revert | `git apply -R LOGDIR/fix.patch` | 0 | `step4b-clean.log` (`REVERSE_EXIT=0`) |
| 4b RED build | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest -j4` | 0 | `step4b-clean.log` (`BUILD_RED_EXIT=0`), `build-6-reversed.log` |
| 4b RED test | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 8 | `step4b-clean.log` (`TEST_RED_EXIT=8`), `test-6-red-4b.log` |
| 4b restore | `git apply LOGDIR/fix.patch` | 0 | `step4b-clean.log` (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest zene -j4` | 0 | `step4b-clean.log` (`BUILD_GREEN_EXIT=0`), `build-7-restored.log` |
| 4b GREEN test | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure`; `ctest -R '^LcdPixelWheelCaptureTest$'` | 0; 0 | `step4b-clean.log`, `test-8-green-4b.log`, `test-9-green-4b.log` |
| family | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest MixerModesTest zene -j4`; `ctest -R '^(KnobKeyboardTest\|LcdPixelWheelCaptureTest\|MixerModesTest)$' --output-on-failure` | 0; 0 | `build-8-family.log`; `test-10-family.log` |
| GUI capture run | `cmake --build build --target LcdPixelWheelCaptureTest -j4`; `cd build/tests && QWEN_CAPTURE_DIR=LOGDIR/shots ctest -V -R '^LcdPixelWheelCaptureTest$'` | 0; 0 | `build-9-capture.log`; `test-12-capture2.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (8 rows) | `gates-1.log` |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-75` | see Self-check | `submit-check.log` |

## GUI proof

The harness (`tests/src/gui/LcdPixelWheelCaptureTest.cpp`) starts the real `GuiApplication`,
puts a real `LcdSpinBox` (model 50, range 0-100) in the main window, captures with the product's
`window.screenshot` command, sends one pixel-only `QWheelEvent` (pixelDelta (0,30), angleDelta
(0,0)) to the widget itself, and captures again. Driver:

    cmake --build build --target LcdPixelWheelCaptureTest -j4 > LOGDIR/build-9-capture.log 2>&1; echo EXIT=$?
    cd build/tests && QWEN_CAPTURE_DIR=LOGDIR/shots ctest -V -R '^LcdPixelWheelCaptureTest$' > LOGDIR/test-12-capture2.log 2>&1; echo EXIT=$?

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `shots/lcd-pixel-wheel-before.png` | `b39a879a20fc2c3910143a41a2dbe26e00a7cc407ed9fa13c91b1ec9dd42c8e2` | the LCD reads `50` |
| `shots/lcd-pixel-wheel-after.png` | `02369f123ca0ee57d9c4aac6b3348239f24578bbff1f0b512defdac7a2a9feb8` | after the +30px pixel event the LCD reads `53` (50 + 3 steps of 10px) |

Both were opened and read in this session: before `50`, after `53`, in the Arranger toolbar row.

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** Three times: pre-fix RED
  (`test-1-red.log` EXIT 8, `test-2-red.log` EXIT 8), 4b reversal RED (`test-6-red-4b.log`
  EXIT 8; `step4b-clean.log`: `DIFF_EXIT=0`, `REVERSE_EXIT=0`, `BUILD_RED_EXIT=0`,
  `TEST_RED_EXIT=8`, `APPLY_EXIT=0`, `BUILD_GREEN_EXIT=0`, `TEST_GREEN_EXIT=0`), and GREEN
  (`test-4-green.log`, `test-5-green.log`, `test-8-green-4b.log`, `test-9-green-4b.log`, all EXIT 0).
- **Deterministic.** Constructed events, fixed pixel amounts, no sleeps/timers/wall-clock;
  the one geometry-dependent expectation is read from the shown widget.
- **Fix at the cause, siblings checked.** Both named handlers fixed; the subclass
  `MixerChannelLcdSpinBox` (`include/MixerChannelLcdSpinBox.h:37`) inherits `LcdSpinBox::wheelEvent`
  unchanged, so it gains the pixel path for free. The other angle-only sites listed above are
  different classes outside the finding and are reported, not silently rewritten.
- **No collateral damage.** Angle events still step once per event in the same direction
  (`inverted()` honored in both paths); events with both deltas zero, and horizontal events,
  are still ignored — pinned by the pre-existing `horizontalWheelEventIsIgnoredBy*` cases,
  which pass. No format, command or limit change; the 10px threshold only converts otherwise
  lost motion into steps, and a sub-threshold remainder is state, not a rejection.
- **Realtime/undo/commands.** GUI-thread handlers only; no audio-thread allocation, lock, log
  or wait added; `manualChange()` is emitted exactly when the model value changes, as before
  for angle events; no control command added or altered.
- **Registration and gates.** `feature_check.py` EXIT 0, `RESULT: PASS`, 8 rows
  (`gates-1.log`); `tests/all-sources-reproduce.sh` EXIT 0 (`gate-all-sources2.log`);
  `tests/fork-sources-gate.sh` EXIT 0 (`gate-fork-sources2.log`) after the capture file was
  registered in `tests/all-sources.txt` in recipe order (the gate scans tracked files, so the
  untracked file passed silently before staging — checked explicitly, then re-run staged).
- **Completion check.** `submit_check.py` output recorded in `submit-check.log`; every FAIL
  fixed and every `?` answered here before commit (see that log for the final line).
- **GUI proof.** Before/after `window.screenshot` captures of the driven `LcdSpinBox` reading
  50 then 53 (table above, hashes from `sha256sum` of the files in `LOGDIR/shots/`).

## Other findings

- The same angle-only pattern in `FloatModelEditorBase::wheelEvent`
  (`src/gui/widgets/FloatModelEditorBase.cpp:391`), `Fader::wheelEvent`
  (`src/gui/widgets/Fader.cpp:311`), `ComboBox::wheelEvent` (`src/gui/widgets/ComboBox.cpp:252`)
  and `ReadoutField::wheelEvent` (`src/gui/shell/TransportReadouts.cpp:217`): pixel-only trackpad
  events are mis-stepped or ignored there too. Outside this finding; a follow-up cluster could
  give them the same accumulation (knobs/faders would want a proportional, not discrete, mapping).

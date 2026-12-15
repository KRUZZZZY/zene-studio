FIXED

# Cluster new-p17-75: LCD spin boxes ignore vertical pixel-only wheel events

Branch `bugs/qwen-new-p17-75`. Round 3, after the submit check sent back round 2 because
the proof manifest's screenshot sha256 was mistyped (one character missing; the PNG itself
was unchanged). The screenshots were regenerated and every hash below is copied from
`sha256sum` output. Verdict: REAL, fixed at the cause in both named handlers.

## Verdict evidence

- **The defect.** Before this branch's fix, `LcdSpinBox::wheelEvent` ignored every event whose
  `angleDelta().y()` was zero, and `LcdFloatSpinBox::wheelEvent` did the same, even when
  `pixelDelta().y()` was nonzero. `git show 4801d204a9 -- src/gui/widgets/LcdSpinBox.cpp`
  shows the old line `if (we->angleDelta().y() == 0)` being replaced by the both-deltas test.
  A trackpad that reports vertical scrolling as pixel deltas only therefore never moved the
  value.
- **The Qt contract.** Qt 6.12 `QWheelEvent::pixelDelta`: "This property holds the scrolling
  distance in pixels on screen ... The value should be used directly to scroll content on
  screen", and its example branches on `pixelDelta` first (`if (!numPixels.isNull())
  { scrollWithPixels(numPixels); } else if ...`). Dropping such an event is wrong.
  (qtdocs `qwheelevent.html`, member `pixelDelta`.)
- **The review item - consecutive small inverted events.** Both handlers keep the pixel carry
  in `m_pixelWheelRemainder` (`include/LcdSpinBox.h:79`, `include/LcdFloatSpinBox.h:83`) and
  compare it with the *inversion-adjusted* direction:
  `src/gui/widgets/LcdSpinBox.cpp:167-171` and `src/gui/widgets/LcdFloatSpinBox.cpp:255-259`:
  `const int pixels = ...y() * (inverted() ? -1 : 1); if (m_pixelWheelRemainder * pixels < 0)
  { m_pixelWheelRemainder = 0; } m_pixelWheelRemainder += pixels; steps = ... / 10;`.
  The regression `invertedPixelWheelAccumulatesInBothLcds`
  (`tests/src/gui/KnobKeyboardTest.cpp:832-861`) sends 4px then 6px inverted, asserts 50 after
  the first (below the 10px step) and 49 after the second, then 3px + 8px for 48 (the 1px
  carry survives); it repeats on the float LCD: 50, 49.5, 49.
- **RED this session.** With the product hunks of `f36a110f89` reverse-applied
  (`git apply -R fix.patch`), the focused test fails exactly as the review reported:
  `Actual (integerModel.value()): 50`, `Expected (49): 49`,
  `Loc: [../../tests/src/gui/KnobKeyboardTest.cpp(848)]`, ctest EXIT 8
  (`test-r3-2-red.log`).
- **GREEN this session.** With the hunks restored (`git apply fix.patch`), the same test
  passes, ctest EXIT 0 (`test-r3-3-green.log`), and the whole family passes
  (`test-r3-5-family.log`).

## Fix

- `src/gui/widgets/LcdSpinBox.cpp:149-177` and `src/gui/widgets/LcdFloatSpinBox.cpp:233-265`:
  an event is ignored only when **both** `angleDelta().y()` and `pixelDelta().y()` are zero.
  - Angle path unchanged: one step per event, direction from `angleDelta().y()` honoring
    `inverted()`, and it clears any pixel carry.
  - Pixel path: `pixelDelta().y()` (honoring `inverted()`) accumulates into
    `m_pixelWheelRemainder`, stepped at one model step per 10px (`pixelsPerStep`); a direction
    reversal discards the partial carry. Below the threshold the event is accepted but the
    value does not move, so small trackpad gestures are not lost.
  - `LcdFloatSpinBox` keeps its whole/fraction step choice by cursor x, set before either
    path, so pixel events step by the same `getStep()` an angle event would.
- Nothing else changes: the vertical-only rule is preserved (horizontal events are still
  ignored), no loader/save/command/undo/audio change, GUI-thread only.

### Siblings checked (same pattern, deliberately not changed)

- `src/gui/widgets/FloatModelEditorBase.cpp:383-418` (knobs), `src/gui/widgets/Fader.cpp:309-318`,
  `src/gui/widgets/ComboBox.cpp:248-257`, `src/gui/shell/TransportReadouts.cpp:214-220` also read
  `angleDelta()` only. They are outside this finding's named files and are listed under
  "Other findings", not changed here.
- `MixerChannelLcdSpinBox` (`include/MixerChannelLcdSpinBox.h:37`) inherits
  `LcdSpinBox::wheelEvent`, so it gains the pixel path unchanged.

## Regression test

`tests/src/gui/KnobKeyboardTest.cpp` (existing file, registered) plus the capture harness
`tests/src/gui/LcdPixelWheelCaptureTest.cpp` (new, registered in `tests/CMakeLists.txt` and
`tests/all-sources.txt`).

- `pixelWheelStepsIntegerLcdSpinBox` - 4px accepted, no step; +6px completes one step (51);
  -25px reversal steps two down (49); 10px inverted steps one down (48); horizontal pixel
  ignored, value unchanged.
- `pixelWheelStepsFloatLcdSpinBox` - +10px steps by the model step (50.5), -10px back (50),
  horizontal pixel ignored.
- `invertedPixelWheelAccumulatesInBothLcds` - consecutive small inverted events accumulate
  in the inversion-adjusted direction in both LCDs (see above).
- `floatPixelWheelKeepsThePositionStepChoice` - a shown float box steps by 1 in its whole
  half (51) / by the model step otherwise, proving the position choice survives the pixel path.
- `pixelWheelChangesTheNumberInTheShell` (capture harness) - a real `LcdSpinBox` in the real
  shell, one +30px pixel event, model 50 -> 53, rendered before/after via `window.screenshot`.
- Determinism: constructed `QWheelEvent`s sent synchronously with `QCoreApplication::sendEvent`;
  no sleeps, timers or wall-clock reads. The float case's expected step is read from the
  widget's own geometry (`show()` + `processEvents()`), not from timing.

## Commands and exit codes

LOGDIR = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-75.r3/logs`. Every command was
redirected to the named log and followed by `; echo EXIT=$?` (unpiped); the code shown is that
echo. Earlier rounds' logs lived in the `new-p17-75.r1` and `.r2` folders and are not
re-claimed here; the r3 runs below are this session's evidence.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest -j4` | 0 | `build-r3-1.log` |
| focused test | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 0 | `test-r3-1-knob.log` |
| 4b patch | `git diff 4801d204a9 f36a110f89 -- src/gui/widgets/LcdSpinBox.cpp src/gui/widgets/LcdFloatSpinBox.cpp > LOGDIR/fix.patch` | 0 (`DIFF_EXIT=0`) | - |
| 4b revert | `git apply -R LOGDIR/fix.patch` | 0 (`REVERSE_EXIT=0`) | - |
| 4b RED build | `cmake --build build --target KnobKeyboardTest -j4` | 0 (`BUILD_RED_EXIT=0`) | `build-r3-2-red.log` |
| 4b RED test | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 8 (`TEST_RED_EXIT=8`) | `test-r3-2-red.log` |
| 4b restore | `git apply LOGDIR/fix.patch` | 0 (`APPLY_EXIT=0`) | - |
| 4b GREEN build | `cmake --build build --target KnobKeyboardTest LcdPixelWheelCaptureTest -j4` | 0 (`BUILD_GREEN_EXIT=0`) | `build-r3-3-green.log` |
| 4b GREEN test | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 0 (`TEST_GREEN_EXIT=0`) | `test-r3-3-green.log` |
| GUI capture | `cd build/tests && QWEN_CAPTURE_DIR=LOGDIR/shots ctest -V -R '^LcdPixelWheelCaptureTest$'` | 0 | `test-r3-4-capture.log` |
| family build | `cmake --build build --target MixerModesTest -j4` | 0 | `build-r3-5-family.log` |
| family test | `cd build/tests && ctest -R '^(KnobKeyboardTest\|LcdPixelWheelCaptureTest\|MixerModesTest)$' --output-on-failure` | 0 | `test-r3-5-family.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (8 rows) | `gates-r3-1.log` |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-75` | see Self-check | `submit-check-r3-1.log` |

The 4b patch is taken from the commit range because the product correction was already
committed on the branch (`f36a110f89`) when this session started; for uncommitted work
`git diff -- <product files>` produces the same hunks.

## GUI proof

The harness (`tests/src/gui/LcdPixelWheelCaptureTest.cpp`) starts the real `GuiApplication`,
puts a real `LcdSpinBox` (model 50, range 0-100) in the main window, captures with the
product's `window.screenshot` command, sends one pixel-only `QWheelEvent` (pixelDelta (0,30),
angleDelta (0,0)) to the widget itself, asserts the model is 53 and captures again. Driver:

    cd build/tests && QWEN_CAPTURE_DIR=LOGDIR/shots ctest -V -R '^LcdPixelWheelCaptureTest$' > LOGDIR/test-r3-4-capture.log 2>&1; echo EXIT=$?

The hashes are the output of `sha256sum $LOGDIR/shots/*.png` (saved as `shots-r3.sha256`),
not transcribed by hand:

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `shots/lcd-pixel-wheel-before.png` | `b39a879a20fc2c3910143a41a2dbe26e00a7cc407ed9fa13c91b1ec9dd42c8e2` | the LCD reads `50` |
| `shots/lcd-pixel-wheel-after.png` | `9efe66c18a0383d1019cea5675bc59a7b661cdcdee761e7b93d9652975c4adfd` | after the +30px pixel event the LCD reads `53` |

Both regenerated images were opened and read this session: before `50`, after `53`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED:
  `git apply -R fix.patch` (REVERSE_EXIT=0), build 0, ctest EXIT 8 with
  `Actual 50 / Expected 49` at `KnobKeyboardTest.cpp:848` (`test-r3-2-red.log`). GREEN:
  `git apply fix.patch` (APPLY_EXIT=0), build 0, ctest EXIT 0 (`test-r3-3-green.log`). The
  test pins intermediate values too (50 after 4px, 49 after +6px, 48 after 3+8px), so it
  cannot pass by accident.
- **Proof manifest hashes come from command output.** The round-2 manifest's screenshot
  sha256 was mistyped by one character (a `9` after `101` was lost), which the submit check
  caught even though the PNG was unchanged. In this round both screenshots were regenerated
  (`test-r3-4-capture.log`, EXIT 0) and `proof.json` and the table above use the exact
  `sha256sum` output (`shots-r3.sha256`): before
  `b39a879a20fc2c3910143a41a2dbe26e00a7cc407ed9fa13c91b1ec9dd42c8e2`, after
  `9efe66c18a0383d1019cea5675bc59a7b661cdcdee761e7b93d9652975c4adfd`.
- **The test is deterministic.** Constructed events with fixed pixel amounts, sent
  synchronously; no sleeps, timers, threads or wall-clock reads. The only geometry-dependent
  expectation is read from the shown widget.
- **The fix is at the cause and complete.** Both named handlers fixed (integer and float);
  the carry is compared against the inversion-adjusted direction in both; reversal still
  resets; the angle path still clears the carry. `MixerChannelLcdSpinBox` inherits the
  handler. The other angle-only sites are different classes outside the finding, reported
  under "Other findings".
- **No collateral damage.** Horizontal and zero-delta events are still ignored (pre-existing
  tests pass), angle events still step once per event in the same direction, and no format,
  command, undo or limit changed; a sub-threshold remainder is state, not a rejection.
- **Not an ALREADY-FIXED/FALSE-POSITIVE claim.** The verdict is FIXED: the product correction
  `f36a110f89` was already on the branch when this session started, and this session re-proved
  it red/green against the strengthened regression rather than claiming it without proof.
- **Realtime/undo/commands.** GUI-thread wheel handlers only; no audio-thread allocation, lock,
  log or wait added; `manualChange()` is emitted exactly when the model value changes; no
  control command added or altered.
- **Registration and gates.** `feature_check.py` EXIT 0, `RESULT: PASS`, 8 rows
  (`gates-r3-1.log`).
- **Completion check.** `submit_check.py` output is in `submit-check-r3-1.log`; each FAIL
  was fixed and each `?` item is answered here before the final commit.

## Other findings

- The same angle-only pattern in `FloatModelEditorBase::wheelEvent`
  (`src/gui/widgets/FloatModelEditorBase.cpp:391`), `Fader::wheelEvent`
  (`src/gui/widgets/Fader.cpp:311`), `ComboBox::wheelEvent` (`src/gui/widgets/ComboBox.cpp:252`)
  and `ReadoutField::wheelEvent` (`src/gui/shell/TransportReadouts.cpp:217`): pixel-only trackpad
  events are mis-stepped or ignored there too. Outside this finding; a follow-up cluster could
  give them the same accumulation (knobs/faders would want a proportional, not discrete, mapping).

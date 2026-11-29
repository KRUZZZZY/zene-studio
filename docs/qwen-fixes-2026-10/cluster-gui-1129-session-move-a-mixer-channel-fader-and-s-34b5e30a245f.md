FIXED

# cluster gui-1129-session-move-a-mixer-channel-fader-and-s-34b5e30a245f - Mixer shows no fader value during a drag

## Verdict: REAL

The fader's only live value readout is the shared `SimpleTextFloat` (`Fader::updateTextFloat`, `src/gui/widgets/Fader.cpp:539-552`,
shown from `mousePressEvent` :262-263 and `mouseMoveEvent` :204-205). It is one static widget (`Fader::s_textFloat`,
`Fader.cpp:77,85-88`) built once, a `Qt::ToolTip` window parented to the main window (`src/gui/widgets/SimpleTextFloat.cpp:42`).
Nothing re-targeted it to the window of the fader being dragged, so a fader in a separate top-level window (a popped-out
Mixer) showed its readout stacked relative to the main window, not to the Mixer. The only value left visible in the strip is
the held-peak label, `PeakIndicator` (`src/gui/widgets/PeakIndicator.cpp:74-87`, a dBFS peak, not the gain), which is the
"3.8" / "-inf" the sweep read. Round 2 evidence on the REAL popped-out Mixer, with the fix reversed: the readout's transient
parent is `lmms::gui::MainWindowClassWindow` while the fader lives in `floatingPanel_mixerWindow` (`logs/final-red-test.log`).
`window.screenshot` grabs one widget (`src/gui/ControlCommandsShell.cpp:419`), so it can never show this tool-tip window
(not changed).

## Fix (commit 95f905b3f0)

`SimpleTextFloat::show()` first calls the new private `followWindowOfSource()` (`src/gui/widgets/SimpleTextFloat.cpp:83-107`,
declared in `include/SimpleTextFloat.h:71`): when the float's source (`setSource`, which `Fader::updateTextFloat` already calls
before every show) is a widget, the float's native window gets the source's top-level window as `transientParent`. A source in
the main window gives the same parent as before; non-widget sources or sources without a native window leave behaviour
unchanged. GUI-thread only; no audio-thread code, no control command, no saved data.

## Tests

* `tests/src/gui/MixerMeteringTest.cpp` `draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer` (round 2, the reported workflow):
  pops the REAL Mixer panel out (`Shell::detachPanel("mixer")`), presses and drags the real Master `Fader` with `QTest` mouse
  events, and asserts the readout is visible, reads a dB value, is transient for the Mixer's pop-out window, changes text with the
  drag and hides on release; then docks the Mixer again.
* `tests/src/gui/KnobKeyboardTest.cpp` `simpleTextFloatShowsAboveTheWindowOfItsSource` and `aFaderDragReadsOutAboveItsOwnWindow`
  (round 1, unit level; the composited screenshot code was removed).
All run on APIs that exist on the base (`setSource`, `show`, `Fader`, `Shell::detachPanel`), so with the fix reversed they build and
fail on the behaviour assertion. `tests/src/gui/GuiTestApplication.h` `startGui` now sets `app/configured` only when Qt has a display
(`!hasNoDisplay()`): offscreen runs are unchanged; on a real display the first-run setup dialog otherwise waits for a click forever
(measured: `initTestCase` hit the 300 s watchdog, `logs/gui-xvnc-1.log`).

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-move-a-mixer-channel-fader-and-s-34b5e30a245f.r2/logs)

| Step | Command | EXIT |
|---|---|---|
| 4b patch | `git diff 34b5e30a245f HEAD -- src/gui/widgets/SimpleTextFloat.cpp include/SimpleTextFloat.h > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target KnobKeyboardTest MixerMeteringTest -j4 > final-red-build.log` | 0 |
| 4b RED test | `cd build/tests && ctest -R '^(KnobKeyboardTest\|MixerMeteringTest)$' --output-on-failure > final-red-test.log` | 8: the 3 new slots FAIL (KnobKeyboardTest 39 passed 2 failed; MixerMeteringTest 37 passed 1 failed); the Mixer one: Actual transientParent `MainWindowClassWindow`, Expected `floatingPanel_mixerWindow` |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene KnobKeyboardTest MixerMeteringTest -j4 > final-green-build.log` | 0 |
| 4b GREEN test | same ctest > `final-green-test.log` | 0 (100% tests passed out of 2) |
| GUI harness (real X display) | `DISPLAY=:77 QT_QPA_PLATFORM=xcb ZENE_TEXTFLOAT_SHOT_DIR=<logs> ./MixerMeteringTest draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer` against `Xvnc :77 -extension GLX` (log `gui-xvnc-4.log`) | 0 (3 passed, 0 failed) |
| Gates | `python3 .../feature_check.py <worktree> > feature-check-1.log` | 0, RESULT: PASS (all 8 rows) |

## Screenshots (GUI harness)

`logs/mixer-fader-drag-1.png` and `logs/mixer-fader-drag-2.png` are `QScreen::grabWindow(0)` of the whole real X screen (Xvnc), taken by the
test after the press and after the move of the popped-out Mixer's Master fader, with no compositing of separate grabs. They show the
Mixer in its own window over the main window, the Master fader handle at two positions, and the readout beside the handle:
"Volume: -4.72 dB" first, "Volume: -42.06 dB" after the move. (The "-inf" above each fader is the held-peak label, unrelated to the gain.)

## Unverified

* No window manager is installed here (Xvnc only), so the screenshots prove the readout is drawn and changes during the drag on a
  real display, not that a real WM now stacks it above the Mixer: with no WM the stacking is map order. The WM-dependent part is
  asserted as the Qt transient-parent relationship only, which is what reverts to the main window without the fix.
* The "held peak stays put" in the sweep is the peak-hold design (click to clear, `PeakIndicator::mousePressEvent`); unchanged.
* Local TSan does not run on this box: the change is GUI-thread only (mouse handlers), no shared state.

## Self-check

* ASK 1 (red/green): with the product change reversed `ctest` exits 8 (`final-red-test.log`, the 3 new slots fail); with it applied exit 0 (`final-green-test.log`).
* ASK 2 (deterministic): no timers, sleeps or timeouts in the assertions; events are injected synchronously with `QTest::mousePress/mouseMove/mouseRelease` and the assertions read `QWindow::transientParent()`, the float's label text and `isVisible()` immediately after each call. The only waits (`qWaitForWindowExposed`, `processEvents`) are inside the screenshot path, which runs only when `ZENE_TEXTFLOAT_SHOT_DIR` is set and asserts nothing about timing.
* ASK 3 (complete): every caller of `SimpleTextFloat::show()` goes through the one changed function (`Fader.cpp:135,205,263`, the show-delay timer `SimpleTextFloat.cpp:53`, `PianoRoll.cpp:479`, `FloatModelEditorBase`, `Draggable`, `VstPlugin.cpp:879`); only a widget source triggers the new behaviour, others are unchanged. `hide()` is unchanged.
* ASK 4 (collateral): no save/load, model, command or core code touched; the main-window case keeps the same transient parent; no limit or check added. The test helper change only acts on a real display.
* ASK 5: not applicable, verdict is FIXED.

Delegation: Haiku ran the round-2 builds/tests (the first sequence, the Xvnc runs and the final revert/reapply proof; 4 starts); DeepSeek ran one GUI rebuild/run (its sandbox was read-only for the log folder, so I copied its PNGs and logs into `logs/` and verified their sha256). I read the logs, viewed both screenshots, and checked the failing assertions and exit codes myself.

## Other findings

* `ctest -R Knob` also matches `CarlaKnobCleanupTest`, which is not built in this build tree (Not Run); unrelated.
* `QWidget::setMinimumSize/setMaximumSize` warnings for `/lmms::gui::PositionLine` (negative sizes) appear at startup under xcb; unrelated.

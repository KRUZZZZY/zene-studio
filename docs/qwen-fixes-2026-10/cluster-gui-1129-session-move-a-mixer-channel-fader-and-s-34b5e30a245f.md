FIXED

# cluster gui-1129-session-move-a-mixer-channel-fader-and-s-34b5e30a245f - Mixer shows no fader value during a drag

## Verdict: REAL

The fader's only live value readout is the shared `SimpleTextFloat` (`Fader::updateTextFloat`, `src/gui/widgets/Fader.cpp:539-552`,
shown from `mousePressEvent` :262-263 and `mouseMoveEvent` :204-205). It is one static widget (`Fader::s_textFloat`,
`Fader.cpp:77,85-88`) built once, a `Qt::ToolTip` window parented to the main window (`src/gui/widgets/SimpleTextFloat.cpp:42`).
Nothing ever re-targeted it to the window of the fader being dragged, so a fader in a separate top-level window (a popped-out
Mixer) showed its readout in a window stacked relative to the main window, i.e. under the Mixer. The only value left visible
in the strip is the held-peak label, `PeakIndicator` (`src/gui/widgets/PeakIndicator.cpp:74-87`, a dBFS peak, not the gain),
which is what the sweep saw as "3.8" (evidence screenshot `.../m0-train-56/chunk-14/shot-92.png`: "3.8" above the fader, `CLIP` below).
Luna's root cause matches the code. `window.screenshot` (`src/gui/ControlCommandsShell.cpp:419`) grabs one widget, so it can
never contain the tool-tip window either; that is why the sweep screenshot has no readout even when docked (not changed).

## Fix

`SimpleTextFloat::show()` now first calls the new private `followWindowOfSource()`
(`src/gui/widgets/SimpleTextFloat.cpp:83-107`, declared in `include/SimpleTextFloat.h`): when the float's source
(`setSource`, which `Fader::updateTextFloat` already calls before every show) is a widget, the float's native window gets
the source widget's top-level window as `transientParent`. A source in the main window gives the same parent as before;
sources that are not widgets, or have no native window, leave behaviour unchanged. No audio-thread code, no control command,
no saved data touched. Siblings: the other `SimpleTextFloat` users (`PianoRoll.cpp:476-479`, `FloatModelEditorBase`, `Draggable`,
`VstPlugin.cpp:879`) go through the same `show()`; they either set a widget source (and now follow its window) or none (unchanged).

## Tests (tests/src/gui/KnobKeyboardTest.cpp, existing file; ctest `KnobKeyboardTest`)

* `simpleTextFloatShowsAboveTheWindowOfItsSource`: a float parented to a main window with a source in another top-level
  window must take that window as transient parent, and go back for a source in the main window.
* `aFaderDragReadsOutAboveItsOwnWindow`: drives a real `Fader` in a separate window with `QTest::mousePress/mouseMove/mouseRelease`;
  the readout is visible, stacked above that window, its text changes with the drag, and it hides on release. With
  `ZENE_TEXTFLOAT_SHOT_DIR` set it writes the window with its readout as a PNG.
Both go through APIs that exist on the base (`setSource`, `show`, `Fader`), so with the fix reverted they build and fail on the assertion.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-move-a-mixer-channel-fader-and-s-34b5e30a245f.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (before fix; first test only) | `cmake --build build --target KnobKeyboardTest -j4 > red-build-1.log` | 0 |
| RED test | `cd build/tests; ctest -R '^KnobKeyboardTest$' --output-on-failure > red-test-1.log` | 8 - `FAIL! simpleTextFloatShowsAboveTheWindowOfItsSource ... Compared QObject pointers are not the same`, 39 passed, 1 failed |
| GREEN build | `cmake --build build --target zene KnobKeyboardTest MixerMeteringTest -j4 > green-build-1.log` | 0 |
| GREEN test | `ZENE_TEXTFLOAT_SHOT_DIR=<logs> ctest -R 'Knob\|MixerMetering' > green-test-1.log` | 8 only because `CarlaKnobCleanupTest` was never built ("Not Run"); KnobKeyboardTest, MixerMeteringTest, KnobAccessibleTargetSizingTest, KnobAccessibleNullItemTest Passed |
| 4b revert | `git diff -- src/gui/widgets/SimpleTextFloat.cpp include/SimpleTextFloat.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b RED build / test | `cmake --build build --target KnobKeyboardTest -j4 > red2-build.log` / `ctest -R '^KnobKeyboardTest$' > red2-test.log` | 0 / 8: `aFaderDragReadsOutAboveItsOwnWindow` Actual transientParent `<null>`, Expected popOut window; `simpleTextFloatShowsAboveTheWindowOfItsSource` fails; 39 passed, 2 failed |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build / test | `cmake --build build --target zene KnobKeyboardTest -j4 > green2-build.log` / `ctest -R '^KnobKeyboardTest$' > green2-test.log` | 0 / 0 (direct run `green2-direct.log`: Totals 41 passed, 0 failed) |
| Gates | `python3 .../feature_check.py <worktree> > feature-check-1.log` | 0, RESULT: PASS (all 8 rows PASS) |

Screenshot of the driven interaction (real Fader dragged in a separate window, readout after the move, written by the
test): `logs/fader-drag-readout.png`.

## Unverified

* That a real window manager now stacks the readout above a popped-out Mixer: only the Qt transient-parent relationship
  is asserted (offscreen platform; `raise()` is unsupported there). The visual outcome on X11/Wayland was not run here.
* The sweep's "held peak 3.8 stays put" is the peak-hold design (click to clear, `PeakIndicator::mousePressEvent`); not changed.
* Local TSan does not run on this box: the change is GUI-thread only (mouse handlers), no shared state.

## Self-check

* Real-time: nothing under `src/core`, no audio thread code touched.
* Undo/commands: no command added, no model change, `ControlCommandsSnapshot` untouched.
* Old projects/saved data: no format touched.
* Registration: `src/gui/widgets/SimpleTextFloat.cpp`, `include/SimpleTextFloat.h` and `tests/src/gui/KnobKeyboardTest.cpp` already have entries in `tests/upstream-modifications.txt`; no new product file; `feature_check.py` fork-sources / no-upstream-regression PASS.
* New functions: `followWindowOfSource` has 4 branches (CCN under 10, complexity gate PASS); the test slots and helpers are small (complexity gate PASS).
* No skips (`QSKIP`/`QEXPECT_FAIL`) added.
* ASK 1 (red/green): with the product change reverted `KnobKeyboardTest` exits 8 (`red2-test.log`: both new slots FAIL, 39 passed 2 failed); with it applied exits 0 (`green2-test.log`, direct run 41 passed 0 failed). Initial RED before any fix: exit 8 (`red-test-1.log`).
* ASK 2 (deterministic): no timers, sleeps or timeouts; events are injected synchronously with `QTest::mousePress/mouseMove/mouseRelease` and the assertions read `QWindow::transientParent()`, the float's label text and `isVisible()` right after each call (no `showWithDelay`, whose timers are not used). Offscreen platform, no wall clock.
* ASK 3 (complete): every caller of `SimpleTextFloat::show()` goes through the one changed function (`Fader.cpp:135,205,263`, the show-delay timer (`SimpleTextFloat.cpp:53`), `PianoRoll.cpp:479`, `FloatModelEditorBase`, `Draggable`, `VstPlugin.cpp:879`); only a widget source triggers the new behaviour, others are unchanged. `hide()` is unchanged (it still clears the source).
* ASK 4 (collateral): no save/load, model, command or core code touched; the main-window case keeps the same transient parent; no limit or check added.
* ASK 5: not applicable, verdict is FIXED.

Delegation: Haiku ran the RED build+test, the GREEN build+test and the 4b revert/rebuild/reapply sequence (three starts); I read the logs and checked the failing assertions and exit codes myself.

## Other findings

* `ctest -R Knob` also matches `CarlaKnobCleanupTest`, which is not built in this build tree (Not Run); unrelated.

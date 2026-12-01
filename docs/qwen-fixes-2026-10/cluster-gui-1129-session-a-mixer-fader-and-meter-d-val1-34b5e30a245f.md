FIXED

gui-1129-session-a-mixer-fader-and-meter-d-val1-34b5e30a245f: FIXED

Finding: "Master fader hover readout is suppressed" - hovering the Master fader shows no fader value.
Luna's guess was an application-wide `QEvent::ToolTip` block. That block exists but is not the cause, and it is
off by default. The cause is the mixer's live meter feed, which wrote its own text *over* the fader's tooltip.

## Evidence

Reproduced on this build in the real GUI (private Xvnc screen, control_socket_harness + vncdotool; the driver and
its log are in the run's log folder, `gui-drive.py`): opening MIX, moving the pointer onto the Master fader and
taking a screenshot - `repro-hover-1.png` - shows a tooltip whose first line is

    Pre-fader peak -inf / -inf dB   RMS -inf / -inf dB   GR 0.0 dB   Correlation 1.00

followed by the cue hint. The fader's own value (`Volume: <x> dB`) is nowhere in it. So the finding's symptom is
real; its root cause is not the one it names:

- `src/gui/MainWindow.cpp:261` installs the app-wide filter only when the "tooltips" preference is off:
  `if (ConfigManager::inst()->value("tooltips", "disabled").toInt()) { qApp->installEventFilter(this); }`.
  The default is on (`src/gui/modals/SetupDialog.cpp:100`, `m_tooltips(!value("tooltips","disabled").toInt())`), and
  the probe above shows a tooltip appearing at all, which the block would have prevented.
- `src/gui/widgets/Fader.cpp:554-557` (`modelValueChanged`) is the fader's own readout:
  `setToolTip(getModelValueAsDbString())` -> `tr("Volume: %1 dB")`.
- `src/gui/MixerViewOptions.cpp:441` (before the fix), inside `feedMeter`, replaced it on every meter tick:
  `if (fader->underMouse()) { fader->setToolTip(meterReadout(channel)); }  // only while someone is looking (MX-133)`.
  The tick is the window's 60 fps `periodicUpdate` (`src/gui/MainWindow.cpp:193`, `m_updateTimer.start(1000/60, this)`,
  emitted at `:1826`, connected to `MixerView::updateFaders` at `src/gui/MixerView.cpp:329`, which calls `feedMeter` at
  `:1029`), so with the pointer on the fader the tooltip was the meter line and nothing else - the meter text is also
  what the tooltip keeps after the pointer leaves.

## Fix

`src/gui/MixerViewOptions.cpp:439-444` - the meter line is appended under the fader's readout instead of replacing
it; the value line comes from the fader itself (`Fader::accessibleValueText()`, "the level as a screen reader reads
it": `-6.00 dB`, `-inf dB`), so the two can never disagree:

    if (fader->underMouse()) { fader->setToolTip(fader->accessibleValueText() + QLatin1Char('\n') + meterReadout(channel)); }

No other statement changes. `mixerviewoptions::feedMeter`'s only other caller is `MixerView::updateFaders`
(`src/gui/MixerView.cpp:1029`), and `meterReadout` is used only there. The only other writer of a fader's tooltip is
`Fader::modelValueChanged` (`src/gui/widgets/Fader.cpp:556`), whose text is the same value and unit, so the readout
is correct whether the model or the meter tick wrote it last. Owner and density/meter-mode reconfiguration paths
(`MixerViewOptions::applyToStrip`) do not touch the tooltip and are unchanged.

Realtime, undo and commands: the change is one string assignment in the 60 fps GUI update callback
(`MainWindow::periodicUpdate` -> `MixerView::updateFaders`); nothing on the audio thread, no allocation on a render
path, no undo step, no control command (the `ControlCommandsSnapshot` canary is untouched).

## Regression test

`tests/src/gui/MixerStripFeaturesTest.cpp`, slot `theHoveredFaderKeepsItsValueAboveTheMeterLine` (line 399). It
drives the real application (`guitest::startGui`, the strip the user sees), sets the master volume to -6.00 dB, marks
the fader as the widget under the pointer (`Qt::WA_UnderMouse`, the attribute Qt itself sets on enter - the test
seam), makes one tick of the mixer's feed (`mixerviewoptions::feedMeter`) and then reads both the fader's tooltip and
the text the application's own tooltip path shows for a `QEvent::ToolTip` (`QApplication::sendEvent` + `QToolTip::text`).
It requires the fader's value first (`-6.00 dB`) and the meter line present under it, so it fails if the readout is
replaced *or* removed.

| Path | Expected |
| --- | --- |
| normal: master fader hovered, one meter tick | tooltip starts `-6.00 dB`, contains `Pre-fader peak` (fails before the fix) |
| the same through the app's tooltip path (cue filter) | `QToolTip::text()` starts `-6.00 dB`, contains `Pre-fader peak` |
| meter modes (peak / pre / RMS / VU / LUFS) | `feedMeter` writes the same value line in every mode; `MixerModesTest`, `MixerMeteringTest`, `StripMeterModeTest` pass |
| exhaustion / reconfiguration | no resource is acquired; the view options only change scales and ballistics |
| audio thread | none of this code runs there (GUI timer) |
| platform | `QString`, `QLatin1Char`, no Qt-6-only API; nothing platform-specific |

Commands and exit codes (logs in the run's log folder):

| # | Command | Exit |
| --- | --- | --- |
| 1 | `cmake --build build --target MixerStripFeaturesTest -j4` (red, before the fix) | 0 |
| 2 | `cd build/tests && ctest -R MixerStripFeatures --output-on-failure` (red) | 8 |
| 3 | `cmake --build build --target MixerStripFeaturesTest zene -j4` (green) | 0 |
| 4 | `cd build/tests && ctest -R MixerStripFeatures --output-on-failure` (green) | 0 |
| 5 | `cmake --build build --target MixerMeteringTest MixerModesTest StripMeterModeTest MixerSendsOnFadersTest MixerStripTest -j4` | 0 |
| 6 | `cd build/tests && ctest -R 'MixerStripFeatures\|MixerMetering\|MixerModes\|StripMeterMode\|MixerSendsOnFaders\|MixerStripTest' --output-on-failure` | 0 (6/6) |
| 7 | `cmake --build build --target MixerStripFeaturesTest -j4` and `ctest -R MixerStripFeatures` on the final commit (its only later change to this file is a comment) | 0 / 0 |

Red failure (log `test-2-red.log`, and again in the 4b run `test-6-reverted.log`):

    FAIL!  : MixerStripFeaturesTest::theHoveredFaderKeepsItsValueAboveTheMeterLine() 'fader->toolTip().startsWith(QStringLiteral("-6.00 dB"))' returned FALSE. (Pre-fader peak -inf / -inf dB   RMS -inf / -inf dB   GR 0.0 dB   Correlation 1.00)

## 4b: the test catches the bug

Exact commands (log `proof-reversal.log`), all from the worktree:

    git diff -- src/gui/MixerViewOptions.cpp > <logs>/fix.patch                                  # PATCH_EXIT=0
    git apply -R <logs>/fix.patch                                                                # REVERT_EXIT=0
    cmake --build build --target MixerStripFeaturesTest -j4                                      # BUILD_EXIT=0
    cd build/tests && ctest -R MixerStripFeatures --output-on-failure                             # TEST_EXIT=8  (RED)
    git apply <logs>/fix.patch                                                                   # RESTORE_EXIT=0
    cmake --build build --target MixerStripFeaturesTest zene -j4                                 # BUILD_EXIT=0
    cd build/tests && ctest -R MixerStripFeatures --output-on-failure                             # TEST_EXIT=0  (GREEN)

## GUI harness (src/gui change)

The driven interaction and its result, after the fix, on the rebuilt `build/zene`: open MIX, drag the Master fader
(the cap moves), then rest the pointer on it. The tooltip now reads

    0.00 dB
    Pre-fader peak -inf / -inf dB   RMS -inf / -inf dB   GR 0.0 dB   Correlation 1.00
    Drag or wheel: change. Double-click: type a value. Right-click: more. Shift+F1: how it works.

and after a drag it tracks the value (`-17.09 dB` in `fixed-hover-2.png`).

| Step | Command | Exit |
| --- | --- | --- |
| start | `gui-drive.py start build/zene tests 1600x1000` | 0 |
| open the mixer view | `gui-drive.py click 1485 985` | 0 |
| hover | `gui-drive.py move 291 600` | 0 |
| capture | `gui-drive.py shot fixed-hover-1.png` | 0 |
| drag the cap | `gui-drive.py drag 291 455 291 520` | 0 |
| re-hover and capture | `gui-drive.py move 291 600` ; `gui-drive.py shot fixed-hover-2.png` | 0 / 0 |
| stop | `gui-drive.py stop` | 0 |

Artifacts: `fixed-hover-1.png` (sha256 `edbfa5357443503183adbb2788a1f7e70997e3f5bf71d74b855f504864287fee`),
`fixed-hover-2.png` (sha256 `4a43350b865662e5966c2b80c78b0c49af904d2d229cb34436e429526bd8d177`), and the
before-fix `repro-hover-1.png` for the contrast.

## Gates

`FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 .../qwen/feature_check.py <worktree>` (log `gates-1.log`):

    PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology /
         doc-figures / complexity (no new item in your files) / file-length (no new item in your files)
    RESULT: PASS        GATES_EXIT=0

No new product file and no new test file: `src/gui/MixerViewOptions.cpp` is already registered in
`tests/fork-sources.txt` (line 2430) and the test file already exists, so no manifest line changes.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `TEST_EXIT=8`
  (`test-6-reverted.log`, the failing assertion quoted above). Restored: `TEST_EXIT=0` (`test-7-restored.log`).
  `proof-reversal.log` holds the commands and all their exit codes.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the value it asserts on
  (`m_volumeModel.setValue(std::pow(10.f, -6.f / 20.f))` = -6.00 dB) and uses the documented widget seam
  `Qt::WA_UnderMouse` for "the pointer rests here" (`QWidget::underMouse()` reads that attribute; the same seam
  `KnobKeyboardTest::hoverIsForEnabledControlsAndSizesStay` uses). One explicit `feedMeter` call stands in for the
  view's 60 fps `periodicUpdate` tick, so no timer, event loop or sleep is involved; the tooltip text is read from the
  event the test sends itself.
- **The fix is at the cause and complete.** Every writer of a mixer fader's tooltip was checked: `feedMeter`
  (`src/gui/MixerViewOptions.cpp:441`, fixed) and `Fader::modelValueChanged` (`src/gui/widgets/Fader.cpp:556`,
  already the value line, unchanged). `feedMeter`'s callers: `MixerView::updateFaders` (`src/gui/MixerView.cpp:1029`)
  and the test. Siblings of the changed text: `meterReadout` (unchanged, still the meter numbers) and
  `MixerViewOptions::applyToStrip` (sets scale/ballistics, never the tooltip). The meter modes are covered by
  `MixerModesTest`, `MixerMeteringTest` and `StripMeterModeTest`, all green in the family run.
- **No collateral damage.** The change is tooltip text only: no save/load, project, model or command path is
  touched, so old projects open and render exactly as before and no new limit or check exists that could reject a
  caller. The strip's meter numbers stay (MX-133), now under the value instead of in place of it.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict here; the finding is real, with a different cause than the one
  it names. The code that shows why: `src/gui/MainWindow.cpp:261` (the guessed block is behind the "tooltips off"
  preference, default off) and `src/gui/MixerViewOptions.cpp:441` before the fix (the actual overwrite).

## Other findings

- The fader's floating drag readout (`Fader::s_textFloat`, shown from `Fader::mousePressEvent`/`mouseMoveEvent`,
  `src/gui/widgets/Fader.cpp:204-206`, `:276-277`) did not appear on the screen in this session's WM-less Xvnc
  harness while a `QToolTip` popup did (`repro-drag-mid.png` is a capture taken with the button still held). I did not
  establish the cause (the widget is a `Qt::ToolTip` window parented to the main window, and the widget-level state
  was not observed), so I changed nothing there. With this fix a resting hover gives the value and unit, which is
  what the finding's criterion asks for.
- With tooltips switched off in the preferences (Setup > General > Show tooltips), no tooltip at all is shown; that
  is the documented purpose of `MainWindow::eventFilter`'s block and stays as it is.

FALSE-POSITIVE

Cluster `gui-1203-session-move-a-mixer-channel-fader-and-s-3121c182d6f2`: "Mixer fader gain is not visibly read
out while adjusting" (cited as `src/gui/widgets/PeakIndicator.cpp:89`, tier `gui:needs_context`). The gain readout
is shown while the fader is held, and it changes at every drag step. The sweep's two pictures were taken **after the
button was released**, and the release hides the readout by design; the persistent "3.8" it judged is the channel's
held peak, which is what a peak indicator is for. No product code is changed here.

## What the sweep saw, and why it is not the product

The session (`~/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-62/chunk-14`) recorded, in its own
`events.jsonl` (items 98 and 99):

    gui.py drag 291 870 291 935 ; gui.py shot shot-94.png
    gui.py drag 291 935 291 855 ; gui.py shot shot-95.png

`gui.py drag` is one command that ends with `c.mouseUp(1)` (mouseMove, mouseDown, ten mouseMoves, mouseUp - see
`~/.local/share/zene-bunny-fix/ux-sweep/gui.py`, the `elif cmd == "drag"` branch), and `gui.py shot` is a *separate,
later* command (0.3 s sleep, then a new process connects to the VNC screen and grabs it). Both frames the tester
judged are therefore post-release frames. That is exactly when the readout is gone:

- `src/gui/widgets/Fader.cpp:300-302` (`Fader::mouseReleaseEvent`) ends with `s_textFloat->hide();`.

The crop of `shot-94.png` (made this session, `logs/evidence/strip-94.png`) shows the fader knob moved down, the
peak still reading "3.8" and no readout - precisely what the code below predicts for a released fader.

## The code that shows the gain during the drag

- `src/gui/widgets/Fader.cpp:539-553` `Fader::updateTextFloat()`: takes the shared readout for this fader
  (`s_textFloat->setSource(this)`), sets its text to `getModelValueAsDbString()` (`:544`) - `tr("Volume: %1 dB")`
  at `:559-562` - and places it beside the knob (`:552`).
- `src/gui/widgets/Fader.cpp:204-205` (`mouseMoveEvent`) and `:262-263` (`mousePressEvent`): `updateTextFloat();
  s_textFloat->show();` on every press and every drag step.
- `src/gui/MixerChannelView.cpp:171`: the strip's fader is `new Fader{&mixerChannel->m_volumeModel, ...}`, so that
  text is the channel's fader gain.

## The "3.8" is the held peak, by intent

- `src/gui/MixerChannelView.cpp:181-182`: the strip's `PeakIndicator` is fed by `Fader::peakChanged`.
- `src/gui/widgets/PeakIndicator.cpp:52-62` `updatePeak()` keeps the largest peak seen; `:74-87`
  `updatePeakDisplay()` prints `ampToDbfs(m_peak)` (`:85`), and a left click resets it (`:66-70`). A held-peak
  readout that does not follow the fader is the intended contract of a peak indicator, not a gain display.

## Driven here on this branch

- New test `MixerMeteringTest::draggingTheDockedMixerFaderShowsItsGain`
  (`tests/src/gui/MixerMeteringTest.cpp:1133`), the reported path: the Mixer docked in the main window
  (`masterFader->window() == mainWindow()` is asserted), Master fader pressed at 1/4 of its height, moved to 3/4,
  released. It requires the shared readout to be showing for that fader after the press, to contain "dB", to read a
  **different** string after the move, and to be hidden after the release.
- The existing `draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer` (cluster gui-1129, the harder case - the
  readout must stack above the pop-out window) also passes on this branch.
- A whole-screen grab on a real X display (Xvnc `:79`, xcb) taken by the test **after the press and after the move,
  before the release**: `logs/evidence/shots-popout/mixer-fader-drag-1.png` shows `Volume: -4.72 dB` beside the
  fader knob, `...-2.png` shows `Volume: -42.06 dB` after the move, with the peak still `-inf`. The same test's
  docked variant writes `logs/evidence/shots5/mixer-docked-fader-drag-1.png`, in which the platform renders the
  readout ("Volume: 0.00 dB") while the press is held; the docked panel is too short in a fresh window for the
  fader itself to be inside the grab, which is why the pop-out grab is the readable one.

## Commands and exits (logs in `~/.config/kads/zene/state/runs/gui-1203-...-3121c182d6f2.r1/logs`)

| # | command | log | exit |
|---|---------|-----|------|
| 1 | `cmake --build build --target MixerMeteringTest -j4` (before my test) | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R MixerMeteringTest --output-on-failure` (before my test) | `test-1.log` | 8 (1 pre-existing failure, see Other findings; the gui-1129 pop-out test PASSes) |
| 3 | `QT_QPA_PLATFORM=offscreen ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` (first version of the new test) | `test-2.log` | 0 |
| 4 | `DISPLAY=:78 QT_QPA_PLATFORM=xcb ZENE_TEXTFLOAT_SHOT_DIR=... ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` | `test-4-real-screen.log` | 0 |
| 5 | `cmake --build build --target MixerMeteringTest -j4` (final test) | `build-5.log` | 0 |
| 6 | `QT_QPA_PLATFORM=offscreen ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` | `test-10-offscreen.log` | 0 |
| 7 | `DISPLAY=:79 QT_QPA_PLATFORM=xcb ZENE_TEXTFLOAT_SHOT_DIR=... ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` | `test-11-real-screen.log` | 0 |
| 8 | `cd build/tests && ctest -R MixerMeteringTest --output-on-failure` (whole family) | `test-12-family.log` | 0 |
| 9 | `DISPLAY=:79 QT_QPA_PLATFORM=xcb ZENE_TEXTFLOAT_SHOT_DIR=... ./MixerMeteringTest draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer` | `test-9-popout-real-screen.log` | 0 |
| 10 | **RED**: mutation of `src/gui/widgets/Fader.cpp` that removes the two `s_textFloat->show();` calls (`logs/mutation.patch`), `cmake --build ... MixerMeteringTest -j4` | `build-6-mutation.log` | 0 |
| 11 | **RED**: `QT_QPA_PLATFORM=offscreen ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` | `test-13-mutation-red.log` | **1** (`FAIL! ... 'readout != nullptr'`, `Loc: MixerMeteringTest.cpp(1143)`) |
| 12 | `git checkout -- src/gui/widgets/Fader.cpp` (mutation reverted; `git diff` empty), `cmake --build ... MixerMeteringTest -j4` | `build-7-restored.log` | 0 |
| 13 | **GREEN**: `QT_QPA_PLATFORM=offscreen ./MixerMeteringTest draggingTheDockedMixerFaderShowsItsGain` | `test-14-restored-green.log` | 0 |
| 14 | `cd build/tests && ctest -R MixerMeteringTest --output-on-failure` (whole family, restored) | `test-15-family-restored.log` | 0 |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (all eight gates PASS) |

## Self-check

**ASK 1 - does the new test fail with the product change reverted, and pass with it (exit codes)?**
The verdict is FALSE-POSITIVE, so there is no product change to revert; a revert of the non-test hunks is a no-op.
To show the test is not vacuous it was run against the failure mode the finding describes: a mutation that removes
`updateTextFloat(); s_textFloat->show();` from `Fader::mousePressEvent`/`mouseMoveEvent` (`logs/mutation.patch`).
With it: `test-13-mutation-red.log` **EXIT=1**, `FAIL!  : MixerMeteringTest::draggingTheDockedMixerFaderShowsItsGain()
'readout != nullptr' returned FALSE`, `Loc: [../../tests/src/gui/MixerMeteringTest.cpp(1143)]`. With the file
restored (`git diff -- src/gui/widgets/Fader.cpp` empty): `test-14-restored-green.log` **EXIT=0** (3 passed, 0
failed). The family: `test-15-family-restored.log` **EXIT=0**.

**ASK 2 - is the test deterministic, with no wall-clock timing, sleeps or races?**
Yes. It is driven by `QTest::mousePress`/`mouseMove`/`mouseRelease`, which deliver the events synchronously; there
is no `QTest::qWait`, no sleep, no timer and no thread. The one seam that makes it layout-independent is
`masterFader->resize(masterFader->width(), qMax(120, masterFader->height()))` (`MixerMeteringTest.cpp:1139`): a
docked strip can be clipped to a few pixels of fader in a fresh window, and the drag needs travel, so the test gives
the fader 120 px before the drag. The readout is found by `readoutShowingFor(fader)` (the shared
`SimpleTextFloat` whose `source()` is that fader and which is visible), not by "the first top-level widget". The
real-screen grab only runs when `ZENE_TEXTFLOAT_SHOT_DIR` is set and is not part of the assertions.

**ASK 3 - is the fix at the cause and complete (callers and siblings checked)?**
There is no fix; the behaviour is already correct on both fader paths. Both are now driven: the docked Mixer
(`draggingTheDockedMixerFaderShowsItsGain`, new) and the popped-out Mixer
(`draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer`, existing, PASS). The shared readout's other user,
`FloatModelEditorBase` (knobs, `FloatModelEditorBase.cpp:108-165`, `showTextFloat`), is untouched and its test
(`KnobKeyboardTest`) is untouched. `PeakIndicator` is not changed either: `updatePeak`/`updatePeakDisplay` keep
their meaning, and the existing `anInfiniteChannelPeakDoesNotLatchTheStripMeter` test keeps passing in
`test-15-family-restored.log`.

**ASK 4 - no collateral damage: old projects and saved data, and no new limit that hits other callers?**
No product file is touched: `git diff --stat` for this branch is `tests/src/gui/MixerMeteringTest.cpp` and this
report only. Nothing about project, preset or config data changes, and no limit or check was added to product code.

**ASK 5 - for FALSE-POSITIVE, the code or intended contract that shows it.**
- Gain readout shown during the drag: `src/gui/widgets/Fader.cpp:204-205`, `:262-263`, `:539-553`.
- Readout hidden on release, i.e. after the sweep's `drag` command had finished: `src/gui/widgets/Fader.cpp:302`.
- The persistent number is a held peak by intent: `src/gui/MixerChannelView.cpp:181-182`,
  `src/gui/widgets/PeakIndicator.cpp:52-62`, `:74-87`.

## Other findings

- When the family was first run on this branch (`test-1.log`, before the new test existed),
  `MixerMeteringTest::speakMeterReportsTheFocusedChannelAndMasterLufs` failed with
  `'std::isfinite(expectedLufs)' returned FALSE` (`MixerMeteringTest.cpp(651)`). Every later run of the same binary
  (`test-12-family.log`, `test-15-family-restored.log`) passes it. It looks input/environment dependent (the LUFS
  tap's short-term window on this box); it is unrelated to this finding and was not touched.
- The docked Mixer panel in a freshly started window is too shallow for a channel strip: the fader is clipped out of
  view until the panel is made taller (visible in `logs/evidence/shots5/mixer-fader-drag-1.png`). That is a layout
  question of its own, not the readout, and is not changed here.

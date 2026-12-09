FIXED

gui-1201-session-a-mixer-fader-and-meter-d-val1-005dcb217181: FIXED (the fader claim is a false positive; the
unit-less number the sweep read as the fader's value was real and is fixed)

## Verdict and evidence

Finding: "Master fader readout disappears when dragging ends" (D-VAL1, ugly). Luna's root cause - "hidden
unconditionally on release, no persistent inline value" - describes intended behaviour, not a defect, and the fader
does give a readout with a unit on both surfaces the check names:

- Drag: `src/gui/widgets/Fader.cpp:204-205` (move) and `:262-263` (press) fill and show the shared readout with
  `getModelValueAsDbString()` (`:559-562`, `Volume: %1 dB`); `:302` hides it on release (the same transient label every
  knob uses). The gui-1129 test `draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer`
  (`tests/src/gui/MixerMeteringTest.cpp`) already holds that readout.
- Hover: `Fader::modelValueChanged` (`Fader.cpp:554-557`) keeps the tooltip at the dB text, and the live meter feed no
  longer replaces it (gui-1129 fix, report `cluster-gui-1129-session-a-mixer-fader-and-meter-d-val1-34b5e30a245f.md`,
  test `MixerStripFeaturesTest::theHoveredFaderKeepsItsValueAboveTheMeterLine`, `MixerStripFeaturesTest.cpp:465`).

What the sweep actually saw. I opened its screenshots (`.../ux-sweep/session/runs/m0-train-57/chunk-14/shot-104.png`
and `shot-106.png`): the Master strip shows a bare "3.8" between the routing icons and the fader, and the sweep's
own words are "the 3.8 text above it did not change". That label is `PeakIndicator` (`MixerChannelView.cpp:181`,
`:218`), the held peak in dBFS, written as `QString::number(dbfs, 'f', 1)` with no unit and no tooltip
(`src/gui/widgets/PeakIndicator.cpp:74-88` before the fix). It sits directly above the fader and was read as the
fader's value, so the expectation "a value without unit (ugly)" is real for that number. The sweep's screenshots are
taken after the gesture, so the transient drag label is gone in them by construction; they cannot show the drag
readout either way. I could not capture the tooltip or the drag label in this offscreen session (see Unverified).

## Fix

`src/gui/widgets/PeakIndicator.cpp:74-93` (`updatePeakDisplay`): after setting the text, set the tooltip to
`Peak level: <text> dBFS (click to reset)`. The visible text is untouched (existing tests assert "-6.0", "6.0",
"-inf" and keep passing), so layout and the 100 px strip do not change. The tooltip is rewritten wherever the text
is (`updatePeak`, `resetPeakToMinusInf`, the constructor), so it never disagrees with the number. Siblings checked:
the only `PeakIndicator` user is `MixerChannelView` (`:181-182`, `:218`, `:774`); Fader tooltip and drag label are not
touched.

Realtime/undo/commands: GUI-thread QLabel text only (called from the 60 fps GUI update and a mouse press); nothing on
the audio thread, no undo step, no control command. Saved projects are unaffected (a tooltip is not persisted).

## Regression test

`tests/src/gui/MixerMeteringTest.cpp` slot `thePeakNumberBesideTheFaderNamesItsUnitOnHover`: a `PeakIndicator`
(existing API only) must have a tooltip with "dBFS" and "-inf" initially, "6.0 dBFS" after `updatePeak(2.0f)` while
`text()` stays "6.0", and "-inf dBFS" after `resetPeakToMinusInf()`. No timers, sleeps or threads; the value is
injected. Test paths: normal (finite peak), exhaustion/reset (-inf), reconfiguration (peak raised then reset);
audio thread none; platform: `QString::arg`/`contains`, no Qt-6-only API.

## Commands and exit codes

LOG=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-a-mixer-fader-and-meter-d-val1-005dcb217181.r1/logs

| what | command | exit |
|---|---|---|
| GREEN build | `cmake --build build --target zene MixerMeteringTest -j4 > $LOG/build-1-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ./MixerMeteringTest thePeakNumberBesideTheFaderNamesItsUnitOnHover > $LOG/test-1-green.log 2>&1` | 0 (3 passed) |
| family | `cd build/tests && ctest -R MixerMeteringTest --output-on-failure > $LOG/test-2-family.log 2>&1` | 0 (1/1) |
| 4b write+revert | `git diff -- src/gui/widgets/PeakIndicator.cpp > $LOG/fix.patch && git apply -R $LOG/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target MixerMeteringTest -j4 > $LOG/build-2-red.log 2>&1` | 0 |
| 4b RED run | same slot `> $LOG/test-3-red.log 2>&1` | 1 (`MixerMeteringTest.cpp(1071)`: `'indicator.toolTip().contains(QStringLiteral("dBFS"))' returned FALSE`; 2 passed, 1 failed) |
| 4b restore | `git apply $LOG/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene MixerMeteringTest -j4 > $LOG/build-3-green.log 2>&1` | 0 |
| 4b GREEN run | same slot `> $LOG/test-4-green.log 2>&1` | 0 (3 passed) |
| GUI harness (real binary, control socket) | `cd tests && QT_QPA_PLATFORM=offscreen python3 $LOG/gui-drive.py ../build/zene $LOG/gui > $LOG/gui-drive-1.log 2>&1` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-1.log 2>&1` | 0 (`RESULT: PASS`, eight rows) |

Screenshot: `$LOG/gui/master-strip-peak.png`, sha256 `36d60b1ab64396404b6595291a157fc4bd2e8b799b370f6aa2dbf07bf3c32295`:
the real `zene`, MIX view, master driven to -6.00 dB through `mixer.set_volume` (read back 0.5011870265007019).

## Round 2: the hover itself, captured

Round 1's screenshot (`window.screenshot` of the MIX view) could not show a tooltip: the control surface has no hover
or tooltip command, and no pointer-injection command (see the driver's note). Round 2 drives the hover on the real
strip instead, in `MixerMeteringTest::hoveringTheMasterStripsPeakNumberShowsItsUnit` (`tests/src/gui/MixerMeteringTest.cpp`):
it takes the real MIX view's master strip (`getGUI()->mixerView()->channelView(0)`), feeds its fader a +6.0 dBFS
peak (`setPeak_L(2.0f)`, the indicator reads "6.0"), delivers the `QEvent::ToolTip` Qt sends when the pointer rests on
the label to that strip's own `PeakIndicator`, and requires `QToolTip::text()` to contain `6.0 dBFS`. Without the
fix the tooltip is empty and it fails through that behaviour assertion (no helper of the fix is called).

With `MIXER_PEAK_PROOF_PNG` set it writes `$LOG/gui/peak-tooltip.png` (sha256
`84a2cb1fe5785398985fee39406ec28579407191c2d19455f91c0e7bbd1ddb95`): the master strip as drawn (left, "6.0" above
the fader) next to the tooltip label Qt built for that hover, reading "Peak level: 6.0 dBFS (click to reset)". I opened
the image and it shows exactly that. The tooltip is a grab of Qt's own tip label (class QTipLabel): the offscreen
platform has no active window, so the label is built, sized and filled but not mapped; the capture therefore is the
label rendered next to the strip, not a desktop screenshot with the tooltip floating over it. Tooltip fade is
switched off in the test while it runs and restored.

| what | command | exit |
|---|---|---|
| GREEN build | `cmake --build build --target zene MixerMeteringTest -j4 > $LOG/build-11-green.log 2>&1` | 0 |
| GREEN run (both slots) | `cd build/tests && ./MixerMeteringTest hoveringTheMasterStripsPeakNumberShowsItsUnit thePeakNumberBesideTheFaderNamesItsUnitOnHover > $LOG/test-11-green.log 2>&1` | 0 (4 passed incl. init/cleanup) |
| family | `cd build/tests && ctest -R MixerMeteringTest --output-on-failure > $LOG/test-12-family.log 2>&1` | 0 |
| 4b revert | `git apply -R $LOG/fix.patch` (the product hunk of `206065582b`, 624 bytes) | 0 |
| 4b RED build | `cmake --build build --target MixerMeteringTest -j4 > $LOG/build-12-red.log 2>&1` | 0 |
| 4b RED run | same two slots `> $LOG/test-13-red.log 2>&1` | 2 (`MixerMeteringTest.cpp(1130)` `QToolTip::text().contains("6.0 dBFS")` returned FALSE; `(1103)` `toolTip().contains("dBFS")` returned FALSE; 2 failed) |
| 4b restore | `git apply $LOG/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene MixerMeteringTest -j4 > $LOG/build-13-green.log 2>&1` | 0 |
| 4b GREEN run | same two slots `> $LOG/test-14-green.log 2>&1` | 0 (4 passed) |
| proof image | `cd build/tests && MIXER_PEAK_PROOF_PNG=$LOG/gui/peak-tooltip.png ./MixerMeteringTest hoveringTheMasterStripsPeakNumberShowsItsUnit > $LOG/test-15-proof.log 2>&1` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-1.log 2>&1` | 0 (`RESULT: PASS`) |

(Here LOG is the r2 folder `.../gui-1201-session-a-mixer-fader-and-meter-d-val1-005dcb217181.r2/logs`; the round-1
commands above used the r1 folder.) Two of Haiku's runs typed a slot name wrong and exited 1 ("Function not found");
they were rerun with the right names and are not counted above.


## Unverified

The sweep's drag label could not be rendered offscreen here. The tooltip image is the tip label rendered beside the
strip (not mapped on a desktop), see Round 2.
The "3.8" in the sweep is identified as the PeakIndicator from the screenshots and the code, not from a log.

## Self-check

1. Red/green: reverted fix fails (exit 1, assertion above), restored passes (exit 0), `test-3-red.log` / `test-4-green.log`.
2. Deterministic: values injected via `updatePeak`/`resetPeakToMinusInf`; no timing.
3. Cause and siblings: the only producer of that text is `updatePeakDisplay`; one `PeakIndicator` caller.
4. No collateral: visible text identical; existing `anInfinitePeakDoesNotLatchTheIndicator` and strip test pass (family run exit 0).
5. Realtime/undo/commands: none touched.

## Other findings

- The sweep's check reads the fader value through screenshots taken after the gesture, so the transient drag label
  is invisible to it by design; a fader drag check would need a capture mid-drag.

Delegation: Haiku ran the green build/test, the family ctest and the full 4b revert/rebuild/restore cycle (round 1
and again in round 2, logs checked by me); I wrote the fix, test, GUI driver, gates run and this report.

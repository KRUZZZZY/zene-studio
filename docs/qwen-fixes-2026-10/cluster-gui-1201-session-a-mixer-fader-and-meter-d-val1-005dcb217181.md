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

## Unverified

The control surface has no pointer-injection or tooltip command, so no screenshot shows the tooltip, and the sweep's
drag label could not be rendered offscreen here; the tooltip text is proven by the widget test, not by a capture.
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

Delegation: Haiku ran the green build/test, the family ctest and the full 4b revert/rebuild/restore cycle (one
session, logs checked by me); I wrote the fix, test, GUI driver, gates run and this report.

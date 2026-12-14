FALSE-POSITIVE

# cluster gui-1202-session-move-a-mixer-channel-fader-and-s-6df5d524a1d5 - the "3.8" beside the fader is a peak hold

## Verdict: FALSE-POSITIVE

The sweep read the wrong widget. The number it watched (`3.8`) is the strip's peak hold (`PeakIndicator`), not the
fader's gain, and the fader's own gain readout is a separate widget that does change with the drag - on this branch,
including in the detached Mixer the sweep used. No product code is changed by this report.

## What the sweep saw, and what each part is

1. `3.8` is the strip's `PeakIndicator`. `src/gui/MixerChannelView.cpp:181-182` creates it and connects it to
   `Fader::peakChanged` (the metered peak), and `:218-219` puts it directly above the fader - which is why it reads as
   "the fader value". Its contract is a hold: `src/gui/widgets/PeakIndicator.cpp:52-62` only ever raises `m_peak`, and
   `:66-72` clears it on a click. `:74-87` formats it as dBFS with one decimal, so `3.8` is a held peak of +3.8 dBFS
   (`anInfinitePeakDoesNotLatchTheIndicator` reads `6.0` for a peak of 2.0, `logs/test-2.log`). Moving the fader does
   not change a held peak; that is the meter's design, not the gain's.
2. The fader's gain readout is the shared `SimpleTextFloat`: `src/gui/widgets/Fader.cpp:539-552` sets
   `"Volume: <gain> dB"`, `:204-205` (drag) and `:262-263` (press) show it, `:302` hides it on release. `:541` also
   tells the float which widget owns it, so `src/gui/widgets/SimpleTextFloat.cpp:83-106` can stack it above that
   widget's top-level window - the gui-1129 fix (`95f905b3f0`, an ancestor of HEAD, `logs/evidence-1.log`), which is
   exactly the detached-Mixer case the sweep used.
3. The value readout cannot appear in the sweep's captures at all: `window.screenshot` grabs one widget
   (`src/gui/ControlCommandsShell.cpp:419`, `target->grab()`), and the readout is a separate top-level tool-tip
   window. Post-release it is hidden by design (`Fader.cpp:302`), so the only number left inside a strip grab is the
   peak hold.
4. The second half of the expected use - "the channel's level meter moves while audio plays" - is the same peak path,
   fed per tick by `src/gui/MixerView.cpp:1031-1062` (`setPeak_L/setPeak_R` from the channel's peak), and it does
   move: `anInfiniteChannelPeakDoesNotLatchTheStripMeter` feeds 0.5 then 0.8 and reads `-6.0` then `-1.9`
   (`logs/test-2.log`, exit 0). The sweep itself says the kick was too short to capture movement, so it establishes no
   defect there either.

The expected use is therefore met on this HEAD: the gain readout changes with the drag (`Fader.cpp:204-205`), and in a
popped-out Mixer it is stacked above the Mixer's window (`SimpleTextFloat.cpp:83-106`). The report's own repro - "the
held peak remains 3.8 and no meter movement is captured" - describes the peak hold working and a capture that cannot
show the float.

## Evidence (run in this session, at HEAD 4a2f1a27cf196c65801af89d6d1424505347c446)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build the area's test target | `cmake --build build --target MixerMeteringTest -j4` | 0 | `logs/build-1.log` |
| the area's ctest family | `cd build/tests && ctest -R '^MixerMeteringTest$' --output-on-failure` | 0 (1/1 passed, 5.45 s) | `logs/test-1.log` |
| the slots that hold the reported workflow | `cd build/tests && ./MixerMeteringTest draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer anInfinitePeakDoesNotLatchTheIndicator anInfiniteChannelPeakDoesNotLatchTheStripMeter` | 0 (5 passed, 0 failed) | `logs/test-2.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (RESULT: PASS, 8/8) | `logs/gates-1.log` |
| code references above | `git merge-base --is-ancestor 95f905b3f0 HEAD` and `nl -ba` of each cited range | 0 | `logs/evidence-1.log` |

`draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer` (the gui-1129 regression test, `tests/src/gui/MixerMeteringTest.cpp:1098`)
pops the real Mixer out, presses and drags the real Master fader with `QTest` mouse events and asserts the readout is
visible, reads a dB value, is transient for the Mixer's window, changes its text with the move and hides on release.
It passes here (PASS line in `logs/test-2.log`), so the workflow the sweep drove has a working, tested readout on this
branch.

## Fix

None. The label behaves as designed (`PeakIndicator.cpp:52-72`), the gain readout exists and changes with the drag
(`Fader.cpp:204-205,262-263,539-552`), and the detached-Mixer part was fixed on this branch before this job by
`95f905b3f0` (gui-1129). Changing the peak hold to follow the fader would break its contract, and adding a second
permanent gain label is a design change, not a bug fix.

## Self-check

* ASK "The regression test FAILS with your product change reverted and PASSES with it (exit codes)": not applicable -
  there is no product change in this report (`git diff` against the base lists only this file). The test that holds the
  reported workflow is the existing `draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer`; I ran it here and it
  passes (exit 0, `logs/test-2.log`). Its red half belongs to gui-1129, which recorded it with the fix reversed.
* ASK "The test is deterministic": that test injects `QTest::mousePress/mouseMove/mouseRelease` synchronously and reads
  `windowHandle()->transientParent()`, the label text and `isVisible()` immediately; no sleeps or timers guard any
  assertion (the only waits sit in the screenshot path, which is off unless `ZENE_TEXTFLOAT_SHOT_DIR` is set). The
  meter test drives `MixerView::updateFaders` directly via `QMetaObject::invokeMethod` (`tick()`,
  `tests/src/gui/MixerMeteringTest.cpp:146-150`) instead of waiting for the 60 Hz timer.
* ASK "The fix is at the cause and complete": no fix. The peak path's callers were read and are consistent:
  `Fader::setPeak` (`src/gui/widgets/Fader.cpp:495-517`) is the only emitter of `peakChanged`, and its consumers are
  `MixerChannelView.cpp:182` and the test spy; the gain path's only callers are `Fader.cpp:134` (construction),
  `:204`, `:262`.
* ASK "No collateral damage": no product file, limit or save format is touched.
* ASK "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it": `src/gui/MixerChannelView.cpp:181-182` and `:218-219` (the label is the peak indicator, above the fader);
  `src/gui/widgets/PeakIndicator.cpp:52-62` and `:66-72` (holds, click clears); `:74-87` (dBFS, one decimal);
  `src/gui/widgets/Fader.cpp:204-205,262-263,302,539-552` (the real gain readout, shown on press/drag, hidden on
  release); `src/gui/widgets/SimpleTextFloat.cpp:83-106` (the readout stacks over the dragged fader's window, commit
  `95f905b3f0`, ancestor of HEAD - `logs/evidence-1.log`); `src/gui/widgets/PeakIndicator.cpp` contract and the
  passing meter tests in `logs/test-2.log`.

## Other findings

* `window.screenshot` (`src/gui/ControlCommandsShell.cpp:419`) only grabs a single widget, so no sweep capture can ever
  show the fader's transient value float. That is a capture-API limitation; I did not change it.
* Local TSan does not run on this box; nothing in this report touches threading.

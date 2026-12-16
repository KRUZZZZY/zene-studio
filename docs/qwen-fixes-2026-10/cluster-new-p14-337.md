FIXED

# cluster new-p14-337: timeline painting divides by zero below one pixel per bar

## Verdict evidence
- REAL. `src/gui/editors/TimeLineWidget.cpp:224` (before the fix) computes
  `m_xOffset - ((static_cast<int>(m_begin * m_ppb) / TimePos::ticksPerBar()) % static_cast<int>(m_ppb))`:
  for `0 <= m_ppb < 1` the cast divisor is 0, i.e. integer modulo by zero (SIGFPE).
- Both entry points stored any value: the constructor `m_ppb{ppb}`
  (`src/gui/editors/TimeLineWidget.cpp:101`) and `setPixelsPerBar`
  (`include/TimeLineWidget.h:150`) had no lower bound. A modulo-only fix would
  still hang: `src/gui/editors/TimeLineWidget.cpp:232`
  (`while (barLabelInterval * m_ppb < labelRoom)`) and `:234`
  (`for (int i = 0; x + i * m_ppb < width(); ++i)`) step by `m_ppb`, and
  `getClickedTime` (`:373`) divides by it. The existing guard at `:229`
  (`width() / std::max(m_ppb, 1.f)`) shows the sub-1 case was contemplated but
  line 224 was missed.
- Latent, not UI-reachable today: all four shipped editors clamp to >= 1
  (`SongEditor.cpp:86` `MIN_PIXELS_PER_BAR = 4`; `PatternEditor.cpp:275`
  `setPixelsPerBar(std::max(1, ppb))`; PianoRoll/Automation minimums 24 px/bar),
  so the crash needs direct construction or a future caller. The red test
  below confirms the crash deterministically (child `CrashExit`).

## Fix
- `include/TimeLineWidget.h`: `setPixelsPerBar` rejects `ppb < 1.f` (keeps the
  previous valid value) and `m_ppb` defaults to `1.f`, mirroring the
  StepRecorderWidget precedent (`src/gui/editors/StepRecorderWidget.cpp:56`,
  cluster new-p16-242). Every shipped caller passes >= 4, so no legitimate
  caller is rejected.
- `src/gui/editors/TimeLineWidget.cpp`: the constructor routes its argument
  through the guarded setter instead of storing it raw.
- Alignment: the first bar line at line 224 must stay on the `markerX` grid
  (`include/TimeLineWidget.h:160`). Values >= 1 are untouched, so the modulo
  arithmetic and alignment are exactly as before; a sub-1 value now keeps the
  previous valid scale, so paint and `markerX` stay consistent. Pinned by
  `TimeLineWidgetTest::barLinesAlignWithMarkerX` (one bar = 4 px at the
  shipped minimum zoom, unchanged after a rejected `setPixelsPerBar(0.5f)`).

## Commands (round-1 logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-337.r1/logs; round-2 logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-337.r2/logs)
- RED (test before fix): `cmake --build build --target TimeLineWidgetTest -j4`
  (build-1.log) EXIT=0; `cd build/tests && ctest -R TimeLineWidgetTest
  --output-on-failure` (test-1.log) EXIT=8: both paint cases fail
  (`CrashExit` / did-not-finish). Note: test-1's alignment case also failed
  on a wrong expectation of mine — `markerX` is `(t - m_begin) * ppb /
  ticksPerBar` in int arithmetic, so at 16 px/bar one bar is 0 px; the final
  test pins the shipped 4 px/bar minimum instead (see test-5 red below).
- GREEN: build-2..4/test-2..4 iterations; final family run (test-9.log,
  EXIT=0): TimeLineWidgetTest, NStateButtonActivationTest,
  StepRecorderWidgetTest, ArrangerTimelineTest, ArrangerTakePunchTest,
  ArrangerOverlaysVideoLaneTest all pass (6/6).
- 4b prove (final test): `git diff -- src/gui/editors/TimeLineWidget.cpp
  include/TimeLineWidget.h > fix.patch` EXIT=0; `git apply -R fix.patch`
  EXIT=0; rebuild (build-10.log) EXIT=0; ctest (test-10.log) EXIT=8
  (`CrashExit` on both paint cases, markerX spacing 0). `git apply fix.patch`
  EXIT=0; rebuild (build-11.log) EXIT=0; ctest (test-11.log) EXIT=0.
  An earlier 4b pass (build-5/test-5, build-6/test-6) is in the logs too;
  the 60 s child watchdog (raised from 5 s after two loaded-box timeouts in
  test-7/test-8, where the child was merely slow to boot Engine, not hung)
  is the only later test change, and the final red above uses the final test.
- 4b re-verified on the committed tree (this session):
  `git apply -R fix.patch` EXIT=0; `cmake --build build --target
  TimeLineWidgetTest -j4` (build-14.log) EXIT=0; `ctest -R TimeLineWidgetTest
  --output-on-failure` from build/tests (test-14.log) EXIT=8 (`CrashExit`
  on both paint cases, markerX spacing 0 vs expected 4). `git apply
  fix.patch` EXIT=0; rebuild (build-15.log) EXIT=0; ctest (test-15.log)
  EXIT=0. Family re-run (test-16.log) EXIT=0: TimeLineWidgetTest,
  NStateButtonActivationTest, StepRecorderWidgetTest, ArrangerTimelineTest,
  ArrangerTakePunchTest, ArrangerOverlaysVideoLaneTest (6/6). `zene`
  rebuilt (build-16.log) EXIT=0.
- Round 2 (reviewer: the round-1 full-app screenshot only showed the
  shipped 4 px/bar state and never supplied a sub-1 scale, so it proved
  nothing about the rejection). The product guard and the regression tests
  are unchanged; a widget-level capture mode was added to the existing
  `TimeLineWidgetTest` binary (`--capture-sub-ppb <png>`,
  `captureSubPpbRejected` in tests/src/gui/TimeLineWidgetTest.cpp): it
  constructs a ruler at a valid 16 px/bar, prints the one-bar `markerX`
  spacing, calls `setPixelsPerBar(0.5f)`, prints the spacing again, fails
  (exit 1) unless the spacing is unchanged, renders the ruler to PNG.
  `cmake --build build --target TimeLineWidgetTest -j4` (r2 build-1.log)
  EXIT=0; `./build/tests/TimeLineWidgetTest --capture-sub-ppb
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-337.r2/logs/timeline-sub-ppb-rejected.png`
  (r2 capture-2.log, regenerated from the final rebuilt binary) EXIT=0,
  printing `spacing before setPixelsPerBar(0.5f): 16 px/bar` and
  `spacing after setPixelsPerBar(0.5f): 16 px/bar`. The PNG was opened and
  inspected this session: bar lines every 16 px, labels 1, 5, 9 ... 37 —
  i.e. the ruler painted at the pre-call 16 px/bar scale after the sub-1
  call was rejected. sha256
  0506021e13b86c3abbb281c39cf11e4a6caf330fa8d729025d9c002a52deb2e4.
  `arrangement.zoom` was deliberately not used for this capture: SongEditor
  clamps zoom to >= 4 px/bar before it reaches the widget, so the shipped
  UI cannot supply a sub-1 scale; the widget setter is the entry point the
  fix guards. The round-1 4 px/bar full-app screenshot claim is superseded
  by this capture.
- Round-2 red/green (product files unchanged from round 1):
  `git diff 5f6b655e70 HEAD -- src/gui/editors/TimeLineWidget.cpp
  include/TimeLineWidget.h > fix.patch` (r2 logs) EXIT=0; `git apply -R
  fix.patch` EXIT=0; rebuild (r2 build-2.log) EXIT=0; ctest (r2 test-2.log)
  EXIT=8 (`CrashExit` on both paint cases, markerX spacing 0 vs expected
  4). `git apply fix.patch` EXIT=0; rebuild (r2 build-3.log) EXIT=0; ctest
  (r2 test-3.log) EXIT=0. `zene` rebuilt (r2 build-4.log) EXIT=0; family
  run (r2 test-4.log) EXIT=0, 4/4 (TimeLineWidgetTest,
  NStateButtonActivationTest, StepRecorderWidgetTest, ArrangerTimelineTest).
- Gates: `feature_check.py` gates-1.log initially FAILed fork-sources /
  all-sources-reproduce because I had hand-added the new test to those
  manifests without the recipes deriving it (the untracked file is invisible
  to `git ls-files` / `git diff --diff-filter=A`). Removed those two lines,
  added the four registration lines, re-ran: gates-2.log EXIT=0. After the
  commit the gates went red again (gates-3.log EXIT=1): once tracked, both
  recipes DO derive the new test, so it belongs in both manifests (in C-sort
  order: after ThemeContrastTest.cpp in all-sources.txt, after
  ArrangerKeysNavigatorTest.cpp in fork-sources.txt) — the earlier removal
  was only correct pre-commit. Added both lines, amended the commit,
  re-ran: gates-4.log EXIT=0, RESULT: PASS (all 8 gates).

## Test matrix
- normal path: ppb 4..192 paint unchanged (Arranger family + NStateButton +
  StepRecorder tests pass).
- failure: constructor ppb 0.5 and `setPixelsPerBar(0)` after a valid value
  paint in a child process and must exit 0 (RED: CrashExit).
- reconfiguration: a rejected sub-1 `setPixelsPerBar` keeps the previous
  valid scale (markerX spacing stays 4 px at the minimum zoom).
- audio thread: GUI-only widget; no audio-thread code touched. No control
  command added; no persistence (ppb is transient view state).

## Self-check
- Red/green: with the product patch reverted the final test fails
  (test-10.log, ctest EXIT=8, `CrashExit`); with it applied it passes
  (test-11.log, ctest EXIT=0). Re-verified on the committed tree in round 1:
  reverted EXIT=8 (test-14.log, `CrashExit` on both paint cases,
  markerX 0 vs 4), applied EXIT=0 (test-15.log), family 6/6 EXIT=0
  (test-16.log). Re-verified again in round 2 with the capture mode added:
  reverted EXIT=8 (r2 test-2.log), applied EXIT=0 (r2 test-3.log), family
  4/4 EXIT=0 (r2 test-4.log). Both commands and EXIT codes are above.
- Determinism: no sleeps or races in the assertions. The paint cases run in
  a child process (same pattern as StepRecorderWidgetTest) because the
  failure mode is a crash/hang inside paintEvent; the outcome is binary
  (child exits 0, or CrashExit/timeout). The 60 s `waitForFinished` is only
  a watchdog for a hang — the fixed paint is milliseconds; 60 s exists
  because the child boots the full Engine first and a loaded box exceeded
  5 s twice (test-7/test-8). Inputs are fixed values (320x24 ruler, ppb
  0.5 / 0); no clock is read.
- Cause and completeness: the cause is an unguarded `m_ppb` reaching paint.
  Entry points are the constructor and `setPixelsPerBar`; both now enforce
  `ppb >= 1`, and the member defaults to 1. Callers checked: SongEditor
  (min 4), PatternEditor (already `max(1, ...)`), PianoRoll, AutomationEditor
  (min 24) — none passes < 1, so none is rejected by the new guard.
  Siblings protected by the same invariant: the label-interval while loop,
  the bar-line for loop, `getClickedTime`, and `markerX` alignment (values
  >= 1 unchanged).
- Collateral: `m_ppb` is transient GUI state; nothing is saved or loaded.
  Only values < 1 behave differently (previously crash/hang; now ignored).
  No command added, no audio-thread code touched, no undo involvement.
- GUI harness (round 2, replacing the round-1 claim): the sub-1 state is
  not reachable through the shipped UI (SongEditor clamps zoom to >= 4
  px/bar before the widget), so the capture drives the widget's own entry
  point directly. Command: `./build/tests/TimeLineWidgetTest
  --capture-sub-ppb
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-337.r2/logs/timeline-sub-ppb-rejected.png`
  (r2 capture-2.log) EXIT=0; it constructs the ruler at 16 px/bar, calls
  `setPixelsPerBar(0.5f)`, prints one-bar markerX spacing 16 before and 16
  after, and renders after the rejected call. The PNG was opened and
  inspected: bar lines every 16 px, labels 1, 5, 9 ... 37, showing the
  pre-call scale retained after the sub-1 supply. sha256
  0506021e13b86c3abbb281c39cf11e4a6caf330fa8d729025d9c002a52deb2e4,
  recorded in the round-2 proof.json screenshot artifact (path + driver
  command in its note). The round-1 4 px/bar full-app screenshot
  (timeline-minzoom.png, gui-drive.py via arrangement.zoom) is superseded
  and is no longer claimed as evidence for the sub-1 rejection.
- Sibling commands: this change touches no command file; no control command
  is affected.
- The ALREADY-FIXED/FALSE-POSITIVE check does not apply (verdict FIXED).

## Other findings
- `markerX` at low zoom quantizes heavily (at 4 px/bar a whole bar is 4 px
  and `ticks * ppb / ticksPerBar` truncates sub-tick motion to 0). That is
  pre-existing shipped behaviour (ArrangerTimelineTestParts1.h:318 pins
  4 px/bar), unchanged by this fix; noted only because it surprised the
  first alignment expectation.

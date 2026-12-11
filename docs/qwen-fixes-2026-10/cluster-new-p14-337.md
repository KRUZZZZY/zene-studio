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

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-337.r1/logs)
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
  rebuilt (build-16.log) EXIT=0. The screenshot above was re-opened and
  sha256-checked this session (c7fbbfd1...7d467ba, matching proof.json):
  it shows the arrange ruler numbered 1, 17, 33 ... 177.
- App + GUI harness: `cmake --build build --target zene -j4` (build-12.log)
  EXIT=0. Driver `gui-drive.py` (log folder) starts the real binary over the
  control socket, issues `arrangement.zoom {pixels_per_bar: 4, anchor: start}`
  (the widget's own zoom entry point at its minimum), `window.set_view
  {arrange}`, then `window.screenshot` (gui-1.log) EXIT=0; the capture shows
  the DRIVEN state: the arrange view at 4 px/bar with the ruler numbered
  1, 17, 33 ... 177 (interval 16 at 4 px/bar) and the lane grid at the same
  spacing — painting completes and bar lines/numbers are spread by the
  doubled label interval, exactly the code path the fix guards.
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
  (test-11.log, ctest EXIT=0). Re-verified on the committed tree this
  session: reverted EXIT=8 (test-14.log, `CrashExit` on both paint cases,
  markerX 0 vs 4), applied EXIT=0 (test-15.log), family 6/6 EXIT=0
  (test-16.log). Both commands and EXIT codes are above.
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
- GUI harness: gui-1.log EXIT=0; screenshot timeline-minzoom.png shows the
  driven arrange view at minimum zoom with the ruler painted (1..177 by
  16s). sha256 recorded in proof.json. The sub-1 states are not reachable
  through the shipped UI (minimum 4 px/bar), so the screenshot drives the
  minimum reachable zoom of the same widget; the sub-1 crash itself is
  proven by the subprocess regression test.
- Sibling commands: this change touches no command file; no control command
  is affected.
- The ALREADY-FIXED/FALSE-POSITIVE check does not apply (verdict FIXED).

## Other findings
- `markerX` at low zoom quantizes heavily (at 4 px/bar a whole bar is 4 px
  and `ticks * ppb / ticksPerBar` truncates sub-tick motion to 0). That is
  pre-existing shipped behaviour (ArrangerTimelineTestParts1.h:318 pins
  4 px/bar), unchanged by this fix; noted only because it surprised the
  first alignment expectation.

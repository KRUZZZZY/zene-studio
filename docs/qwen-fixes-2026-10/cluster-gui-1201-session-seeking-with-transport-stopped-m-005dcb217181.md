FIXED

# Cluster gui-1201-session-seeking-with-transport-stopped-m-005dcb217181: an inactive loop handle can swallow a ruler seek at low zoom

## Finding

Luna's patrol (GUI SWEEP FAILURE, 050/m0-train-57): with the transport stopped, two clicks on the arrangement
bar ruler near bar 2 left the stopped position at `1.1.1`, and Play then started from the beginning. The
finding places the cause at `src/gui/editors/TimeLineWidget.cpp:479` (historical line): the ruler gives the
loop handles a fixed 6-pixel hit area, so at the minimum zoom, where one bar is 4 pixels, the click edited
the loop instead of seeking.

## Verdict: FIXED (round 2 - round 1's gate replaced after review)

The mechanism is real. A project's loop is `0..DefaultTicksPerBar` and disabled (`include/Timeline.h:143-145`),
so at the minimum `MIN_PIXELS_PER_BAR = 4` (`src/gui/editors/SongEditor.cpp:86`) the brace is 4 px wide while
its two handles are `max(m_loopHandleWidth, 6)` = 6 px each (`include/TimeLineWidget.h:242`). Both handles reach
past each other and over the bar lines beside the brace: bar 2's line is the brace's own end pixel, bar 3's is
4 px beyond it. A press there used to become `Action::MoveLoopBegin`/`MoveLoopEnd`, whose `mouseMoveEvent`
case edits the loop (`TimeLineWidget.cpp:556-580` below) and never reaches `Action::MovePositionMarker`, the
case that seeks the arrangement timeline and, with the transport stopped, the transport timeline
(`TimeLineWidget.cpp:546-554`). No playhead moved, so Play started from the old position.

**Review point on round 1:** the round-1 fix refused the edge drag for every brace narrower than two handles.
That fixed the click but removed ordinary edge dragging for narrow braces (the reviewer's point). It is
replaced, not layered on: **a narrow brace's press is still an edge drag, taken up on the first real move,
and only a press that never moves is a click that seeks.**

## Why the press alone cannot decide

At 4 px per bar, bar 2's line *is* the brace's end pixel. Any press-time rule that keeps that edge grabbable
therefore also swallows the click on bar 2 (this is what made round 1 over-reach): the two gestures start on
exactly the same pixel. The distinction has to be made by the movement. The final behaviour uses **no pixel
threshold**: a candidate edge drag starts on any horizontal movement (the pointer's x differs from the press x),
and only a press released without such movement is a click that seeks.

## The fix

- `include/TimeLineWidget.h:278-284`: the ruler remembers a pending edge drag - `bool m_loopEdgeCandidate`
  and the `int m_loopCandidateX` the press landed on.
- `src/gui/editors/TimeLineWidget.cpp:453`: every press starts from no pending drag.
- `:484-495`: the plain left press selects the edge exactly as before (same order: begin, then end, same
  `max(m_loopHandleWidth, 6)` slack); **also as before** the edge is only a *candidate* when the brace is
  narrower than two handles, which is where the two handles overlap.
- `:537-541`: `mouseMoveEvent` takes the candidate up as the real edge drag on any horizontal movement
  (`pos.x() != m_loopCandidateX`) - from then on the drag is the existing `MoveLoopBegin`/`MoveLoopEnd` code, unchanged.
  Before that it returns, so the press itself moves nothing.
- `:658-665`: `mouseReleaseEvent` - a candidate that was never taken up is a click on the ruler: it becomes
  `Action::MovePositionMarker` and runs the existing seek case, so the arrangement playhead and the transport
  move exactly as a press away from any handle does.

Everything else is untouched: the cursor and the "magnetic loop points" hint set at press, the context-menu
policy, the Shift path `getLoopAction` (`:376-407`), the punch band's first claim (`:473`), the loop-edit code
in `mouseMoveEvent`, and the whole seek case. A brace of two handles or wider (12 px; the default zoom is
128 px per bar) behaves byte-for-byte as before, including a plain click on its edge moving that edge.

## Tests

`tests/src/gui/ArrangerTimelineTest.cpp:260` / `:264` / `:269` declare, `ArrangerTimelineTestParts1.h:307` /
`:354` / `:372` define, one helper (`ArrangerTimelineTest.cpp:152`, `dragOnRuler`) drives press-move-release:

1. `aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace` (the finding; red/green below): at 4 px per bar, with the
   project's one-bar disabled brace, clicks at tick 192 (bar 2) and tick 384 (bar 3) must leave **both** the
   arrangement and the transport timelines at the clicked tick, with the brace unchanged (0..192, disabled).
2. `aNarrowLoopBraceStillMovesUnderAPlainDrag` (**new in round 2**, the review's requirement): at 4 px per bar
   a one-bar brace is 4 px, narrower than its two handles. A plain drag of the **begin** (brace disabled, as a
   fresh project's is) three bars left moves the begin to bar 5 and leaves the end at bar 9; a plain drag of
   the **end** (brace **enabled**) three bars right moves the end to bar 13 and leaves the begin at bar 8.
   Each drag moves the pointer horizontally by several pixels, so it is never a click. (Round-2 text asserted
   the drag was past `startDragDistance()`; that was vestigial - the code has no such threshold - and the
   assertions were dropped in round 3. The loop-point `QCOMPARE`s remain the behaviour checks.)
3. `aLoopBraceWideEnoughKeepsItsPlainDrag` (round 1's guard): a four-bar disabled brace at 40 px per bar still
   moves its begin under a plain drag - the wide case is untouched.

No sleeps, timers, `QTRY_*`, wall clock or random input in any of them: there is no
threshold, the pointer positions are computed by `markerX`, and the inverse mapping
(`getClickedTime`, `:369-374`) is exact integer arithmetic at 4 px per bar (`4 * 192 / 4 = 192`). The loop is
restored on every exit path (`OneBarLoopAtExit`, `ArrangerTimelineTest.cpp:163`). The proof pictures are
written only when `GUI_1201_PROOF_PNG` is set, the convention `BITINVADER_PROOF_PNG` uses
(`tests/src/gui/BitInvaderViewLengthTest.cpp:103-107`).

## Round 3 (diagnostic checkpoint): text reconciled, no product-code change

The checkpoint asked for no change to `TimeLineWidget` and no pixel threshold. `git diff 005dcb2171 --stat -- src include`
is unchanged from round 2 (`TimeLineWidget.h` +8, `TimeLineWidget.cpp` +30). What changed in this round:

- This report, and `tests/upstream-modifications.txt` (the `TimeLineWidget.cpp` line), now say a candidate edge drag
  starts on **any horizontal movement** (`TimeLineWidget.cpp:537-541`, `pos.x() == m_loopCandidateX` returns,
  otherwise the candidate is taken up). `include/TimeLineWidget.h:278-283` and the comment at
  `TimeLineWidget.cpp:478-482` already said this and are untouched.
- `aNarrowLoopBraceStillMovesUnderAPlainDrag` (`ArrangerTimelineTestParts1.h:372`): the vestigial
  `startDragDistance()` variable and its two `QVERIFY2` assertions are removed; the loop-point `QCOMPARE`s are the
  behaviour checks and are unchanged.

Round-3 commands (log folder `~/.config/kads/zene/state/runs/gui-1201-session-seeking-with-transport-stopped-m-005dcb217181.r3/logs/`; run by the Haiku assistant, exit codes read back from its report and cross-checked against the logs):

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| build | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-1.log | 0 |
| focused tests | `cd build/tests && ./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace aLoopBraceWideEnoughKeepsItsPlainDrag aNarrowLoopBraceStillMovesUnderAPlainDrag` | test-1-focused.log | 0 (`Totals: 5 passed, 0 failed, 0 skipped`) |
| suite | `cd build/tests && ./ArrangerTimelineTest` | test-2-suite.log | 0 (`Totals: 53 passed, 0 failed, 0 skipped`) |
| save fix | `git diff 005dcb2171 -- src/gui/editors/TimeLineWidget.cpp include/TimeLineWidget.h > logs/fix.patch` | fix.patch | 0 |
| **reverse whole fix** | `git apply -R logs/fix.patch` | - | 0 |
| rebuild | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-2-reverted.log | 0 |
| the three tests on base code | same binary command as the focused run | test-3-reverted.log | **1** - `FAIL! ArrangerTimelineTest::aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace() 'arrangement.ticks() == tick' returned FALSE. (a ruler click at tick 192 left the arrangement playhead at tick 0)` (Parts1.h:329); `Totals: 4 passed, 1 failed`; both drag tests pass at base |
| restore | `git apply logs/fix.patch` | - | 0 |
| rebuild all includers | `cmake --build build --target zene ArrangerTimelineTest ArrangerTakePunchTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest NStateButtonActivationTest -j4` | build-3-restored.log | 0 |
| family | `ctest -R '^(ArrangerTimelineTest\|ArrangerTakePunchTest\|ArrangerOverlaysVideoLaneTest\|VideoClipsGuiTest\|NStateButtonActivationTest\|ArrangerKeysNavigatorTest\|ArrangerFileDropTest)$' --output-on-failure` | test-4-family.log | 0 (100% out of 7) |
| proof pictures (seek) | `GUI_1201_PROOF_PNG=<logs>/gui/seek ./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace` | test-5-proof-seek.log | 0 |
| proof picture (narrow drag) | `GUI_1201_PROOF_PNG=<logs>/gui/loop ./ArrangerTimelineTest aNarrowLoopBraceStillMovesUnderAPlainDrag` | test-6-proof-drag.log | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 (RESULT: PASS, all 8 gates PASS) |

Round-3 proof pictures (sha256): `gui/seek-window.png` `d4a70a1b0675c8aaaf65deb9f808d8cbfe3a31cfad5045a3f04aa92dbdedd00f`
(main window after the two driven clicks: POSITION at the clicked bar), `gui/seek-ruler.png`
`fe8b8b5b2fc43645d6aa6510dce865155695e02ce496d3236212779b1b1e1827`, `gui/loop-narrow-drag.png`
`f26f0079577b9bfd049d90bde834b249b8d488b9e2f0a48f266480cc56925ec6` (brace moved to bars 8..13 by the two plain drags).
The round-2 table below is kept as history; where it differs, this round's table is the current evidence.

## Commands and results (round 2; every log in the r2 log folder)

Log folder: `~/.config/kads/zene/state/runs/gui-1201-session-seeking-with-transport-stopped-m-005dcb217181.r2/logs/`.
Builds ran from the worktree, tests from `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| build the fixed tree (header changed, so every target that includes it) | `cmake --build build --target zene ArrangerTimelineTest ArrangerTakePunchTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest NStateButtonActivationTest -j4` | build-1-r2.log | 0 |
| the three tests, fixed tree | `./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace aLoopBraceWideEnoughKeepsItsPlainDrag aNarrowLoopBraceStillMovesUnderAPlainDrag` | test-1-r2-focused.log | 0 (`Totals: 5 passed, 0 failed`) |
| save round-2 delta | `git diff -- src/gui/editors/TimeLineWidget.cpp include/TimeLineWidget.h > logs/fix-r2.patch` | fix-r2.patch | 0 |
| **round 1 behaviour restored** (round-2 delta reversed) | `git apply -R logs/fix-r2.patch` | - | 0 |
| rebuild | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-2-r2-revert-round2.log | 0 |
| the three tests on round-1 code | same binary command | test-2-r2-revert-round2.log | **1** - `FAIL! aNarrowLoopBraceStillMovesUnderAPlainDrag() Compared values are not the same` (Parts1.h:391), seek and wide-brace tests PASS |
| restore round 2 | `git apply logs/fix-r2.patch` | - | 0 |
| save the whole cluster change from the base | `git diff 005dcb2171 -- src/gui/editors/TimeLineWidget.cpp include/TimeLineWidget.h > logs/fix-all.patch` | fix-all.patch | 0 |
| **base behaviour restored** (whole fix reversed) | `git apply -R logs/fix-all.patch` | - | 0 |
| rebuild | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-3-base-reverted.log | 0 |
| the three tests on base code | same binary command | test-3-base-reverted.log | **1** - `FAIL! aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace() 'arrangement.ticks() == tick' returned FALSE. (a ruler click at tick 192 left the arrangement playhead at tick 0)` (Parts1.h:329); both drag tests PASS at base |
| restore the fix | `git apply logs/fix-all.patch` | - | 0 |
| rebuild | `cmake --build build --target zene ArrangerTimelineTest ArrangerTakePunchTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest NStateButtonActivationTest -j4` | build-4-restored.log | 0 |
| suite | `ctest -R '^ArrangerTimelineTest$' --output-on-failure` | test-4-green-suite.log | 0 |
| family | `ctest -R '^(ArrangerTimelineTest\|ArrangerTakePunchTest\|ArrangerOverlaysVideoLaneTest\|VideoClipsGuiTest\|NStateButtonActivationTest\|ArrangerKeysNavigatorTest\|ArrangerFileDropTest)$' --output-on-failure` | test-5-family.log | 0 (100% out of 7) |
| proof pictures (seek) | `GUI_1201_PROOF_PNG=<logs>/gui/seek ./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace` (after `cmake --build build --target ArrangerTimelineTest -j4`, build-5-proof.log EXIT 0) | test-6-proof-seek.log | 0 |
| proof picture (narrow drag) | `GUI_1201_PROOF_PNG=<logs>/gui/loop ./ArrangerTimelineTest aNarrowLoopBraceStillMovesUnderAPlainDrag` (build-6-proof.log EXIT 0) | test-8-proof-drag.log | 0 |
| GUI harness (real `build/zene`, offscreen, control socket) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui` | gui-harness-1.log | **0** (`PASS: shell control-surface driver (every check held)`) |
| final suite (whole binary) | `cd build/tests && ./ArrangerTimelineTest` | test-9-final-suite.log | 0 (`Totals: 53 passed, 0 failed, 0 skipped, 0 blacklisted`) |
| final family | ctest as above | test-10-final-family.log | 0 (100% out of 7) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | **0** |

The review's log-directory point is settled: this run's folder is writable and every command above logged into
it. The worktree had no untracked path - in particular no `Testing/` directory - at any point in this round:
`git status --porcelain` listed only the six tracked files this change touches, before and after the commit.

## Step 4b in this round

Both directions were run and the exit codes are copied from the logs:

1. **Round-1 code (the reviewer's case):** `fix-r2.patch` reversed, rebuilt (build-2-r2-revert-round2.log EXIT
   0), the three tests run (test-2-r2-revert-round2.log): **EXIT 1**, the failing case is
   `aNarrowLoopBraceStillMovesUnderAPlainDrag` (`Compared values are not the same`, Parts1.h:391) - so the new
   test does catch the regression that sent round 1 back. The seek regression passes there, as it should.
2. **Base code (the finding):** `fix-all.patch` (the whole product change, base `005dcb2171` to the working
   tree) reversed, rebuilt (build-3-base-reverted.log EXIT 0), the three tests run
   (test-3-base-reverted.log): **EXIT 1**, the failing case is the seek regression -
   `'arrangement.ticks() == tick' returned FALSE. (a ruler click at tick 192 left the arrangement playhead at
   tick 0)` - so the test catches the original bug, and the two drag tests pass at base, which is exactly the
   behaviour round 1 lost.
3. Reapplied (`git apply logs/fix-all.patch` EXIT 0), rebuilt (build-4-restored.log EXIT 0), suite and family
   green (test-4 EXIT 0, test-5 EXIT 0, test-9 EXIT 0, test-10 EXIT 0).

## GUI evidence

The changed entry point is a mouse press on the arrangement ruler and no control command injects mouse events,
so the press is driven in the offscreen GUI harness of this suite (`guitest::startGui`, the real `MainWindow`
and `SongEditor`, `QTest::mouseClick`/`mousePress` on `SongEditor::timeLine()`), and the picture is taken by
the product's own `window.screenshot` in that same process.

| file (r2 log folder) | sha256 | what it shows |
| --- | --- | --- |
| `gui/seek-window.png` (1600x1000) | `0699674604ca67bd4968745c1e1c31e5b3849b76973c202d1eed8a218013d27c` | the real main window after the two driven ruler clicks at 4 px per bar: POSITION `3.1.1`, TIME `0:03.42` (bar 3, the second click) - the readout that used to stay `1.1.1` |
| `gui/seek-ruler.png` (1600x32) | `fe8b8b5b2fc43645d6aa6510dce865155695e02ce496d3236212779b1b1e1827` | the ruler widget as those clicks left it: bar numbers at 4 px per bar, the 4 px inactive brace at the left, the position marker at tick 384 |
| `gui/loop-narrow-drag.png` (1600x32) | `f26f0079577b9bfd049d90bde834b249b8d488b9e2f0a48f266480cc56925ec6` | the same ruler after the new narrow-brace drags: the enabled brace now spans bars 8..13, the loop the two plain drags moved it to |
| `gui/shell-arrange.png` | `1ba92cc5b4975ec4e573ecb57e91828e80f9add4840f622af893e1f92bfce8f5` | `window.screenshot` of the running `build/zene` from the repo's GUI harness run (exit 0), Arrange view |

Driver command for the first two (`test-6-proof-seek.log`, EXIT 0):

```
cd build/tests && GUI_1201_PROOF_PNG=<logs>/gui/seek ./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace
```

`window.screenshot` does not refresh anything itself, so the test calls `TransportReadouts::tick()` once in the
proof block - the refresh the main window's periodic update runs (`src/gui/MainWindow.cpp:180`) - otherwise the
POSITION field would still read the pre-click value and the picture would contradict the assertion beside it.

## Siblings and callers checked

- `getLoopAction` (Shift + press, `TimeLineWidget.cpp:376-407`) - unchanged; Shift still moves the loop markers
  at any zoom, narrow brace or not.
- The punch band's first claim (`:473`) - unchanged; a press on the band's row is a punch action and never a
  loop candidate.
- The seek case (`:530-538`) is reused by the release path rather than copied, so the "playing vs stopped"
  split cannot drift.
- The same widget serves the piano roll (`src/gui/editors/PianoRoll.cpp:291`), the automation editor
  (`AutomationEditor.cpp:133`) and the pattern editor (`PatternEditor.cpp:65`). Their timelines
  (`Song::PlayMode::MidiClip` / `AutomationClip` / `Pattern`) start with a `0..0` loop: a press near tick 0 is
  now a candidate drag, a drag still moves that edge, and a click seeks - the same rule everywhere, and no test
  presses those rulers (checked: no `QTest::mouse*` on them).
- Wide braces (`>= 2 * grab`) keep the round-0 code path exactly: press takes the edge immediately, click or
  drag alike (`aLoopBraceWideEnoughKeepsItsPlainDrag`, green before and after).
- Family binaries green (test-5, test-10): punch, ruler lanes, video lane, clip GUI, NStateButton.

## Registration

`src/gui/editors/TimeLineWidget.cpp` and `include/TimeLineWidget.h` are inherited code: the round-1 reason line
for the cpp is rewritten to describe the final behaviour and a line for the header is appended (the file ends
with a newline, both lines name this cluster). The test files already have their `tests/fork-sources.txt`
entries; no new file is added.

## Gates

`feature_check.py` (gates-1.log, EXIT 0):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

(`FEATURE_CHECK_LOG_DIR` moves only the gate log directory; the installed script otherwise creates
`<worktree>-feature-check` next to the worktree.) The same script ran again inside `submit_check.py` on the
committed tree and passed there too (`submit-check-1.log`, EXIT 0).

## Self-check

Answers to `submit_check.py`'s questions and to the round-1 review points, each from a log in the r2 folder:

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Both
  directions: base code reverted -> `test-3-base-reverted.log` **EXIT 1** (`a ruler click at tick 192 left the
  arrangement playhead at tick 0`), fixed tree -> `test-1-r2-focused.log` **EXIT 0** and the suite
  `test-9-final-suite.log` **EXIT 0** (53 passed, 0 failed). Round-1 code reverted -> `test-2-r2-revert-round2.log`
  **EXIT 1** for the new drag test, which is the review's point proven by a test.
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses)."** No sleep, timer, `QTRY_*` or random input. The seam is the widget: `QTest::mouseClick`/
  `mousePress`/`mouseRelease` at pixels from `markerX`, whose inverse is exact integer arithmetic at 4 px per
  bar; there is no click-versus-drag pixel threshold (a drag is any horizontal movement), injected loop points and the enabled flag are set directly on the
  `Timeline`, and the loop is restored on every exit path (`OneBarLoopAtExit`).
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent."** The two gestures are separated at the only place that can separate them (the pointer's
  movement between press and release); the drag path, the seek path and the Shift path are the existing code,
  not copies; the four editors that share the widget are listed above, and the punch band cannot enter the new
  state. Round 1's over-broad gate is gone, with a test that fails if it comes back.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** No saved-data, project-format, command or undo
  change: loop points are written by the same code as before and no range is refused or clamped. The only new
  state is the pending-candidate flag, and it decides solely whether a *press* begins immediately or waits
  for horizontal movement - a drag or a click of any brace still reaches the same loop code. Audio thread: untouched
  (`QWidget::mousePressEvent`/`mouseMoveEvent`/`mouseReleaseEvent`).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Not applicable: FIXED, with the base-code failure above showing the defect on this branch.
- **Review point "Preserve ordinary loop-edge dragging for narrow braces while allowing the reported stopped
  ruler click to seek."** Done: `aNarrowLoopBraceStillMovesUnderAPlainDrag` drives both edges (begin on a
  disabled brace, end on an enabled one) and fails on round-1 code (`test-2-r2-revert-round2.log`, EXIT 1); the
  seek regression stays red at base and green with the fix; both run in the same suite
  (`test-9-final-suite.log`, 53 passed).
- **Review point "Add focused coverage for narrow-brace dragging and retain the red/green seek regression, then
  rebuild and rerun the focused tests."** The focused run is `test-1-r2-focused.log` (EXIT 0, five tests
  including init/cleanup), rebuilt with `build-1-r2.log` (EXIT 0) after the header change.
- **Platforms:** the change is plain C++ and existing Qt calls (no new Qt API), so the Qt 5 and MSVC jobs compile the same code. The offscreen run here is Linux/Qt
  6.12.

## Other findings

- `TimeLineWidget::mousePressEvent` still contains a no-op line, `if (m_action == Action::MoveLoopBegin ||
  Action::MoveLoopEnd) {}` (`src/gui/editors/TimeLineWidget.cpp:497`), left over from an earlier edit. Harmless,
  outside this finding, not changed.
- Shift + press on a `0..0` loop in "handles" mode still resolves to `MoveLoopBegin` (`getLoopAction`,
  `TimeLineWidget.cpp:385-397`) though there is no brace to move. Shift is an explicit loop-marker gesture, so
  this reads as intended; not changed here.

Delegation: Haiku ran the round-3 build, focused/suite/family tests and the revert/restore red-green sequence; I made the text and test edits, ran the proof pictures and gates, and checked the logs.

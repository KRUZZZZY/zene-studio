FIXED

# Cluster gui-1201-session-seeking-with-transport-stopped-m-005dcb217181: an inactive loop handle can swallow a ruler seek at low zoom

## Finding

Luna's patrol (GUI SWEEP FAILURE, 050/m0-train-57): with the transport stopped, a click on the arrangement
bar ruler near bar 2 left the stopped position at `1.1.1`, and Play then started from the beginning. The
finding places the cause in `src/gui/editors/TimeLineWidget.cpp:479` (historical line): the ruler gives the
loop handles a fixed 6-pixel hit area "even when the loop is disabled and both endpoints are at tick 0", so
at the minimum zoom, where a bar is 4 pixels, the press edits the loop instead of seeking.

## Verdict: FIXED — the cause is real on this branch

The mechanism is real, with one detail corrected against the code: a fresh project's loop is **not**
`0..0`. `Timeline` starts with `m_loopBegin = 0`, `m_loopEnd = DefaultTicksPerBar` (one bar) and
`m_loopEnabled = false` (`include/Timeline.h:143-145`). That one-bar brace makes the finding *easier* to hit,
not harder: at the minimum zoom of 4 px per bar (`src/gui/editors/SongEditor.cpp:86`) the brace is 4 px wide,
and the plain left press gives each end a handle of `max(m_loopHandleWidth, 6)` = 6 px
(`include/TimeLineWidget.h:242`, `TimeLineWidget.cpp:482`). Both handles therefore reach past each other and
over the bar lines beside the brace:

- bar 2's line is 4 px from the brace's begin,
- bar 3's line is 8 px out, 4 px from the brace's end.

A press there ran `Action::MoveLoopBegin`/`MoveLoopEnd`, whose `mouseMoveEvent` case edits the loop points
(`TimeLineWidget.cpp:540-563`) and never reaches `Action::MovePositionMarker`, the case that seeks the
arrangement timeline and, with the transport stopped, the transport timeline too
(`TimeLineWidget.cpp:530-538`). So no playhead moved and Play started from the old position — exactly what
the sweep saw. The RED run below reproduces it: `a ruler click at tick 192 left the arrangement playhead at
tick 0`.

## The fix

`src/gui/editors/TimeLineWidget.cpp:482-488` (the press branch is at `:471-502`): the plain left press takes a
loop edge only when the two handles can stand apart, i.e. when the brace is at least two handles wide:

```cpp
const int grab = std::max(m_loopHandleWidth, 6);
const int braceWidth = markerX(m_timeline->loopEnd()) - markerX(m_timeline->loopBegin());
if (braceWidth >= 2 * grab && (m_action == Action::NoAction || m_action == Action::MovePositionMarker))
```

Why this is the cause and not a symptom patch:

- The owner's feature ("a plain left drag on the loop's begin/end handle now moves it", commit `693073c624`)
  is kept for every brace a press can aim at. A brace that is narrower than the two handles it offers has no
  edge of its own: the handles cover each other, so the press could not pick the edge the user aimed at, and
  the area they take runs past the brace onto the ruler. The degenerate `0..0` loop the finding describes has
  no brace at all and is covered by the same rule (width 0 < 12).
- The same file already clamps the *drawn* handles to half the brace (`TimeLineWidget.cpp:297`:
  `std::min(m_loopHandleWidth, loopRectWidth / 2 - 1)`); the hit area was the only part that ignored the
  brace's size. The press now agrees with what is drawn.
- Gating on `loopEnabled()` instead was rejected: a fresh project's loop is disabled, and that is the case the
  owner's plain drag was added for (a Windows tester could not set a loop). The regression guard below drives
  a disabled brace and requires its plain drag to still work.
- Nothing else in the press changed: the punch band still claims its own handles first
  (`TimeLineWidget.cpp:473`), the Shift path (`getLoopAction`, `:376-407`) is untouched and still moves the
  loop markers at any zoom, and a brace of 12 px or more (the default zoom is 128 px per bar) behaves exactly
  as before.

Not on the audio thread, no allocation, no lock, no log; no control command is added or changed; undo is not
touched (the ruler gesture writes loop points directly, as before); the saved project format and its loop
attributes are unchanged, so old projects load exactly as before.

## Regression tests

`tests/src/gui/ArrangerTimelineTest.cpp:249` / `:253` declare, and
`tests/src/gui/ArrangerTimelineTestParts1.h:307` / `:354` define:

- `aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace` (the regression): sets `arrangement.zoom` to
  `pixels_per_bar: 4` and `arrangement.scroll` to 0, asserts the ruler really is at 4 px per bar, then clicks
  the ruler at tick 192 (bar 2) and tick 384 (bar 3) with the transport stopped and the project's one-bar,
  disabled loop brace in place. Each click must leave **both** the arrangement timeline and the transport
  timeline (`Song::PlayMode::None`) at the clicked tick, and the brace must be untouched (begin 0, end 192,
  still disabled) - the press was a seek, not a loop edit. It fails before the fix (see step 4b) and passes
  after it.
- `aLoopBraceWideEnoughKeepsItsPlainDrag` (the guard, passes before and after): a disabled four-bar brace at
  40 px per bar still moves its begin to bar 5 when a plain left press is dragged there - the owner's feature,
  on the same disabled state, is not lost.

Both restore the loop on the way out through `OneBarLoopAtExit` (`ArrangerTimelineTest.cpp:152`), so the
suite's shared `Song` is not left with another case's loop points. There is no sleep, timer, `QTRY_*` or
random input: each click is a `QTest::mouseClick` at a computed pixel, and the tick arithmetic
(`getClickedTime`, `TimeLineWidget.cpp:369-374`) is exact at 4 px per bar (`4 * 192 / 4 = 192`).

The proof pictures are rendered only when `GUI_1201_PROOF_PNG` is set - the convention
`BITINVADER_PROOF_PNG` already uses (`tests/src/gui/BitInvaderViewLengthTest.cpp:103-107`) - so a normal run
writes no file.

## Commands and results (every log in this run's `logs/` folder)

Log folder: `~/.config/kads/zene/state/runs/gui-1201-session-seeking-with-transport-stopped-m-005dcb217181.r1/logs/`.
All builds were run from the worktree, all tests from `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| build the test target (new tests, product code unmodified) | `cmake --build build --target ArrangerTimelineTest -j4` | build-1-red.log | 0 |
| **RED** | `ctest -R '^ArrangerTimelineTest$' --output-on-failure` | test-1-red.log | **8** |
| build the fix | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-2-green.log | 0 |
| **GREEN** | `ctest -R '^ArrangerTimelineTest$' --output-on-failure` | test-2-green.log | **0** |
| the two new tests alone | `./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace aLoopBraceWideEnoughKeepsItsPlainDrag` | test-3-green-direct.log | 0 (`Totals: 4 passed, 0 failed`) |
| build the family | `cmake --build build --target ArrangerTakePunchTest ArrangerKeysNavigatorTest ArrangerOverlaysVideoLaneTest ArrangerFileDropTest VideoClipsGuiTest -j4` | build-3-family.log | 0 |
| family run | `ctest -R '^(ArrangerTimelineTest\|ArrangerTakePunchTest\|ArrangerKeysNavigatorTest\|ArrangerOverlaysVideoLaneTest\|ArrangerFileDropTest\|VideoClipsGuiTest)$' --output-on-failure` | test-4-family.log | 0 (100% out of 6) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | **0** |
| GUI harness (real `build/zene`, offscreen, control socket) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui` | gui-harness-1.log | **0** (`PASS: shell control-surface driver (every check held)`) |
| build + family, final tree | `cmake --build build --target zene ArrangerTimelineTest -j4`; `ctest -R '<the same six>' --output-on-failure` | build-9-final.log, test-10-family-final.log | 0, 0 (100% out of 6) |

RED output (`test-1-red.log`): `FAIL!  : ArrangerTimelineTest::aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace()
'arrangement.ticks() == tick' returned FALSE. (a ruler click at tick 192 left the arrangement playhead at
tick 0)`, `Totals: 51 passed, 1 failed, 0 skipped, 0 blacklisted`.

### Step 4b: the test catches the bug (product patch reverted, then reapplied)

| # | Command (worktree unless noted) | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `git diff -- src/gui/editors/TimeLineWidget.cpp > <logs>/fix.patch` | fix.patch | 0 |
| 2 | `git apply -R <logs>/fix.patch` | - | 0 |
| 3 | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-4-red-without-fix.log | 0 |
| 4 | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure` | test-5-red-without-fix.log | **8** |
| 5 | `git apply <logs>/fix.patch` | - | 0 |
| 6 | `cmake --build build --target zene ArrangerTimelineTest -j4` | build-5-green-reapplied.log | 0 |
| 7 | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure` | test-6-green-reapplied.log | **0** |

Run 4's failure is the same assertion as the first RED run: `a ruler click at tick 192 left the arrangement
playhead at tick 0`, `Totals: 51 passed, 1 failed`. Run 7: `100% tests passed out of 1`.

## GUI evidence

The changed entry point is a mouse press on the arrangement ruler, and no control command injects mouse
events, so the press is driven where the real widget lives: the offscreen GUI harness of this suite
(`guitest::startGui`, the real `MainWindow` and `SongEditor`, `QTest::mouseClick` on
`SongEditor::timeLine()`), and the picture is taken by the product's own screenshot command in that same
process.

| file (in the log folder) | sha256 | what it shows |
| --- | --- | --- |
| `gui/seek-window.png` (1600x1000) | `0699674604ca67bd4968745c1e1c31e5b3849b76973c202d1eed8a218013d27c` | the real main window right after the two driven ruler clicks at 4 px per bar: POSITION `3.1.1`, TIME `0:03.42` (bar 3, the second click), arrange view at the minimum zoom where the bug kept the playhead at `1.1.1` |
| `gui/seek-ruler.png` (1600x32) | `fe8b8b5b2fc43645d6aa6510dce865155695e02ce496d3236212779b1b1e1827` | the ruler widget itself as the clicks left it: the 4 px-per-bar brace at the left, seam-free bar numbers 1/17/33/..., the position marker just right of it |
| `gui/shell-arrange.png` | `1ba92cc5b4975ec4e573ecb57e91828e80f9add4840f622af893e1f92bfce8f5` | `window.screenshot` of the running `build/zene` from the repo's GUI harness run (exit 0), Arrange view |

Driver command for the first two (log `test-9-proof-png.log`, EXIT 0):

```
cd build/tests && GUI_1201_PROOF_PNG=<logs>/gui/seek ./ArrangerTimelineTest aRulerSeekAtMinimumZoomIsNotTakenByTheLoopBrace
```

`window.screenshot` refreshes nothing itself, so the test calls the header's `TransportReadouts::tick()` once
in the proof block - the same refresh the main window's periodic update runs (`src/gui/MainWindow.cpp:180`) -
otherwise the POSITION field would still read the pre-click value and the picture would contradict the
assertion next to it.

## Siblings and callers checked

- `getLoopAction` (Shift + press, `TimeLineWidget.cpp:376-407`) is unchanged: Shift still moves the loop
  markers at any zoom, narrow brace or not.
- The punch band still takes its own handles first (`TimeLineWidget.cpp:473`, `getPunchAction`), and a press
  on the band's row is unaffected.
- The same widget class serves the piano roll (`src/gui/editors/PianoRoll.cpp:291`), the automation editor
  (`AutomationEditor.cpp:133`) and the pattern editor (`PatternEditor.cpp:65`). Their timelines
  (`Song::PlayMode::MidiClip` / `AutomationClip` / `Pattern`) start with a `0..0` loop, whose brace has no
  width: before this change a press within 6 px of tick 0 there "moved" a loop that is not drawn; it now
  seeks, which is the intended behaviour and the same rule. No test presses those rulers (checked: no
  `QTest::mouse*` on `pianoRoll()->timeLine()` or its siblings).
- Family run: `ArrangerTakePunchTest`, `ArrangerKeysNavigatorTest`, `ArrangerOverlaysVideoLaneTest`,
  `ArrangerFileDropTest`, `VideoClipsGuiTest` all pass with the fix (test-4-family.log, test-10-family-final.log).
- No header changed; `markerX` is already an inline accessor (`include/TimeLineWidget.h:160-164`).

## Registration

`src/gui/editors/TimeLineWidget.cpp` is inherited code: a new reason line for this change is appended to
`tests/upstream-modifications.txt` (the file ends with a newline). The two test files already have their
`tests/fork-sources.txt` entries (`ArrangerTimelineTest.cpp`, `ArrangerTimelineTestParts1.h`); no new file is
added, so no new registration is needed.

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

(The installed script creates `<worktree>-feature-check` next to the worktree, which earlier lanes could not
write; `FEATURE_CHECK_LOG_DIR` is set here for the same reason and moves only the log directory.)

## Self-check

`submit_check.py` (`submit-check-1.log`, EXIT 0) asks five questions; each is answered here against a log in
this run's folder:

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Step 4b:
  reverted `test-5-red-without-fix.log` **EXIT 8** (`FAIL! ... 'arrangement.ticks() == tick' returned FALSE. (a
  ruler click at tick 192 left the arrangement playhead at tick 0)`, `Totals: 51 passed, 1 failed`); reapplied
  `test-6-green-reapplied.log` **EXIT 0** (`100% tests passed out of 1`). The first RED run before any fix is
  `test-1-red.log`, EXIT 8, same assertion. The family runs green before and after (`test-4-family.log`,
  `test-10-family-final.log`, both EXIT 0, 6/6).
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses)."** No sleep, timer, `QTRY_*`, wall clock or random input in either new test. The seam is the widget
  itself: `QTest::mouseClick` at a pixel computed by `TimeLineWidget::markerX`, whose inverse
  (`getClickedTime`, `TimeLineWidget.cpp:369-374`) is exact integer arithmetic at 4 px per bar
  (`4 * 192 / 4 = 192`); the test first asserts the ruler really is at 4 px per bar and the transport is
  stopped. Injected state is the two loop points and the disabled flag, set directly on the `Timeline`. The
  loop state is restored on every exit path (`OneBarLoopAtExit`). Repeated runs gave identical results (RED
  twice: test-1, test-5; GREEN in test-2, test-3, test-6, test-9, and inside test-4/test-10).
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent."** The gate sits on the one place that gave the handles their hit area
  (`TimeLineWidget.cpp:482-484`, the only plain-press loop-edge grab in the class); it covers the narrow-brace
  and the no-brace cases; the owner's feature is kept (guard test, driven on a disabled brace); the Shift path
  `getLoopAction` (`:376-407`) and the punch band's first claim (`:473`) are untouched; the four editors that
  share the widget are listed under "Siblings and callers checked" with what each does now.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** No saved-data, project-format, control-command or
  undo change: the patch touches one press branch and nothing that reads or writes the project (loop points
  still save and load through the same `Timeline` code). The threshold is not a limit on loop ranges - it only
  decides whether a *press* starts a loop drag; `Timeline::setLoopPoints`, the menu actions and loaded
  projects may hold any range. Braces at or above two handles (12 px; the default zoom is 128 px per bar)
  behave exactly as before, and a brace of any size still moves under Shift. Audio thread: nothing new
  allocates, frees, locks, waits or logs - this is `QWidget::mousePressEvent`.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Not applicable: the verdict is FIXED, and the RED runs above show the defect present on this
  branch at the base commit before the fix.

- **GUI harness and screenshots:** recorded above with commands, exit codes and sha256.
- **Platforms:** the change uses `std::max`, `std::abs` and `markerX`, all already in the file, so Qt 5 and Qt 6
  builds and MSVC see the same code; nothing is Qt-6-only. The offscreen run here is Linux/Qt 6.12.

## Other findings

- `TimeLineWidget::mousePressEvent` still contains a no-op line, `if (m_action == Action::MoveLoopBegin ||
  Action::MoveLoopEnd) {}` (`src/gui/editors/TimeLineWidget.cpp:490`), left over from an earlier edit. It is
  harmless and outside this finding; not changed.
- Shift + press on a `0..0` loop in "handles" mode still resolves to `MoveLoopBegin` (`getLoopAction`,
  `TimeLineWidget.cpp:385-397`) even though there is no brace to move. Shift is an explicit loop-marker
  gesture, so this reads as intended; not changed here.

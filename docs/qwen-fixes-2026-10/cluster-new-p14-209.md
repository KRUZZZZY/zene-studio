FIXED

# cluster new-p14-209: changing the general button tooltip left its accessible name stale

## Verdict: REAL

`setGeneralToolTip()` stored the fallback and nothing else, while the text the button shows and
announces is derived from that fallback only when the current state has no tooltip of its own:

- `include/NStateButton.h:46-49` before the fix: `inline void setGeneralToolTip( const QString & _tooltip ) { m_generalToolTip = _tooltip; }`
  - the setter changes the input but never the derived value.
- `src/gui/widgets/NStateButton.cpp:73-86` before the fix: `changeState()` is the only place that sets the
  text - `setToolTip(tooltip.isEmpty() ? m_generalToolTip : tooltip)` at :80 and `setAccessibleName(toolTip())`
  at :81 - and its guard `state != m_curState` (:75) means it does nothing for the state already shown.

So after `addState(pixmap)` (state 0, no state tooltip) then `setGeneralToolTip("Loop points")`, the button
kept `toolTip() == ""` and `accessibleName() == ""` until its state changed - which the RED run below shows
(`Actual (button.toolTip()): ""`, `Expected: "Loop points"`).

The contract that makes this a defect, not a choice: the registration entry for the R8.5 work says "the
accessible name follows the state's tooltip (icon-only buttons such as the timeline's auto-scroll, loop-points
and stop-behaviour were announced as nothing)" (`tests/upstream-modifications.txt:1154-1155`), and the current
show/announce text is a pure function of (current state's tooltip, general fallback). A setter for one input of
a derived value must refresh it; two of the three timeline buttons (auto-scroll, loop-points) rely on the
fallback because their states carry no tooltip (`src/gui/editors/TimeLineWidget.cpp:135-146`).

## Fix

`include/NStateButton.h`, `src/gui/widgets/NStateButton.cpp` (`logs/fix.patch`):

- New private `NStateButton::applyStateToolTip()` holds the one rule: if there is a current state, set the
  tooltip to that state's own text or, when it has none, to `m_generalToolTip`, then set the accessible name
  from `toolTip()` (the same R8.5 line as before).
- `changeState()` calls it instead of the inlined pair of setters (identical order: tooltip, then name, then
  `setIcon`), so there is a single place that decides the text.
- `setGeneralToolTip()` is declared in the header and defined in the .cpp: it stores the fallback and calls
  `applyStateToolTip()`. No state: nothing to refresh (`m_curState == -1`), the text is used by the first
  `addState` -> `changeState(0)` as before.
- No signal is emitted by the setter (`changedState` stays a state-change signal; asserted).

Callers and siblings checked with fff: `setGeneralToolTip` has exactly two callers
(`src/gui/editors/TimeLineWidget.cpp:136`, `:145`), both before `addState`, where the refresh is a no-op and
the result is identical. `m_generalToolTip` has no other reader. `NStateButton.h` is included by
`src/gui/widgets/NStateButton.cpp`, `src/gui/editors/TimeLineWidget.cpp` and the test only (`grep '#include
"NStateButton.h"'` -> 3 hits), so `zene` and the test were both rebuilt. No undo step, no control command, no
save/load path, no audio-path code (this is widget code on the GUI thread; nothing is allocated on the audio
thread by this change).

## Regression test

`tests/src/gui/NStateButtonActivationTest.cpp` (the existing file for the area), new slots:

| Path | Test | Asserts |
| --- | --- | --- |
| normal (the finding) | `aGeneralToolTipChangeReachesTheCurrentState` | state 0 (no tooltip of its own) + `setGeneralToolTip` -> `toolTip()` and `accessibleName()` are the new text, twice; no `changedState` |
| state's own tooltip | `aGeneralToolTipChangeKeepsAStateToolTip` | state 0 with its own tooltip keeps it after the setter; the later `changeState(1)` (no tooltip) shows the new fallback |
| no state yet / reconfiguration | `aGeneralToolTipBeforeTheFirstStateIsUsedByIt` | `state() == -1`: the setter is safe, the first `addState` picks the text up |
| cleared fallback | `aClearedGeneralToolTipLeavesNoStaleName` | `setGeneralToolTip(QString())` leaves an empty tooltip and an empty name, not the old text |
| production widget + what a person sees | `theTimelineLoopButtonFollowsAGeneralToolTipChange` | the real `TimeLineWidget::addToolButtons` toolbar button: the setter changes `toolTip()`/`accessibleName()`, and the application's own tooltip path (`QHelpEvent` -> `QToolTip::text()`) shows the new text on the button |
| exhaustion | none | no resource is acquired or bounded here; there is no allocation, pool or id in this path |
| audio thread | n/a | `NStateButton` is a widget; it is never touched by process/render code (no `processImpl`, `play`, `renderNextPeriod` caller includes it) |
| platform | n/a | only `QString`, `QToolTip`, `QApplication` and `QHelpEvent`; no Qt-6-only API (`windowFlags() & Qt::WindowType_Mask` is Qt 5.15 and Qt 6) |

Deterministic: no clock, sleep, thread or timer. The tooltip is read from the event the test sends itself, and
the only seam is `Qt::WindowType_Mask` scanning of `QApplication::topLevelWidgets()` for the tooltip chip,
which is written only when `ZENE_PROOF_SCREENSHOT` names a path.

## Proof capture

`theTimelineLoopButtonFollowsAGeneralToolTipChange` with `ZENE_PROOF_SCREENSHOT=<png>` writes the tooltip chip
the real toolbar button shows after the general tooltip changed: 174x23 PNG reading
`Loop points of the play range` (I opened it), sha256 `f3be837bcd4aefdc8958465b0933111ea38137d725a626126cfbdd35682f2e4c`.
The chip is grabbed itself because the product's `window.screenshot` cannot reach it: the button's tooltip is a
separate top-level window of type `Qt::ToolTip` (the test finds it in `QApplication::topLevelWidgets()` by that
window type), while the handler grabs the main window or `QApplication::activeWindow()`
(`src/gui/ControlCommandsShell.cpp:406-419`) - this test constructs no `MainWindow`, so the command answers
`noInterface` there, and a tooltip window is not the active one. The main window in the same build, driven over
the control socket, is
`logs/loop-points-timeline.png` (1600x1000, `window.screenshot`, sha256
`6361ede86b40e50f4cadd11b4b83853c85e4316cce7249f95e3a32c72941a76f`): it shows the Arranger whose toolbar holds
the button, and nothing about it changes with this fix - the chip is the changed label.
No control command changes a general tooltip (the two callers above run once at construction and no
`ControlCommands*` file mentions tooltips), so the socket cannot drive this entry point itself; the GUI test
drives the production widget in the same offscreen Qt platform the socket runs under.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-209.r1/logs)

| # | Command | Log | Exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target NStateButtonActivationTest -j4` (RED, test only, before the fix) | build-1-red.log | 0 |
| 2 | `cd build/tests && ctest -R NStateButtonActivationTest --output-on-failure` (RED) | test-1-red.log | 8 (3 failed: `aGeneralToolTipChangeReachesTheCurrentState` x2, `aClearedGeneralToolTipLeavesNoStaleName`, `theTimelineLoopButtonFollowsAGeneralToolTipChange`; `Actual (button.toolTip()): ""`) |
| 3 | `cmake --build build --target zene NStateButtonActivationTest AccessibilityWalkTest -j4` (GREEN) | build-2-green.log | 0 |
| 4 | `cd build/tests && ctest -R "NStateButtonActivationTest\|AccessibilityWalkTest" --output-on-failure` | test-2-green.log | 0 (2/2 passed) |
| 5 | `git diff -- include/NStateButton.h src/gui/widgets/NStateButton.cpp > logs/fix.patch` | fix.patch (69 lines) | 0 |
| 6 | `git apply -R logs/fix.patch` | - | 0 |
| 7 | `cmake --build build --target NStateButtonActivationTest -j4` (with the fix reversed) | build-6-red.log | 0 |
| 8 | `cd build/tests && ctest -R NStateButtonActivationTest --output-on-failure` (with the fix reversed) | test-5-red.log | 8 (3 failures, same three; `Totals: 19 passed, 3 failed`) |
| 9 | `git apply logs/fix.patch` (restored; `git diff -- ... \| cmp - fix.patch` exit 0) | - | 0 |
| 10 | `cmake --build build --target zene NStateButtonActivationTest AccessibilityWalkTest -j4` (restored) | build-7-green.log | 0 |
| 11 | `cd build/tests && ctest -R "NStateButtonActivationTest\|AccessibilityWalkTest" --output-on-failure` (restored) | test-6-green.log | 0 (2/2 passed) |
| 12 | `ZENE_PROOF_SCREENSHOT=logs/loop-points-tooltip.png ./NStateButtonActivationTest theTimelineLoopButtonFollowsAGeneralToolTipChange` | shot-2.log | 0 (`Totals: 3 passed, 0 failed`) |
| 13 | `QT_QPA_PLATFORM=offscreen python3 logs/loop-points-harness.py build/zene logs` (real binary, control socket, `window.screenshot`) | harness-1.log | 0 (wrote 1600x1000) |
| 14 | `FEATURE_CHECK_LOG_DIR=logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 (`RESULT: PASS`, 8/8) |

An earlier identical cycle (build-3-reverse/test-3-reverse EXIT 0/8, build-4-green/test-4-green EXIT 0/0) ran
before the tooltip-path assertion and the proof capture were added to the test; the numbers above are the
final tree. `git status` after the cycle: only the four intended files modified.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: rows 6-8,
  `git apply -R` EXIT 0, build EXIT 0, `ctest` EXIT 8 with `Actual (button.toolTip()): ""` for the three new
  slot expectations. Restored: rows 9-11, `git apply` EXIT 0 (patch byte-identical), build EXIT 0, `ctest`
  EXIT 0, 2/2. The test uses only API present in both trees (`setGeneralToolTip`, `toolTip`,
  `accessibleName`, `addState`, `changeState`, `changedState`, `QHelpEvent`, `QToolTip::text`), so it compiles
  with the fix reversed.
- **Deterministic.** No clock, sleep, thread, process or randomness: a fixed two- or three-state button and one
  `QHelpEvent` the test sends itself; `QToolTip::text()` is read synchronously, no event-loop turn. The capture
  seam is `QApplication::topLevelWidgets()` filtered by window type, and it writes only under
  `ZENE_PROOF_SCREENSHOT`.
- **Complete, every caller and sibling.** `setGeneralToolTip`'s two callers (`TimeLineWidget.cpp:136`, `:145`)
  are before `addState` and behave identically (`aGeneralToolTipBeforeTheFirstStateIsUsedByIt`);
  `changeState` is the sibling and now shares `applyStateToolTip()` (state's own tooltip still wins:
  `aGeneralToolTipChangeKeepsAStateToolTip`); the wider type that flows on is `toolTip()` ->
  `accessibleName()`, both refreshed. The header and its definition changed together, and every includer
  (`NStateButton.cpp`, `TimeLineWidget.cpp` in `zene`, the test) was rebuilt.
- **No collateral damage.** No save/load, project-format, model or command path is touched, so old projects
  load and render as before. The setter still emits nothing (`changedState` count asserted 0); no limit or
  check was added, so no other caller can be refused. `AccessibilityWalkTest` (the R8.5 walk that holds the
  accessible names) passes in the same run (row 11).
- **Verdict evidence.** REAL, cited above: `include/NStateButton.h:46-49` and
  `src/gui/widgets/NStateButton.cpp:73-86` (the text is set only at :80-81) before the fix, plus the RED log's
  `Actual ...: ""`. The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE, so the conditional item does not
  apply; the same evidence is what makes it real.
- **Sibling commands.** No command file changed, so no command siblings apply; no undo step is added or moved.

## Other findings

None observed in the files this job touched.

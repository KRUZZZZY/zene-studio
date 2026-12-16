FIXED

# Cluster new-p14-396 — "a wheel burst that returns to its starting zoom leaves a no-op history entry"

## Verdict: REAL, fixed at the cause

The finding is real. `ArrangerZoom.cpp` kept a process-wide zoom history that `arrangement.zoom_back`
walks (`s_history`, `src/gui/ArrangerZoom.cpp:50`). A wheel burst joined it once, at its first effective
turn:

```cpp
// 8e48d6bd35:src/gui/ArrangerZoom.cpp:176-180 (the pre-fix code, the finding's line 155 after drift)
if (model->value() != before && !s_wheel.remembered)
{
	remember(before);
	s_wheel.remembered = true;
}
```

`s_wheel.remembered` then suppressed every later turn of the same gesture (`wheelZoom`, `:161-181`), so a
burst that came back to the zoom it started at left that starting zoom on top of `s_history` while the view
already stood on it. `takeEarlier(current, &earlier)` (`:237-246`) pops it and answers it, and
`zoomBack` applies it (`src/gui/ControlCommandsArrangerView.cpp:225-231`): `arrangement.zoom_back` replied
success, changed nothing, and pushed the same value onto `s_rewalked`, so the next `zoom_forward` was a
no-op too. The pinch sibling already had the guard the wheel lacked:
`finishPinch` records the start only `if (ended && currentValue != startValue)` (`:234`).

Reproduced before the change with the regression below: after the burst `historySize()` was 6 where it had
been 5 (`logs/test-09-red.log`), and the same shows in the real app (`logs/gui-27-negative-control.log`,
"after the burst: zoom 188 … history 6", "after Navigate > Zoom Back: zoom 188" — the click changed
nothing).

## The fix

`src/gui/ArrangerZoom.cpp:165-181` — the gesture now remembers the zoom it started at, and a turn that
comes back to it takes the entry off again:

```cpp
void recordWheelStart(int before, int after)
{
	if (s_wheel.remembered)
	{
		if (s_wheel.startValue != after) { return; }
		if (!s_history.isEmpty() && s_history.last() == s_wheel.startValue) { s_history.removeLast(); }
		s_wheel.remembered = false;
		return;
	}
	remember(before);
	s_wheel.remembered = true;
	s_wheel.startValue = before;
}
```

- `WheelGesture::startValue` (`:61`) is the extent the gesture recorded; `remembered` is cleared with the
  entry, so a burst that leaves again after coming back (`300 → 305 → 300 → 310`) re-records instead of
  ending with no entry at all. A burst that ends away from its start is untouched: one entry, as before.
- The `s_history.last() == startValue` test keeps the drop on the burst's own entry: if another zoom
  pushed on top of it in the same 400 ms the entry is left alone.
- `remember`'s tautology guard (`:73`), `pushPast`, `takeEarlier`, `takeNext`, `takeToggle` and
  `finishPinch` are unchanged; only the burst that made a no-op entry stops making one.

**Callers and siblings checked, all consistent:**
- `wheelZoom` has two product callers and both go through the fixed turn: the arranger's Ctrl+wheel
  (`src/gui/editors/SongEditor.cpp:508`) and the navigator's wheel (`src/gui/ArrangerNavigator.cpp:202`).
- The walk commands are unchanged: `arrangement.zoom_back` / `zoom_forward` / `zoom_toggle`
  (`src/gui/ControlCommandsArrangerView.cpp:218-260`) read the same history and now step over real changes
  only; `arrangement.zoom`'s own `remember(before)` (`:210`) is a different path and keeps its one entry.
- The pinch (`finishPinch`, `:232-235`) already skipped an unchanged pinch; the wheel now does the same.
- The value stays an `int` in the same `s_history` (`QVector<int>`), so no type or ABI question arises.

**Test seam.** `wheelZoom` still groups its turns with `QElapsedTimer`; the gesture's idle time is now read
in `wheelIdleMs()` (`:200-206`) and handed to `wheelTurn` (`:183-198`). `wheelZoomAfterIdle`
(`:215-219`, declared `include/ArrangerZoom.h:79`) is the same turn with the idle time given, compiled only
with `LMMS_TESTING` (the repo's seam convention: `tests/CMakeLists.txt:13,2944`), so a shipping build
carries no such symbol and behaves exactly as before (checked: the recorded compile line for
`src/gui/ArrangerZoom.cpp` with `-DLMMS_TESTING` removed compiles, `COMPILE_EXIT=0`,
`logs/build-32-shipping-compile.log`).

## Regression test

`tests/src/gui/ArrangerZoomBoundTest.cpp:260-293`, `aWheelBurstThatComesBackLeavesNothingToGoBackTo`
(declared last, so the walk-empty cases above it keep their order):

| Step | Driven | Asserted |
| --- | --- | --- |
| setup | `arrangement.zoom {pixels_per_bar: 300}` | the model moved, there is room for a notch in, `historySize() >= 1` |
| the finding's burst | `wheelZoomAfterIdle(+120, idle = WheelBurstMs+1)` then `(-120, idle = 0)`: one notch in and one back out, one gesture | the zoom is back at `start`, **`historySize() == history`** |
| the walk | `arrangement.zoom_back` | the zoom is the extent before the burst (`earlier`), not `start` |
| the sibling | a new gesture, one notch out, idle `WheelBurstMs+1` | `historySize() == walkedBack + 1`, and `zoom_back` returns to the extent it started from |

Test matrix: **normal path** — the sibling case above (a burst that ends away still leaves exactly one
extent), plus the file's existing `aWheelZoomIsContinuousAroundThePointer` in `ArrangerTimelineTest`
(one gesture, at most one entry, the tick under the pointer stays); **failure** — the finding's burst, RED
below; **exhaustion** — `requireFreshZoomWalk()` (`:98`) and the existing refused `zoom_back` /
`zoom_forward` cases; **reconfiguration** — the gesture boundary itself (idle `WheelBurstMs+1` starts a
gesture, idle 0 continues one) is the test's input, and the seam-leaving state is checked by the sibling
case; **audio thread** — nothing here runs there; **platforms** — Qt Widgets only, no Qt-6-only API, the
test runs offscreen (`tests/CMakeLists.txt:4598`), and `ArrangerZoomNoGestures` (which rebuilds every TU
including this header against a gesture-less Qt) passes.

The test is deterministic: no `QTest::qWait`, no clock, no thread. The gesture grouping is injected
through `wheelZoomAfterIdle`'s idle times, and the zoom is the model's own value.

## Commands run in this session and their exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-396.r1/logs`.

| # | Command (worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ArrangerZoomBoundTest -j4` (test added, product unchanged) | 0 | `build-06-red.log` |
| 2 | `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` | 8 (1 failed) | `test-09-red.log` |
| 3 | `cmake --build build --target ArrangerZoomBoundTest -j4` (with the fix) | 0 | `build-10-green.log` |
| 4 | `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` | 0 | `test-11-green.log` |
| 5 | `cmake --build build --target zene ArrangerZoomBoundTest ArrangerTimelineTest -j4` | 0 | `build-13-green-family.log` |
| 6 | `cd build/tests && ctest -R '^(ArrangerZoomBoundTest\|ArrangerTimelineTest\|ArrangerZoomNoGestures)$' --output-on-failure` | 0 (3/3) | `test-14-green-family.log` |
| 7 | 4b: `git diff -- include/ArrangerZoom.h src/gui/ArrangerZoom.cpp > logs/fix.patch` | 0 (1978 bytes) | this session, `fix.patch` |
| 8 | 4b: `git apply -R logs/fix.patch` | 0 | this session |
| 9 | 4b: `cmake --build build --target zene ArrangerZoomBoundTest -j4` (reverted) | 0 | `build-15-reverted.log` |
| 10 | 4b: `cd build/tests && ctest -R '^ArrangerZoomBoundTest$'` (reverted) | 8 | `test-16-reverted-red.log` |
| 11 | 4b: `git apply logs/fix.patch` | 0 | this session |
| 12 | 4b: `cmake --build build --target zene ArrangerZoomBoundTest -j4` (restored) | 0 | `build-17-restored.log` |
| 13 | 4b: `cd build/tests && ctest -R '^ArrangerZoomBoundTest$'` (restored) | 0 | `test-18-restored-green.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, every row PASS | `gates-19-feature-check.log` |
| 15 | GUI harness: `python3 logs/gui-wheel-burst.py build/zene tests logs` | 0 | `gui-25-harness-fixed.log`, again `gui-29-harness-final.log` |
| 16 | GUI negative control (patch reversed, `zene` rebuilt): the same harness | 1 | `gui-27-negative-control.log` |

Steps 7-13 are the 4b proof. With the product patch reversed the regression fails on the finding's own
assertion — `Actual (arrangerzoom::historySize()): 6`, `Expected (history): 5`,
`ArrangerZoomBoundTest.cpp(283)` (`test-16-reverted-red.log`, `CTEST_EXIT=8`); restored, the same test
passes (`test-18-restored-green.log`, `CTEST_EXIT=0`). The first RED run (step 2, before the fix was
written) failed on the same line with the same numbers (`test-09-red.log`).

Two earlier RED iterations are kept in the folder rather than hidden: `test-03-red.log` (my first version
compared `pixels_per_bar` with the zoom model's value; the model is a slider step, 300 px a bar is 188) and
`test-05-red.log`/`test-07-red.log` (setting up the walk with `arrangement.zoom {step: 40}`, which the
command refuses — `stepBoundProblem`, `ControlCommandsArrangerView.cpp:159-175`). The final test reads the
model's own value and needs neither assumption.

Rebuilt targets: `zene`, `ArrangerZoomBoundTest`, `ArrangerTimelineTest` (the targets that include
`include/ArrangerZoom.h` in this tree, plus the app itself). `ArrangerZoomNoGestures` is a ctest script,
not a build target. The header change is one `LMMS_TESTING`-only declaration; no product declaration,
signature or ABI changed.

## GUI evidence: the real wheel and the real menu item in the real app

`logs/gui-wheel-burst.py` starts `build/zene` with `--control-socket` on a private Xvnc display (`:97`,
`QT_QPA_PLATFORM=xcb`) and drives the changed entry point itself:

1. `arrangement.zoom {pixels_per_bar: 60}`, then `{pixels_per_bar: 300}` — a wide extent in the walk
   (model 118, 61 px a bar) and the finding's starting zoom (model 188, 303 px a bar).
2. `window.screenshot` before (`gui-burst-before.png`): the arranger ruler reads bars 1-3.
3. XTEST: a Ctrl+wheel-up notch over the arranger at screen (960, 550) to find it (zoom 188 → 198), then
   the finding's gesture — one notch in and one notch out, **both real wheel buttons inside
   WheelBurstMs**. Read back: zoom 188, `history` 5, the same as before the burst.
4. A real XTEST click on the **Navigate** menu word, then on **Zoom Back** (`gui-burst-menu-open.png` is the
   screen with the menu open; the driver asserts OCR reads "zoom back" in it).
5. Read back after the click: zoom **118 (61 px a bar)**, `history` 4, `forward` 1 — the walk stepped to
   the extent before the burst. `window.screenshot` after (`gui-burst-after.png`): the ruler now reads
   bars 1-12, the 5x denser view, which is the state the fix decides.

I opened both images: `gui-burst-before.png` shows bars 1, 2, 3 across the arranger; `gui-burst-after.png`
shows bars 1-12 across it. The negative control (row 16) is the same driver against the reversed patch:
after the burst `history` 6, and after the Zoom Back click the zoom was still 188 (the no-op step), so the
pair of images is a state the fix changes, not one it leaves alone.

| Image | sha256 |
| --- | --- |
| `gui-burst-before.png` (main window, 303 px a bar, the burst's start) | `2c75392b262b13ed6b3ce5939c33bab1f72a2b7734dccf78efa069f230eb28c0` |
| `gui-burst-menu-open.png` (screen: Navigate open, Zoom Back entry) | `c0b70dec5ed64b3efd05b6a6e91afee25030a0c1f5001af094cb30086774f353` |
| `gui-burst-after.png` (main window after Navigate > Zoom Back, 61 px a bar) | `d3af5d8ab7491ea3aef72f8734af1902ecdf8a2373ec7167ee4375e3b5a01f2f` |
| `gui-burst-after-screen.png` (the whole screen after the click) | `4ec2bb1553a70f7812c36a135befbae97b41a0978a3493b1a5bbca1661d774e7` |

The first harness run (`gui-20-harness.log`, `GUI_EXIT=1`) is kept: it drove the same gesture and printed
`after the burst: zoom 188 history 4` (no new entry), and failed only on my expectations written in
pixels-per-bar (`the setup zoom is 188, not 300`). The run was corrected to assert the model's own values
and the extent the walk actually holds.

## Gates

`feature_check.py`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity and file-length all PASS, `RESULT: PASS`
(`gates-19-feature-check.log`, `FEATURE_CHECK_EXIT=0`). No file was added, so no registration list needed an
edit; `include/ArrangerZoom.h`, `src/gui/ArrangerZoom.cpp` and
`tests/src/gui/ArrangerZoomBoundTest.cpp` were already in `tests/fork-sources.txt`.

## Self-check

`submit_check.py new-p14-396` at commit `8db530c5ce`: commits on the branch PASS, working tree clean
PASS, report PASS, tests added or changed PASS, gates PASS, `RESULT: PASS - submit`
(`logs/submit-30-check.log`, `SUBMIT_EXIT=0`). Its five items, answered:

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  (rows 8-10): `git apply -R fix.patch` exit 0, build exit 0, `ctest` **exit 8** —
  `Actual (arrangerzoom::historySize()): 6` vs `Expected (history): 5`,
  `ArrangerZoomBoundTest.cpp(283)` (`test-16-reverted-red.log`). Restored (rows 11-13): `git apply` exit 0,
  build exit 0, `ctest` **exit 0** (`test-18-restored-green.log`). The first RED, before the fix existed,
  failed identically (`test-09-red.log`, exit 8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
  `arrangerzoom::wheelZoomAfterIdle` (`include/ArrangerZoom.h:79`, `LMMS_TESTING` only): the test hands the
  burst its idle times, so "same gesture" is `0` ms and "new gesture" is `WheelBurstMs + 1` ms, and no
  `QElapsedTimer`, `QTest::qWait` or `QTRY_*` is involved. The zoom is the model's own integer value; the
  only other input is the extent the setup zoom leaves in the walk, asserted (`historySize() >= 1`,
  `start != earlier`), not assumed. (The external Python GUI driver sleeps; it is not a test.)
- **The fix is at the cause and complete: every caller and sibling checked and stays consistent.** The
  second caller of `wheelZoom`, the navigator's wheel (`src/gui/ArrangerNavigator.cpp:202`), goes through
  the same `wheelTurn` and is fixed with it; the arranger's Ctrl+wheel is `SongEditor.cpp:508`. The siblings
  of the recording are `remember` (its tautology guard is unchanged), `pushPast` (the forward stack),
  `takeEarlier`/`takeNext`/`takeToggle` (unchanged) and `finishPinch` (`:232-235`), which already skipped an
  unchanged pinch and now has a wheel that agrees with it. A burst that comes back and then leaves again is
  covered by clearing `remembered` with the entry (the sibling case in the test drives a fresh gesture from
  the extent it came back to). `s_wheel.startValue` is an `int` like `s_toggleValue`, the history stays
  `QVector<int>`, and the walk commands are untouched.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No save format, project file, model
  default, undo record, command, schema or limit was touched: the change is inside a UI gesture's
  bookkeeping. The saved `ui/songeditorzoom` value and every `arrangement.zoom` path read and write the
  same model as before. No new limit exists; the only new condition is "does this burst's last turn land on
  the extent it recorded", and it can only remove the entry that burst made.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable — the verdict is FIXED. The defect's code before the change is
  `8e48d6bd35:src/gui/ArrangerZoom.cpp:176-180` (record once, never drop) against
  `takeEarlier`'s unconditional pop (`:237-246` in the same file) and the pinch's guard
  (`:234`, `if (ended && currentValue != startValue)`).
- **Realtime, undo and commands.** Nothing on this path runs on the audio thread: `ArrangerZoom.cpp` is
  GUI-thread UI state (`s_wheel`, `s_history` are file statics touched only from `wheelEvent` and the
  command handlers), and the diff allocates nothing, locks nothing, waits nothing and logs nothing. The
  zoom walk is interface state, not the undo stack — `arrangement.zoom_back` is classed `NotMutating`
  (`src/core/ControlReversibilityTableCustomisation.cpp:146-152`) and this change adds or alters no undo
  step. No control command, schema or description was added or edited, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- **Registration and gates.** `include/ArrangerZoom.h`, `src/gui/ArrangerZoom.cpp` and
  `tests/src/gui/ArrangerZoomBoundTest.cpp` were already in `tests/fork-sources.txt` (and
  `tests/all-sources.txt`); no file was added, so no list needed an edit. `feature_check.py` PASS on every
  row (`gates-19-feature-check.log`, exit 0).
- **Old projects and the agent path.** The real app run (GUI evidence above) starts from a fresh project,
  saves nothing and quits with `project_modified: false`, so the loading path is untouched; the agent path is
  the same `arrangement.zoom_back` handler the walk test drives.

## Other findings

- `arrangement.zoom {'step': 40}` is refused although it would land inside the model's range
  (`stepBoundProblem` only refuses at the bound, so the refusal comes from the command's argument schema).
  Not touched here: it is outside this finding.
- The zoom model's unit is a slider step (0..`ZOOM_STEPS`, 195 in this tree), not pixels per bar; the
  finding's "zoom 300" is 188 there. Worth a doc line in `include/ArrangerZoom.h`, not changed here.

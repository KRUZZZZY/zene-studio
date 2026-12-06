FIXED

# Cluster gui-1201-menu-navigate-zoom-back — "Zoom Back suppresses its refusal notice in a visible agent run"

## Verdict: REAL, fixed at the cause

The refusal is real and typed; only the notice was dropped. Navigate > Zoom Back runs
`arrangement.zoom_back` (`src/gui/MenuBarExtras.cpp:75`), which refuses when the zoom walk has nothing
earlier: `takeEarlier` false → `ControlResult::failure(ControlErrorKind::NotFound, "no earlier zoom to go
back to")` (`src/gui/ControlCommandsArrangerView.cpp:220-231`). `CommandRun::announce` then returned before
creating the `TextFloat` whenever `ControlRegistry::isHeadless()` was true
(`src/gui/CommandRun.cpp:108-116`, the guard is line 112 in the pre-fix file). `isHeadless()` is true for
every agent instance, because `m_headless = isUnattendedRun()` (`src/core/ControlRegistry.cpp:124`;
`isUnattendedRun()` is `s_agentInstance || platformHasNoDisplay()`, `src/core/UnattendedRun.cpp:83`,
documented at `include/UnattendedRun.h:31-36,51-57`). The patrol's GUI-check launch is an agent instance
with a *visible* window (`--control-socket`), so it was marked unattended even though a display was there
to read a notice on.

The registry already keeps the two questions apart: `m_displayAvailable = hasDisplay()`
(`src/core/ControlRegistry.cpp:125`), `isHeadless()` = "nobody can answer a dialog", `isDisplayAvailable()`
= "a window can be shown" (`include/ControlRegistry.h:176-183`), and `requires: display` has followed the
display alone since gui-1030. A notice is read, never answered, so it asks for the second: `announce` now
gates on `isDisplayAvailable()`.

Why this is not FALSE-POSITIVE: the earlier accepted report for the same symptom on Fit Selection
(`docs/qwen-fixes-2026-10/cluster-gui-1114-menu-navigate-fit-selection.md:145-150`) closed that finding on
the command's behaviour and named this announcement change as "a separate cross-cutting decision (it would
change every menu command's behaviour, not Fit Selection)". This unit is that decision for the notice: the
same rule now holds for every menu entry. The command's own behaviour — a typed `NotFound`, the zoom
untouched — was already correct and is unchanged.

## The fix

`src/gui/CommandRun.cpp:108-118`:

```cpp
	logHeadlessRefusal(call, result);
	// A notice is read, never answered, so it asks for a display - not for the person isHeadless() also asks
	// about: an agent instance with a visible window (--control-socket) floats its refusals too (gui-1201).
	// No display to float it on (a tool embedding the registry, an offscreen run): nothing to show.
	if (!ControlRegistry::instance()->isDisplayAvailable() || getGUI() == nullptr || (result.ok && !call.showResult))
	{
		return;
	}
```

- `logHeadlessRefusal` (`src/gui/CommandRun.cpp:59-65`) still writes the `qWarning` for an unattended run,
  so the log line the agent reads is kept; an agent instance on a display now gets both the line and the
  notice.
- The old gate is the only way the notice was lost: `TextFloat::displayMessage` (`:120-121`) and the rest
  of `announce` are unchanged.
- The contract comment on the declaration is updated with the behaviour
  (`include/CommandForm.h:179-184`). That header edit is a doc comment only — no declaration, no ABI.
- Callers and siblings: `announce` has exactly one caller, `runCommand` (`src/gui/CommandRun.cpp:136`), which
  every menu path goes through (`addCommandAction:147-158`, `addCommandChoices:170-190`, the
  `installNavigateMenu` entries at `src/gui/MenuBarExtras.cpp:73-100`). There is no other
  `TextFloat::displayMessage` in product code, so the change is the family's one rule, not a special case
  for Zoom Back. The flag setters are unchanged (`isHeadless`/`setHeadless`/`isDisplayAvailable`/
  `setDisplayAvailable`, `include/ControlRegistry.h:176-183`).
- Nothing else moves: no command id, schema, description or snapshot changed; no control command was added;
  no undo step is involved (a refused zoom writes nothing, and `remember()` is only reached after a
  successful zoom, `ControlCommandsArrangerView.cpp:209`); nothing runs on the audio thread — `announce` is
  GUI-thread menu code and the only allocation is the `TextFloat` it already made.

## Regression tests

In the existing GUI test for this area, `tests/src/gui/ArrangerZoomBoundTest.cpp` (declared first so the
zoom walk starts empty, with the emptiness asserted rather than assumed):

| Case | Line | What it drives | Fails without the fix |
| --- | --- | --- | --- |
| `zoomBackWithoutHistoryFloatsItsRefusalInAVisibleAgentRun` (the finding) | `:166` | `AgentOnADisplay` (`setHeadless(true)`, `setDisplayAvailable(true)`), the real `Navigate > Zoom Back` `QAction::trigger()`, then reads the `TextFloat`s | yes — "a visible agent run floated ''" |
| `zoomForwardWithoutHistoryFloatsItsRefusalInAVisibleAgentRun` (the sibling) | `:179` | same session, the real `Zoom Forward` entry | yes — "no later zoom" missing |
| `aRefusalWithoutADisplayFloatsNothing` (no collateral change) | `:193` | `setHeadless(true)` + `setDisplayAvailable(false)` (offscreen / a tool embedding the registry): nothing floats, as before | no (guards the untouched path) |

Test matrix: **normal path** — a person at a display (`headless` false) is covered by the file's existing
`zoomInAtTheMaximumIsRefusedAndSaysSo` and its `Zoom In` `QAction`; **failure** — the back refusal above;
**exhaustion** — a fresh zoom walk (`requireFreshZoomWalk`, `:98`, asserts `historySize()==0` and
`forwardSize()==0`) and the no-display path; **reconfiguration** —
`AgentOnADisplay` (`:106`) saves headless and display and restores both on every exit, and the no-display
case switches `setDisplayAvailable(false)` then restores; **audio thread** — nothing on this path runs
there; **platforms** — Qt Widgets `QAction`/`QMenu`/`QWidget::grab`, no Qt-6-only API, runs on the offscreen
platform.

Helpers are small and linear (`requireFreshZoomWalk` CCN 1, the `AgentOnADisplay` ctor/dtor, the test
functions); complexity gate: no new item in my files.

## Commands run in this session and their exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-menu-navigate-zoom-back-697aa92bb98f.r1/logs`.
(Files `01`-`10` in that folder predate this session; every result below was produced and read now.)

| # | Command (worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ArrangerZoomBoundTest -- -j4` | 0 | `build-11-red-test.log`, `build-13-red-test2.log` |
| 2 | `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` (test present, product unchanged) | 8 (2 failed: `a visible agent run floated ''`) | `test-14-red2.log` |
| 3 | `cmake --build build --target zene ArrangerZoomBoundTest GrooveMenuTest CommandFormTest HelpAccessTest PanelShortcutsTest ArrangerTimelineTest -- -j4` | 0 | `build-15-green.log` |
| 4 | `cd build/tests && ctest -R '^(ArrangerZoomBoundTest\|GrooveMenuTest\|CommandFormTest\|HelpAccessTest\|PanelShortcutsTest\|ArrangerTimelineTest)$' --output-on-failure` | 0 (6/6) | `test-16-green-family.log` |
| 5 | `cd build/tests && ./ArrangerZoomBoundTest zoomBackWithoutHistory… zoomForwardWithoutHistory… aRefusalWithoutADisplayFloatsNothing` | 0 (`Totals: 5 passed, 0 failed`) | `test-17-green-cases.log` |
| 6 | 4b: `git diff -- src/gui/CommandRun.cpp include/CommandForm.h > logs/fix.patch` | 0 (2076 bytes) | `4b-reversal.log` |
| 7 | 4b: `git apply -R logs/fix.patch` | 0 | `4b-reversal.log` |
| 8 | 4b: `cmake --build build --target zene ArrangerZoomBoundTest -- -j4` (reverted) | 0 | `build-18-reverted.log` |
| 9 | 4b: `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` (reverted) | 8 | `test-19-reverted-red.log` |
| 10 | 4b: `git apply logs/fix.patch` | 0 | `4b-reversal.log` |
| 11 | 4b: `cmake --build build --target zene ArrangerZoomBoundTest -- -j4` (restored) | 0 | `build-20-restored.log` |
| 12 | 4b: `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` (restored) | 0 | `test-21-restored-green.log` |
| 13 | `cmake --build build --target CollabPanelTest ToolMenuAtPointerTest -- -j4` | 0 | `build-25-more-family.log` |
| 14 | `cd build/tests && ctest -R '^(CollabPanelTest\|ToolMenuAtPointerTest)$' --output-on-failure` | 0 (2/2) | `test-26-more-family.log` |
| 15 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, every row PASS | `gates-22-feature-check.log` |
| 16 | GUI harness: `<clef-venv>/bin/python3 logs/gui-navigate-zoom-back.py build/zene tests logs` | 0 | `gui-24-harness-pass.log` |

Steps 6-12 are the 4b proof in one script (`4b-reversal.sh`, `SCRIPT_EXIT=0`): with the product patch
reversed the regression fails (exit 8), with it applied the same test passes (exit 0). The reverted failure
is the same two cases ("a visible agent run floated ''").

Rebuilt targets: `zene`, `ArrangerZoomBoundTest`, `GrooveMenuTest`, `CommandFormTest`, `HelpAccessTest`,
`PanelShortcutsTest`, `ArrangerTimelineTest`, `CollabPanelTest`, `ToolMenuAtPointerTest`. The header edit is
a doc comment, so no declaration or ABI changed and no consumer can behave differently; the other GUI test
binaries that include `CommandForm.h` are not built in this tree (checked with `ls build/tests` for
`CommandPaletteTest`, `DevicePanelTest`, `EffectDeviceMenuTest`, `LibraryMenusTest`, `OscServerMenuTest`,
`RackMenuTest`, `RealtimeExportMenuTest`, `MixerStripFeaturesTest`, `InspectorAddInsertCaptureTest`,
`ControllerMappingEditorTest`, `PluginShortcutsTest`, `MasteringChoicesGuiTest`, `MixerWindowsTest` and the
rest — none is present), so rebuilding them was not possible here.

## GUI evidence: the real menu item, clicked in the real app

`logs/gui-navigate-zoom-back.py` starts `build/zene` with `--control-socket` on a private Xvnc display
(`:98`, `QT_QPA_PLATFORM=xcb`) — the finding's session: an agent instance with a visible window — and
drives the *menu item*, not the control command:

1. `window.screenshot {window: "main"}` before anything (`gui-zoom-back-before.png`);
2. a real XTEST left click on the menu bar's **Navigate** word (its box read from the PNG with tesseract:
   window (195, 16)); the screen grab `gui-zoom-back-menu-open.png` shows the open Navigate menu with
   **Zoom Back** in it, and the driver asserts "zoom back" is in that text;
3. a real XTEST click on **Zoom Back** (screen (211, 108)); after the menu closes the screen grab
   `gui-zoom-back-notice-screen.png` shows the notice *Zoom Back — no earlier zoom to go back to* over the
   window, and the driver asserts the OCR text contains "earlier zoom" and "go back" (tesseract reads it as
   "o earlier zoom to go backto" on the dark theme, which is why the check is on the letters, not a phrase);
4. `window.screenshot {window: "main"}` after the click (`gui-zoom-back-after.png`), then `control.quit`.

The first harness run (`gui-23-harness.log`, `GUI_EXIT=1`) is kept: its OCR phrase check was too strict
(`no earlier zoom` vs the OCR's `o earlier zoom`), while its image already showed the notice; the check was
loosened to the letters and the run repeated clean (`gui-24-harness-pass.log`, `GUI_EXIT=0`). I looked at
both images: the notice is there, at the lower left, in an agent run with a visible window.

| Image | sha256 |
| --- | --- |
| `gui-zoom-back-before.png` (main window, product `window.screenshot`) | `5528fdacae0db12defed88af40cf17b5b186508618bdf645b4939d37e76eed9e` |
| `gui-zoom-back-menu-open.png` (screen: Navigate open, Zoom Back entry) | `afd16044326a487dcaddd0a478e5fa9d35fb05cfbb021c4c0d1ad3a2f7623a61` |
| `gui-zoom-back-notice-screen.png` (screen: the refusal notice, the fix in use) | `a26f80a0748af5f5d7237f47c7728560d0fabc35b5be788654ee7d991246a964` |
| `gui-zoom-back-after.png` (main window after, product `window.screenshot`) | `d13154e684be89e327db6e2f9aa787b3ae5b7e826a4889a144571d99eec4cfe5` |

## Self-check

`submit_check.py` for this unit: commits on the branch PASS, working tree clean PASS, report PASS, tests
added or changed PASS, gates PASS, `RESULT: PASS - submit` (`submit-28-check.log` `SUBMIT_EXIT=0`, and again after this report's last edit
in `submit-31-final.log` `SUBMIT_EXIT=0`). Its five items, answered:

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Without
  the product change: `test-14-red2.log`, `CTEST_EXIT=8`, `FAIL! …
  zoomBackWithoutHistoryFloatsItsRefusalInAVisibleAgentRun() 'shown.contains("no earlier zoom")' returned
  FALSE. (a visible agent run floated '')`, and again in the 4b reversal (`test-19-reverted-red.log`,
  `REVERTED_CTEST_EXIT=8`). With it: `test-16-green-family.log` `CTEST_EXIT=0` (6/6),
  `test-21-restored-green.log` `RESTORED_CTEST_EXIT=0`, and the three cases individually in
  `test-17-green-cases.log` (`EXIT=0`, `Totals: 5 passed, 0 failed`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the real entry point: it
  calls `QAction::trigger()` on the `Navigate > Zoom Back` action `installNavigateMenu` built, and
  `announce()` creates the `TextFloat` before returning, so the case reads the floats synchronously after
  `QCoreApplication::processEvents()` — no `QTest::qWait`, no `QTRY_*`, no timers, no threads. The state is
  injected, not waited for: `ControlRegistry::setHeadless(true)` / `setDisplayAvailable(true)` set the
  session (`AgentOnADisplay`), and `requireFreshZoomWalk` asserts `historySize()==0` and `forwardSize()==0`
  rather than assuming the test order. The order of the slots is fixed (declared first) and no case depends
  on a clock. (The only sleeps are in the external Python GUI driver, which is not a test.)
- **The fix is at the cause and complete: every caller and sibling checked and stays consistent.** `announce`
  has one caller (`runCommand`, `CommandRun.cpp:136`) and product code has one `TextFloat::displayMessage`
  (`:120-121`); every menu entry reaches it through `addCommandAction`/`addCommandChoices`
  (`:147-190`) and `installNavigateMenu` (`MenuBarExtras.cpp:73-100`). The siblings are the same walk — Zoom
  Forward is a second regression case, Zoom Toggle/Nudge/Next-Clip/Next-Marker share the one rule, and
  `zoomBack`/`zoomForward` (`ControlCommandsArrangerView.cpp:220-245`) are unchanged. The two flags and
  their setters are unchanged (`include/ControlRegistry.h:176-183`), so no caller of them shifts meaning.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** No save format, project file, undo record,
  command, schema or limit was touched; the only new condition is a UI predicate ("can a window show a
  notice"). A displayless run still floats nothing and still logs the refusal — asserted by
  `aRefusalWithoutADisplayFloatsNothing` and by `HelpAccessTest::aRefusedHelpMenuItemSaysSoInTheLog`, which
  still passes. There is no new limit, so no caller can be newly rejected.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable — the verdict is FIXED. The code that shows the defect before the change is
  `src/gui/CommandRun.cpp:112` (`isHeadless()` in the guard) against
  `src/core/ControlRegistry.cpp:124-125` (`m_headless = isUnattendedRun()`, `m_displayAvailable =
  hasDisplay()`), with the refusal at `src/gui/ControlCommandsArrangerView.cpp:225-228`.
- **Realtime, undo, commands.** `announce` is GUI-thread menu code; it allocates only the `TextFloat` it
  already allocated, and nothing here runs per audio period. A refused zoom writes nothing, so undo is
  untouched. No control command, schema or description was added or edited, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- **Registration and gates.** `src/gui/CommandRun.cpp` and `include/CommandForm.h` are already in
  `tests/fork-sources.txt` (and `tests/all-sources.txt`); no file was added, so no list needed an edit.
  `feature_check.py`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity and file-length all PASS (`gates-22-feature-check.log`,
  `FEATURE_CHECK_EXIT=0`).
- **GUI entry point.** Changed under `src/gui`: the harness above drives the real Navigate > Zoom Back menu
  item with XTEST and captures the notice; its command and exit code are in row 16 of the table, the images
  and their sha256 above.

## Files committed

- `src/gui/CommandRun.cpp` (the fix)
- `include/CommandForm.h` (the declaration's contract comment)
- `tests/src/gui/ArrangerZoomBoundTest.cpp` (the three cases and their helpers)
- `docs/qwen-fixes-2026-10/cluster-gui-1201-menu-navigate-zoom-back-697aa92bb98f.md` (this report)

## Other findings

- `src/gui/CommandRun.cpp` now floats *any* notice (including a `showResult` success summary) in an agent
  instance on a display, not just refusals, because the rule is about what a notice needs. This is the
  cross-cutting decision gui-1114 named; if the product wants success summaries to stay a person's echo in
  agent runs, that is a separate unit.
- The same suppression was reported and closed as FALSE-POSITIVE for Fit Selection (`gui-1114`) and, per
  that report, triaged by Luna for the other Navigate items; those reports stayed true about the *commands*
  (which refuse correctly) but the notice suppression they documented is what this unit changes.

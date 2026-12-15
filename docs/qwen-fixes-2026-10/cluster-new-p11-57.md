FIXED

# cluster new-p11-57 — an icon-only toolbar button hid its popup actions from `control.surface_report`

Verdict: **REAL**, fixed at the cause in `src/core/ControlCommandsSurface.cpp` (`collectToolButton`), with a
regression test in the existing area test `tests/src/gui/AgentSurfaceReportTest.cpp`.

## The defect, as code

`collectToolButton()` is the only place the surface report looks at a toolbar button; `collectToolbar()` calls it
for every `QToolButton` under the shell's `mainToolbar` widget (`src/core/ControlCommandsSurface.cpp:242`). Before
this fix (branch line 213 is again the function signature; the early return was at 219-222) it read:

```cpp
	QString text = action != nullptr ? displayText(action->text()) : QString();
	if (text.isEmpty()) { text = displayText(button->toolTip()); }
	if (text.isEmpty())
	{
		return; // a pure icon with no label is not nameable
	}
	QMenu* menu = button->menu();
```

The button's own entry cannot be named without a label, but the `return` came *before* `button->menu()` was read, so
`collectMenu()` never ran for that button and none of its popup actions reached `control.surface_report`. This
contradicts the contract this file states for itself (file header, lines 1-16: "reports one entry per user-visible
action", the toolbar's popup menus included).

The bug is latent in the shipped window today — every button of the real strip gets a tooltip in
`ShellHeader::addButton` (`src/gui/shell/ShellChrome.cpp:267`, reached from `src/gui/shell/ShellChrome.cpp:246` and
`src/gui/MainWindow.cpp:614`) — which is why the live report does not change (see the `agent_surface` gate below).
It bites the moment a toolbar button is icon-only, which is exactly what the existence of the branch allows.

## The fix

```diff
 	QAction* action = button->defaultAction();
+	QMenu* menu = button->menu();
 	QString text = action != nullptr ? displayText(action->text()) : QString();
 	if (text.isEmpty()) { text = displayText(button->toolTip()); }
-	if (text.isEmpty())
-	{
-		return; // a pure icon with no label is not nameable
-	}
-	QMenu* menu = button->menu();
+	// A pure icon is not nameable by itself, but the menu it opens is: those actions are part of the
+	// surface a person sees, so they are collected even when the button's own entry has to be skipped.
 	const bool container = menu != nullptr && action == nullptr && button->popupMode() == QToolButton::InstantPopup;
-	if (!container) { appendToolButtonItem(button, text, bar, barClass, out); }
+	if (!text.isEmpty() && !container) { appendToolButtonItem(button, text, bar, barClass, out); }
 	if (menu == nullptr) { return; }
 	if (container) { emit menu->aboutToShow(); }
 	collectMenu(menu, out);
```

`src/core/ControlCommandsSurface.cpp:217-226` now: the menu is read first, a button whose label is empty is skipped
only as an *entry* (`:223`), and a menu is collected whenever the button has one (`:224-226`), including the
`aboutToShow` rebuild of a menu that is filled as it opens (`:225`). Every labelled button takes exactly the path it
took before; the `QToolBar` sibling path (`:247-250`, `collectActions`) and the menu walker
(`collectActions`/`collectMenu`) are untouched.

## Test matrix (step 3)

| Path | Case | Where |
|---|---|---|
| normal | an icon-only `InstantPopup` button (no text, no tooltip) with two menu actions → both actions reported under the menu's container label, and no nameless entry for the button itself | `iconOnlyButtonReportsItsPopupMenu` |
| normal, reconfiguration | a menu filled from `QMenu::aboutToShow` (the `project_tools` pattern) → built before the walk; asking twice reports the action once | `iconOnlyButtonBuildsItsPopupMenuFirst` |
| failure / no-label guard | a button with neither a label nor a menu → still not reported | `unlabelledButtonWithoutAMenuIsNotReported` |
| failure (pre-fix) | both popup tests fail without the product change — see the exit codes below | `test-6-reverted.log` |
| exhaustion | not applicable: the walk has no counts, limits or pools, and the report adds no limit or check | — |
| audio thread | not applicable: this is the GUI-side handler of `control.surface_report`, reached only from the control socket / registry on the GUI thread; it neither runs per period nor allocates in a render path | — |
| platform | only Qt 5.15-era API (`QToolButton::InstantPopup`, `QMenu::aboutToShow`, `findChildren`), no Qt-6-only call, no POSIX path; builds under the same target as before | build logs below |

## Evidence: commands and exit codes (copied from the logs)

All logs live in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-57.r1/logs/`. Every command was run from the
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-57` unless it says
`build/tests`.

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before any change) | `gates-0-baseline.log` | 0 (all gates PASS) |
| 2 | `cmake --build build --target AgentSurfaceReportTest --parallel 4` (test added, product unchanged) | `build-1-red.log` | 0 |
| 3 | `cd build/tests && ctest -R AgentSurfaceReportTest --output-on-failure` (test added, product unchanged) | `test-1-red.log` | **8** — `FAIL! : AgentSurfaceReportTest::iconOnlyButtonReportsItsPopupMenu() ... (the popup menu of an icon-only toolbar button is missing from the surface report)` and `iconOnlyButtonBuildsItsPopupMenuFirst() Actual 0, Expected 1` |
| 4 | `cmake --build build --target AgentSurfaceReportTest --parallel 4` (with the fix) | `build-2-green.log` | 0 |
| 5 | `cd build/tests && ctest -R AgentSurfaceReportTest --output-on-failure` | `test-2-green.log` | 0 |
| 6 | `cmake --build build --target zene --parallel 4` (rebuild the app the gate drives) | `build-3-zene.log` | 0 |
| 7 | `cd build/tests && ctest -R '^agent_surface$' --output-on-failure` (the live-surface baseline gate) | `test-3-agent-surface.log` | 0 |
| 8 | `cmake --build build --target ControlSurfaceReferenceTest --parallel 4` (that binary was missing from this build tree, so the family first ran it as `Not Run`) | `build-4-surface-reference.log` | 0 |
| 9 | `cd build/tests && ctest -R '^(AgentSurfaceReportTest\|ControlSurfaceHardening\|ControlSurfaceReferenceTest\|ControlShell\|ControlAccessibleShell)$' --output-on-failure` | `test-5-family.log` | 0 (5 of 5 passed) |
| 10 | `git diff -- src/core/ControlCommandsSurface.cpp > .../fix.patch` then `git apply -R .../fix.patch` | `step4b-revert.log` | 0, 0 |
| 11 | `cmake --build build --target AgentSurfaceReportTest --parallel 4` (product change reverted) | `build-5-reverted.log` | 0 |
| 12 | `cd build/tests && ctest -R AgentSurfaceReportTest --output-on-failure` (reverted) | `test-6-reverted.log` | **8** — the same two failures as #3 |
| 13 | `git apply .../fix.patch` then `cmake --build build --target AgentSurfaceReportTest zene --parallel 4` | `step4b-restore.log`, `build-7-restored-rerun.log` | 0, 0 |
| 14 | `cd build/tests && ctest -R AgentSurfaceReportTest --output-on-failure` (restored) | `test-7-restored.log` | 0 |
| 15 | `cd build/tests && ctest -R '^(AgentSurfaceReportTest\|ControlCommandsSnapshot)$' --output-on-failure` (the snapshot canary, unmoved: no command added) | `test-8-final-green.log` | 0 (2 of 2 passed) |
| 16 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (with the fix) | `gates-1.log` | 0 — fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS |

`test-4-family.log` (exit 8) is the same family run before `ControlSurfaceReferenceTest` had been built in this
tree; ctest reported `Unable to find executable ... ControlSurfaceReferenceTest` → `Not Run`, which is a build-tree
gap, not a failure of this change. Command #8 built it and #9 is the same family green.

## Self-check

**ASK — the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Command #10 reverted only `src/core/ControlCommandsSurface.cpp` (`git apply -R fix.patch`, exit 0), #11 rebuilt
(exit 0), #12 ran the test: **exit 8**, with
`FAIL! : AgentSurfaceReportTest::iconOnlyButtonReportsItsPopupMenu() 'reportHas(... "From a template")' returned FALSE`
and `iconOnlyButtonBuildsItsPopupMenuFirst() Actual 0 / Expected 1`. Command #13 restored the patch (`git apply`, exit
0), #14 reran it: **exit 0**. The same pair is also in #2/#3 (test present, product untouched: exit 8) and #4/#5
(product fix: exit 0).

**ASK — the test is deterministic: no wall-clock timing, sleeps or races.**
No timer, no `QTest::qWait`, no sleep, no thread. The test builds a `QToolButton` as a child of the live
`mainToolbar` widget, gives it a menu, and calls `control.surface_report` synchronously through the same registry
path the existing test in the file uses (`setHeadless(false)` → `invoke` → `setHeadless(previous)`). The one
"lazy build" seam is `QMenu::aboutToShow`, which the walker emits itself (`ControlCommandsSurface.cpp:225`) and which
the test connects to fill the menu — a direct synchronous signal, not a timer. Each slot removes its button through a
small RAII guard, including on an early `QVERIFY` return.

**ASK — the fix is at the cause and complete: callers and siblings checked.**
- `collectToolButton` has exactly one caller, `collectToolbar` (`ControlCommandsSurface.cpp:242`); no other code path
  builds a toolbar item, and `appendToolButtonItem` is called only from `collectToolButton` (unchanged semantics for
  every labelled button).
- Sibling paths into the same report, checked and untouched: the menu walker `collectActions`/`collectMenu`
  (`:161-192`) already recurses into a submenu whatever the parent action's text says; the `QToolBar` branch
  (`:247-250`) works on `QAction`s, not buttons; menu-bar collection is separate (`:266-275`).
- The wider value: an item's `text` is what the agent-surface gate keys on, so a nameless button would be a new
  unregistered entry — the fix deliberately keeps skipping the button's own entry (`:223`) and the test asserts it
  (`!reportHasObjectName(actions, "iconOnlyPopupButton")`).
- No header changed, so no other target needed rebuilding beyond `zene` and the two tests (commands #6, #8).

**ASK — no collateral damage.**
This command only reads the window; it touches no save, load, model or undo path, and adds no limit or check that
another caller could hit. The real surface is unchanged: every button of the shipped strip carries a tooltip
(`ShellChrome.cpp:267` set from `ShellChrome.cpp:246` and `MainWindow.cpp:614`), so the anti-drift gate that reflects
the live window against `tests/agent-surface-baseline.txt` still passes with the fix in place (command #7, exit 0,
`agent_surface`). `ControlCommandsSnapshot` still passes, i.e. no command was added or moved (command #15).

**ASK — "if your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract".**
Not applicable: the verdict is FIXED, and the defect was reproduced by the failing test before the change
(commands #10-#12).

**ASK — sibling commands in the command files changed.**
`src/core/ControlCommandsSurface.cpp` registers exactly one command, `control.surface_report` (the `control.*`
group, which the check itself excludes as a sibling set). Its registration, args/result schema and handler are
unchanged: only the private helper `collectToolButton` differs, and `ControlCommandsSnapshot` is green (#15).

## Other findings

- `ControlSurfaceReferenceTest` is registered in `build/tests` but its binary had never been built in this build
  tree, so a plain `ctest -R ...` reports it as `Not Run` (log `test-4-family.log`). Building the target fixes it
  (command #8). Not a defect of this change, not touched.
- `test-1-red.log` (the only log that prints the binary's output, because ctest shows it for a failing test) carries
  the teardown warning `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative sizes (0,-32) are not possible`
  from `AgentSurfaceReportTest::cleanupTestCase()`, which tears the Engine down. Nothing asserts on it and it belongs
  to the existing GUI harness, not to the toolbar reflection.

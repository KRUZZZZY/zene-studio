FALSE-POSITIVE

# new-p14-312: The shell's focused-panel state can become stale

## Verdict evidence (code read this session)

The finding claims (a) `onFocusChanged()` only recognises panels parented under the shell, so a
detached panel's focus never updates `m_layout.focused()`, and (b) docked focus changes do not
persist, so a restart can restore an old focus. Both legs are false in the current code:

1. **Detached descendant focus is recorded.** `panelOf` walks ancestors checking each for a
   `ShellPanel` before reaching the stop widget or nullptr (`src/gui/shell/Shell.cpp:99-106`).
   Mounted content is parented to its frame (`src/gui/shell/ShellPanel.cpp:102`), and detach
   reparents the frame into its own window (`src/gui/shell/ShellFloating.cpp:268-275`:
   `own = new QWidget(this, Qt::Window)`, `frame->setParent(own)`), so a focusable descendant's
   chain still meets its `ShellPanel` first. `Shell` connects application-wide `focusChanged`
   (`src/gui/shell/Shell.cpp:127`) and `onFocusChanged` calls `m_layout.setFocused(id)` plus
   `setFocusedPanel` on every frame with no ancestry gate (`src/gui/shell/Shell.cpp:458-465`);
   `state()` reports that value as `focused` (`src/gui/shell/Shell.cpp:451`). Proven by the new
   test below.

2. **Focused is session-only state, never saved.** `ShellLayout::save()` inserts only view,
   per-view regions, launcher and pinned (`src/gui/shell/ShellLayout.cpp:299-316`); `restore()`
   never reads or writes `m_focused` (`src/gui/shell/ShellLayout.cpp:318-339`), and `snapshot()`
   is built from that same `save()` (`src/gui/shell/Shell.cpp:467-478`). There is no saved focus
   to resurrect after a restart, so the absence of a `persist()` call in `onFocusChanged` is
   harmless. `focused()` is documented as "Panel that most recently took focus (empty until one
   does)" (`include/ShellLayout.h:114-116`) — last-focused semantics, matching its consumers:
   `MainWindow::refocus()` restores it only when the frame is visible and has content
   (`src/gui/MainWindow.cpp:1446-1456`), Ctrl+Shift+F guards with visibility/detached and falls
   back to the view centre (`src/gui/shell/ShellFloating.cpp:229-235`), and
   `panelToFocus` treats an absent/off-screen value as "from outside the panels"
   (`src/gui/ControlCommandsWorkspace.cpp:239-243`). Adding `persist()` to `onFocusChanged`
   would write the whole snapshot JSON to the config on every focus change
   (`src/gui/shell/Shell.cpp:504-510`) for no saved-state benefit.

Residual ambiguity (documented semantics, not a defect): activating a detached window's title
bar with no descendant taking keyboard focus yields `focusChanged` outside the frame, so the
last-focused panel persists. That is the documented most-recently-focused contract above; if the
owner wants window activation to count as panel focus, the hook is `FloatWatcher::eventFilter`
(`src/gui/shell/ShellFloating.cpp:65-71`, currently Close/Move/Resize), not `panelOf`/`persist()`.

## Regression tests added (both legs of the finding)

- `tests/src/gui/ShellFloatButtonTest.cpp::focusInsideADetachedPanelBecomesTheShellsFocusedPanel`
  — focuses the Arranger, detaches the Inspector, activates its floating window and puts keyboard
  focus into its content, then asserts `model().focused()`, `state()["focused"]` and the frames'
  `isFocusedPanel()` all name the Inspector. Deterministic: `focusChanged` is synchronous;
  `QTest::qWaitForWindowActive`/`qWaitFor` are Qt's own focus synchronisation hooks, no sleeps.
- `tests/src/gui/ShellLayoutTest.cpp::focusedIsSessionStateNotSavedLayout` — `setFocused("mixer")`,
  `save()`, asserts the saved map has no `focused` key and a restored layout's `focused()` is empty.

## Commands and exit codes (logs in .../runs/new-p14-312.r1/logs/)

- `cmake --build build --target ShellFloatButtonTest ShellLayoutTest -j4` → EXIT=0 (build-1.log)
- `ctest -R ShellLayoutTest` (from build/tests, QT_QPA_PLATFORM=offscreen) → EXIT=0 (test-2.log)
- Sensitivity probe: inserted the finding's described defect into `Shell::onFocusChanged`
  (early-return unless the focused widget descends from the shell), rebuilt
  (`cmake --build build --target ShellFloatButtonTest -j4` → EXIT=0, build-5.log), ran
  `ctest -R ShellFloatButtonTest` → EXIT=8 (test-7.log): the new test FAILED with
  `Actual (world.shell.model().focused()): "arranger"` vs expected `"inspector"` — under the
  reporter's model the test catches exactly the claimed bug. Probe reverted; product tree clean.
- With the real product code: `ctest -R ShellFloatButtonTest` → EXIT=0 (test-final-ShellFloatButtonTest.log);
  `ctest -R ShellLayoutTest` → EXIT=0 (test-final-ShellLayoutTest.log). All 11 pre-existing
  ShellFloatButtonTest slots still pass.
- `python3 .../feature_check.py <worktree>` → EXIT=0 (feature-check.log): fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS.

## Self-check

- **Regression test fails without the product behaviour / passes with it:** the claimed defect was
  reproduced as a temporary probe (parentage gate in `onFocusChanged`), the detached-focus test
  FAILED (ctest EXIT=8, `focused()` stuck on `"arranger"`), and with the unchanged product code it
  PASSES (EXIT=0). A test that passes without the fix is a wrong test — this one discriminates,
  which is the evidence the behaviour already exists. The layout test pins the second leg:
  `focused` is absent from `save()` output and empty after `restore()`.
- **Deterministic, no wall-clock timing/sleeps/races:** focus delivery is synchronous
  (`QApplication::focusChanged`); the test waits only on Qt's own active-window/focus hooks
  (`QTest::qWaitForWindowActive`, `qWaitFor`), the same hooks the existing `World::focus` uses.
- **Fix at the cause, complete:** no product change — the verdict is FALSE-POSITIVE. Every caller
  and sibling of `focused()`/`panelOf` was checked: `apply()`'s focus handoff
  (`Shell.cpp:326`, `343`, unchanged), `state()` (`Shell.cpp:451`), Ctrl+Shift+F
  (`ShellFloating.cpp:229-235`), `MainWindow::refocus()` (`MainWindow.cpp:1446-1456`),
  `panelToFocus` (`ControlCommandsWorkspace.cpp:239-243`), `setFocusedPanel` painting
  (`ShellPanel.cpp:127-132`). All rely on last-focused semantics and guard visibility; none needs
  a change.
- **No collateral damage:** no product code, limit or check was added or changed; saved layouts
  are untouched (the layout test proves `save()` output shape). Old projects/configs load exactly
  as before.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** the code cited in "Verdict evidence" above
  (`Shell.cpp:99-106`, `127`, `451`, `458-465`, `467-478`; `ShellLayout.cpp:299-339`;
  `ShellPanel.cpp:102`; `ShellFloating.cpp:268-275`; `ShellLayout.h:114-116`) plus the two new
  tests executed this session.
- **Realtime/undo/commands:** nothing new runs anywhere (test-only change); no audio-thread,
  undo or control-command surface is touched.

## Other findings

None.

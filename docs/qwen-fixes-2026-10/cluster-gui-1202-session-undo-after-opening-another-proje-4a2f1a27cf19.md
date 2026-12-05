FIXED

# gui-1202: Ctrl+Z after File > Open does not reach the session undo step

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-undo-after-opening-another-proje-4a2f1a27cf19.r1/logs` (`L` below).

## Verdict: REAL

Luna's cause is right: the Open path leaves no active window. The project-open checkpoint itself is fine
(`control::loadProjectWithCheckpoint`, called at `src/gui/MainWindow.cpp` `openProjectFile`; the core
side is covered by `SessionCheckpointTest::openingOverAnUnsavedSessionIsOneUndoStep`). Edit > Undo works
because clicking the menu re-activates the window. The Undo action is an application-wide shortcut
(`src/gui/MainWindow.cpp:417-426`, `Qt::ApplicationShortcut`), which only fires while one of the
application's windows is active. `openProject()` ran the "Project not saved" question (`mayChangeProject`)
and the file dialog, both modal windows, and never handed the active window back.

Reproduced offscreen before the fix: after Open the active window is none (test-20.log, below).

## Fix (src/gui/MainWindow.cpp only)

- `openProject()`: the file dialog now lives in a lambda, so it is destroyed before the window is
  re-activated; `activateWindow()` runs whether a file was chosen or the dialog was cancelled.
- `mayChangeProject()`: the question box is scoped, then `activateWindow()` runs. This path is shared with
  File > New and the quit prompt, which had the same loss of the active window.
- `openProjectFile()`: ends with `activateWindow()`. It is the one function every interface open path
  goes through (menu, header button, recent list, file browser, drop, file-open event), and the load can
  raise a refusal box of its own.

No header change, no new command, no audio-thread code. Same approach as commit e14beaa8fd (track-removal boxes).

## Regression test

`tests/src/gui/NewProjectPromptTest.cpp`, `ctrlZAfterOpeningOverUnsavedWorkRestoresTheSession`: unsaved
second track over a saved project; clicks the real header Open button; a timer inside the modal loops
answers Discard and picks the file (no sleeps, it only fires inside a running modal loop); then asserts the
main window is the active window, sends ONE Ctrl+Z as a key to the focus window, and checks the unsaved
track is back. It goes through code that exists on the branch base (header button, `project.open`).

## Commands and results (EXIT codes copied from the runs)

| step | command | result |
|---|---|---|
| RED build (product change reversed per step 4b) | `git diff -- src/gui/MainWindow.cpp > $L/fix.patch && git apply -R $L/fix.patch`; `cmake --build build --target NewProjectPromptTest -j4 > $L/build-20.log 2>&1` | BUILD_EXIT=0 |
| RED test | `cd build/tests && ctest -R NewProjectPromptTest --output-on-failure > $L/test-20.log 2>&1` | TEST_EXIT=8: `FAIL! ... 'QApplication::activeWindow() == window' returned FALSE. (after Open the active window is none, not the main window, so Ctrl+Z goes nowhere)` |
| reapply | `git apply --include=src/gui/MainWindow.cpp $L/fix.patch` | APPLY_EXIT=0 |
| GREEN build | `cmake --build build --target NewProjectPromptTest -j4 > $L/build-21.log 2>&1` | BUILD_EXIT=0 |
| GREEN test | `ctest -R NewProjectPromptTest --output-on-failure > $L/test-21.log 2>&1` | TEST_EXIT=0, 100% passed |
| siblings | `cmake --build build --target MainWindowTest MainWindowGeometryTest -j4 > $L/build-23.log 2>&1` then `ctest -R 'MainWindowTest|MainWindowGeometryTest|NewProjectPromptTest|ControlNewProjectClean'` | BUILD_EXIT=0, TEST_EXIT=0 (4/4 passed, test-23.log) |
| screenshot | `ZENE_TEST_SHOT_RESTORED=$L/shots/restored-after-ctrl-z.png ./build/tests/NewProjectPromptTest > $L/test-22-shot-run.log 2>&1` | SHOT_RUN_EXIT=0; sha256 28ebb6463ba0a8bfe69515ad8b0e7987aa405834fe6faae85ac5a1f0d62cae83 (window.screenshot of the main window after the Ctrl+Z) |

Earlier red runs (test-3, test-4) failed for reasons in my own first drafts of the test (a wrong track-count
assertion, and a hidden-window precondition); they are not the evidence above.

## Not covered / unverified

- The offscreen platform has no window manager. It reproduces "no active window after the dialogs close"
  (observed above), but not a real WM's focus policy; I did not run a real-display session.
- A separate observation (not fixed, out of scope): when the opened project names plug-ins this build lacks,
  the non-modal "Some devices could not be loaded" notice (`src/gui/MissingDevicesNotice.cpp:36-40`) takes
  the active window, and in the offscreen run a Ctrl+Z sent to it did not undo even after
  `MainWindow::activateWindow()` was called. The regression test therefore starts from an empty project so
  that no such notice appears. I tried `Qt::WA_ShowWithoutActivating` on the notice; offscreen ignored it,
  so I removed it rather than ship an unproven change.
- Luna's "JO-ID ... already in use" log lines were not investigated; they are not about focus.

## Other findings

- Missing-plug-in notice vs Ctrl+Z, as above.

## Self-check

- Verdict has evidence: yes, test-20.log (active window none before the fix) and test-21.log (passes after).
- Regression test fails without the fix and passes with it: yes (EXIT=8 vs EXIT=0, same test, fix reversed with `git apply -R`).
- Fix at the cause, siblings checked: `mayChangeProject` (New, quit), `openProject`, `openProjectFile` (all open paths).
- No collateral: only `activateWindow()` calls and scoping of two dialog objects; behaviour of the load is unchanged.
- Realtime/undo/commands: GUI-thread code only; undo stays the existing single checkpoint step; no command added.
- Deterministic: no sleeps or wall-clock waits. The only seam is a zero-interval timer that fires inside the modal loop already running (the same pattern as the existing tests in this file), and `qWaitForWindowActive` on a window the test has just shown.
- Old projects and saved data: nothing in loading or saving changed; the diff is `activateWindow()` calls and scoping two dialog objects, so no limit or check can hit another caller.
- Verdict is REAL, so no code-reference artifact applies.
- No skips added to any test.

Delegation: Haiku ran the first red/green build-and-test runs (five starts, all used; the last runs were done by me after the budget was spent).

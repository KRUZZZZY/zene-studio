FIXED

# Cluster gui-1202-session-workspace-choice-standard-or-tou-6df5d524a1d5: the workspace choice re-sizes the open launcher at once

Round 1 closed this as FALSE-POSITIVE on the strength of the documented next-start contract. The reviewer sent it
back: the owner's acceptance criterion says choosing Touch or Standard must change the running layout, in both
directions, so the contract itself was the defect. This round implements the immediate switch for the controls that
use the workspace, and updates the timing information and the existing coverage that asserted the old contract.

## Decision: REAL

Before: `tokens::touchWorkspace()` read `appearance::startedWith().workspace` once into a function-local static
(`src/gui/shell/DesignTokens.cpp`, base `:262-266`), and `SessionGridView` sized its buttons once at construction
(`makeButton`, base `src/gui/SessionGridView.cpp:121-127`). A choice was saved and ticked, and nothing on screen moved.
The workspace has exactly one consumer, `tokens::tapTargetSize()`, and that has exactly two call sites, both in the
clip launcher (`SessionGridView.cpp` Undo Replace button and `sizeButton`), so "the existing layout" is the launcher.

## The fix (cause, not symptom)

| File | Change |
| --- | --- |
| `src/gui/shell/DesignTokens.cpp`, `include/DesignTokens.h` | `touchWorkspace()` reads `appearance::options().workspace` each call: the workspace in force, not the one this run started with. Palette and accessible mode still read once. |
| `include/Appearance.h`, `src/core/Appearance.cpp` | `addWorkspaceListener(owner, fn)` / `removeWorkspaceListener(owner)`. `setOptions` calls the listeners after it saved the config, only when the workspace changed. `window.appearance`, its undo and its redo all reach `setOptions`, so all three notify. `toJson` gains `workspace_applies: "now"`; `restart_pending` no longer counts the workspace (it compares everything else with `startedWith()`). `applyTiming()` is unchanged: it still speaks for the zoom, palette, accessible mode and colours, which do apply from the next start. |
| `include/SessionGridView.h`, `src/gui/SessionGridView.cpp` | `sizeButton` (the one sizing rule `makeButton` used) and `applyTapTargets`, which re-sizes Undo Replace, Stop All and every cell, scene button and stop button already built. The view registers the listener in its constructor and removes it in its destructor. Buttons built later (a grid rebuild) take the live value through `makeButton`. |
| `src/gui/ControlCommandsHelp.cpp` | The "Appearance saved ... applies the next time Zene Studio starts" notice is skipped when only the workspace changed. The command description says the workspace applies at once and the other three apply from the next start. |
| `src/gui/WorkspaceMenus.cpp` | Customise > Theme: Workspace sits first under its own heading "Applies at once"; Palette, Interface Zoom, Accessible Mode and Colours stay under "Changes apply at the next start". |
| `docs/050-features/Q050-235.1.md` | The feature note says the workspace is live. |

Siblings checked: every other consumer of `touchWorkspace()` / `tapTargetSize()` (the two launcher sites only, found
with `multi_grep`), `PerformView` (own `m_stopAll`, never calls `tapTargetSize()`), and the other writer of
`ui/workspace` (only `appearance::setOptions`; the settings catalogue has no entry for it). No control command was
added (`ControlCommandsSnapshot` passes). Nothing runs on the audio thread: `setOptions` and the listeners are
interface-thread code (a control command's handler). The listener list is touched on that thread only; there is no
lock to take. Local TSan does not run on this box, so that is by reasoning, not by measurement.

Old data: an absent or unreadable `ui/workspace` still reads `standard` (`options()` is unchanged), a config saved by
the old build loads as before, and a restart reads the same saved choice.

## Regression test

`tests/src/gui/TouchWorkspaceTest.cpp`, new slot `theRunningLauncherFollowsTheMenuChoice`. It opens a real
`SessionGridView` in the touch workspace, builds the real Customise menu (`populateCustomiseExtras`), **triggers
Customise > Theme > Workspace > Standard**, delivers the pending `LayoutRequest` events (`sendPostedEvents`, no timer or
wait), and asserts every launcher button (cells, scene buttons, stop buttons, Stop All, Undo Replace) is below 44 px;
it triggers Touch and asserts all are at least 44 x 44 again; then Standard, then one `control.undo`, which
re-enlarges them. The test uses only API that exists on the branch base, so with the whole product change reversed it
builds and fails on its behaviour assertion.

Existing coverage updated to the requested contract (assertions otherwise untouched):
- `TouchWorkspaceTest::theMenuChoosesTheWorkspaceThroughTheCommand`: after Standard, `touchWorkspace()` is false,
  `workspace_applies == "now"` and `restart_pending` is false (was: still touch, restart pending).
- `WorkspaceAccessTest::theWorkspaceIsAnAppearanceFieldOfItsOwn`: `workspace_applies == "now"`, `restart_pending` false.
  `everyThemeReplySaysWhenItApplies` (`applies == next_start` for the other options) is unchanged and passes.
- `tests/control-touch-workspace.py`: the socket check says `workspace_applies == "now"` with no restart pending, and
  a new driver step (below).

## Commands and results (logs in the run's log folder)

| Step | Command | Result |
| --- | --- | --- |
| RED (first, test before the fix) | `cmake --build build --target TouchWorkspaceTest -j4 > build-red.log`; `cd build/tests && ctest -R '^TouchWorkspaceTest$' --output-on-failure > test-red.log` | build EXIT=0, test EXIT=8: `theRunningLauncherFollowsTheMenuChoice ... 'launcherIsStandard(view)' returned FALSE` |
| 4b reverse | `git diff -- <the 8 product files> > fix.patch && git apply -R fix.patch` | EXIT=0 |
| 4b RED (final diff) | `cmake --build build --target zene TouchWorkspaceTest -j4 > build-red-3.log`; `ctest -R '^TouchWorkspaceTest$' > test-red-3.log` | build EXIT=0, test **EXIT=8**: `theRunningLauncherFollowsTheMenuChoice() 'launcherIsStandard(view)' returned FALSE`, `TouchWorkspaceTest.cpp(257)` (four later slots also fail from the leaked standard workspace: their assertions then read the unfixed state) |
| 4b re-apply | `git apply fix.patch` | EXIT=0 |
| 4b GREEN | `cmake --build build --target zene WorkspaceAccessTest AppearanceStartupTest TouchLayoutTest TrackGripContrastTest SessionGridViewTest SessionGridRecordTest TouchWorkspaceTest AccessibleShellSizingTest AgentSurfaceReportTest TouchInstrumentSurfaceTest -j4 > build-green-4.log`; `ctest -R '^TouchWorkspaceTest$' > test-green-4.log` | build EXIT=0, test **EXIT=0** (all slots pass) |
| Family | `ctest -R '^(WorkspaceAccessTest\|AppearanceStartupTest\|TouchLayoutTest\|TrackGripContrastTest\|SessionGridViewTest\|SessionGridRecordTest\|AccessibleShellSizingTest\|AgentSurfaceReportTest\|TouchInstrumentSurfaceTest\|ControlTouchWorkspace\|ControlAccessibleShell\|ControlCommandsSnapshot)$' > test-family-3.log` | EXIT=0, 12 of 12 passed |
| GUI driver | `QT_QPA_PLATFORM=offscreen python3 tests/control-touch-workspace.py build/zene logs/shots > driver-4.log` | EXIT=0 ("every check held") |
| Gates | `python3 .../qwen/feature_check.py <worktree> > gates-2.log` | EXIT=0, RESULT: PASS (8 of 8). (`gates-1.log` was EXIT=1: a file-length item and two Python complexity items of mine; fixed, then rerun.) |

GUI driver: the real `zene` binary, one process, clip launcher open with a 2 x 2 grid. `window.screenshot` before and
after `window.appearance {"workspace": "touch"}` and again after `{"workspace": "standard"}`. The check compares the
window body (below the transport bar, above the status bar, which hold the clock and CPU meter) pixel by pixel after
the picture stops changing: touch differs from standard, and standard-again equals standard exactly. Files:
`logs/shots/touch-workspace-1-standard.png` (sha256 `90d3f081...9960`), `...-2-touch.png` (`e6e088c4...7b24`),
`...-3-standard-again.png` (`13f780fa...8ad8a69`; its whole-file hash differs from shot 1 only in the CPU meter in the
bar the check excludes). I looked at the touch shot: the launcher shows the two columns, Stop buttons, scene
buttons and Stop all, spaced out at the taller size.

Not verified: a real display. Everything ran under `QT_QPA_PLATFORM=offscreen`.

## Self-check

- The regression test FAILS with the product change reversed and PASSES with it: reversed, `ctest -R '^TouchWorkspaceTest$'`
  EXIT=8 (`test-red-3.log`); applied, EXIT=0 (`test-green-4.log`), commands in the table above.
- Deterministic: no timers, sleeps or races. The seam is the notification itself (`setOptions` calls the listener
  synchronously) plus `QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest)` to deliver layout work the
  size change posted. The Python driver waits for the picture to settle in a bounded loop (it is a socket driver; the
  unit test is the regression).
- Fix at the cause and complete: the cause is a read-once value plus build-once sizing. Both are changed; the only
  consumers of `touchWorkspace()`/`tapTargetSize()` are the launcher's two sites; the undo/redo routes go through
  `setOptions`, so they notify too (asserted in the test).
- No collateral damage: absent/invalid `ui/workspace` still reads `standard`; old configs load as before; palette, zoom
  and accessible mode still apply from the next start with unchanged replies (`applies`, `restart_required`,
  `applies_note`); `ControlCommandsSnapshot` passes; no command added; no audio-thread code touched.
- Verdict is FIXED, so no code-reference-only claim is made.
- Sibling commands in `src/gui/ControlCommandsHelp.cpp` (app.about, app.ask, app.help, app.online_help,
  app.task_cancel, app.tasks, app.tour, app.tours, app.update_check_get, app.update_check_run, app.update_check_set,
  app.version, app.whats_new): not affected. Only `window.appearance` (`appearanceCommand`, `requestedAppearance`,
  `onlyTheWorkspaceChanged`) touches `appearance::*`; the file's other `appearance::` uses are that command's own
  (read with `multi_grep` on `appearance::`, `touchWorkspace` and `tapTargetSize`: lines 103-134 and the schema at 185,
  nothing in the app.* handlers). Their registrations, schemas and replies are unchanged; `ControlCommandsSnapshot`
  (which lists every command) passes, EXIT=0 in `test-family-3.log`.

## After the train merge

The queue merged `050/m0-train-62` into this branch (`8515a43012`); it added 15 lines to
`tests/src/gui/WorkspaceAccessTest.cpp` and touched none of the eight product files. On the merged tree:
`cmake --build build --target zene WorkspaceAccessTest AppearanceStartupTest TouchLayoutTest TrackGripContrastTest SessionGridViewTest SessionGridRecordTest TouchWorkspaceTest AccessibleShellSizingTest AgentSurfaceReportTest TouchInstrumentSurfaceTest -j4 > build-merge-1.log` EXIT=0; the same family plus `TouchWorkspaceTest` (13 tests)
`ctest -R ... > test-merge-1.log` EXIT=0, 13 of 13 passed; `feature_check.py > gates-3.log` EXIT=0, RESULT: PASS.
I opened all three driver screenshots: the Standard shots show the compact launcher (Stop row at y=312, Scene 1 at
y=247), the Touch shot the taller one (Stop row at y=346, Scene 1 at y=254), and Standard-again matches Standard
apart from the CPU meter in the excluded status bar.

## Other findings

- `window.toggle` takes `editor`, not `panel` (`window.toggle {"panel": "launcher"}` answers invalid_args); noted while
  writing the driver, not changed.

Delegation: Haiku ran five of the build-and-test runs (RED, GREEN, wider family) and reported their exit codes and
failing lines, which I checked against the logs; its five starts were spent before the last red/green cycle, which I
ran myself. DeepSeek was not used.

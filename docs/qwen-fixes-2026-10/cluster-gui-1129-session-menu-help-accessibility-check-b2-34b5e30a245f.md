FIXED

# cluster gui-1129-session-menu-help-accessibility-check — the Accessibility Check report now outlives its notice

## Verdict: REAL, fixed

The finding is right about the state after the notice, and round 1 was wrong to close it: the Help entry's only
surface was the notice, so once the notice closed there was nothing to read.

- `src/gui/WorkspaceMenus.cpp:165` (before this change) ran the audit with `run(...)`, i.e. `addCommandAction`
  (`src/gui/CommandRun.cpp:138-148`) → `runCommand` (`src/gui/CommandRun.cpp:115-136`) → `announce()`
  (`src/gui/CommandRun.cpp:99-114`). The only surface was the notice, timed at 8000 ms for a success
  (`src/gui/CommandRun.cpp:111-112`), and a notice closes and deletes itself on that timer
  (`src/gui/widgets/TextFloat.cpp:164-168`: `WA_DeleteOnClose` + `QTimer::singleShot(timeout, tf, SLOT(close()))`).
  After eight seconds the audit's answer was gone, and Help's other entries (Ask…, What's New) all leave a real
  window — the audit did not.
- What round 1 showed is still true but is not the finding's substance: the sweep's own instance is an agent
  instance, which suppresses notices (`--control-socket` → `src/core/main.cpp:1315` → `src/core/UnattendedRun.cpp:81-84`
  → `src/core/ControlRegistry.cpp:124` → the gate at `src/gui/CommandRun.cpp:103`). That explains why the flip saw
  nothing immediately; it says nothing about the attended session, where the notice appears and then closes.

## The fix (at the cause: the entry had no surface that outlives the notice)

- `include/AccessibilityReportWindow.h:38-60` + `src/gui/AccessibilityReportWindow.cpp:37-96`: a read-only,
  scrollable, copyable report window (`Copy` and `Close`), one per main window — a second run raises the open one
  and replaces its text instead of stacking windows, the same rule the tuner and the large clock follow.
- `src/gui/WorkspaceMenus.cpp:69-81`: the `report()` entry helper. It runs the command exactly as `run()` did — same
  `CommandCall` (no args, `ask=false`, `showResult=true`), so the same notice is floated — and then, when the command
  succeeded, shows the same answer (`resultSummary(result.result, 60)`) in the report window. A refusal keeps the
  notice alone: there is no report to keep.
- `src/gui/WorkspaceMenus.cpp:185`: `fillHelpMenu` uses it for "Accessibility Check" only.
- `src/gui/CMakeLists.txt:89` builds the new source. `tests/fork-sources.txt` and `tests/all-sources.txt` register the
  two new product files.

Nothing else moves: `announce()` and `TextFloat` are untouched, so every other command keeps its notice exactly as
before; `run()` is untouched; the command `window.accessibility_report` is untouched, so an agent's call still returns
the reply and opens no window; no undo step, no audio-path code, no control command or reply field (the
ControlCommandsSnapshot and the reversibility table do not change).

## The regression test — `tests/src/gui/GrooveMenuTest.cpp:806`

`theAccessibilityReportIsStillThereAfterItsNoticeCloses` drives the person's path: it opens the real Help menu and
clicks the real entry (`QTest::mouseClick`), then

1. requires the notice to appear (the behaviour gui-1115 pinned), and the report window to appear with the audit's
   five counts (`Name:`, `Role:`, `Value:`, `Focus:`, `Duplicates:`) and more lines than the notice's eight;
2. does what the notice's 8 s timer does — `close()` on the float — and delivers the deferred delete
   (`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`), because `WA_DeleteOnClose` deletes it;
3. requires the report window still visible, with the same text, after the notice is gone.

No sleeps, timers or wall-clock reads: the notice's own `close()` is the timer's slot, called synchronously. Two
separate runs produced a byte-identical evidence PNG (`9b2eb1d0…caf`), which is the determinism this test has.

## Commands and exit codes (this round; logs in `…r2/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED, before the fix existed: build | `CCACHE_DISABLE=1 cmake --build build --target GrooveMenuTest -j4 > logs/01-red-build.log 2>&1` | 0 | `01-red-build.log` |
| RED: the new slot | `cd build/tests && ./GrooveMenuTest theAccessibilityReportIsStillThereAfterItsNoticeCloses > logs/02-red-test.log 2>&1` | 1 | `02-red-test.log`: `FAIL! … 'report != nullptr' returned FALSE. (Help > Accessibility Check left no report to read after its notice)` at `tests/src/gui/GrooveMenuTest.cpp:824` |
| GREEN: build | `CCACHE_DISABLE=1 cmake --build build --target zene GrooveMenuTest -j4 > logs/03-green-build.log 2>&1` | 0 | `03-green-build.log` |
| GREEN: the new slot | `cd build/tests && ./GrooveMenuTest theAccessibilityReportIsStillThereAfterItsNoticeCloses > logs/04-green-test.log 2>&1` | 0 | `04-green-test.log`: `PASS`, `Totals: 3 passed, 0 failed` |
| GREEN: the notice slots gui-1115/1030/1105 still hold | `cd build/tests && ./GrooveMenuTest aReportFromTheOpenHelpMenuSurvivesTheMenuClosing aMessageOverAMaximizedWindowIsOnScreen aMenuBarCommandsAnswerIsShownOverTheMainWindow > logs/05-green-existing-slots.log 2>&1` | 0 | `05-green-existing-slots.log`: `Totals: 5 passed, 0 failed` |
| GREEN: the family | `cd build/tests && ctest -R '^GrooveMenuTest$' --output-on-failure > logs/06-green-ctest-family.log 2>&1` | 0 | `06-green-ctest-family.log`: `100% tests passed out of 1` |
| collateral surfaces (focus, accessible names) | `CCACHE_DISABLE=1 cmake --build build --target AccessibilityWalkTest AccessibilityHelperTest PanelShortcutsTest -j4 > logs/17-build-collateral.log 2>&1` then `cd build/tests && ctest -R '^(AccessibilityWalkTest|AccessibilityHelperTest|PanelShortcutsTest)$' --output-on-failure > logs/18-collateral-tests.log 2>&1` | 0 and 0 | `18-collateral-tests.log`: `100% tests passed out of 3` (AccessibilityHelperTest, AccessibilityWalkTest, PanelShortcutsTest) |
| evidence capture | `ZENE_EVIDENCE_PNG=logs/a11y-report-after-notice.png ./GrooveMenuTest theAccessibilityReportIsStillThereAfterItsNoticeCloses > logs/07-green-test-with-shot.log 2>&1` | 0 | `07-green-test-with-shot.log`; PNG 26,777 bytes, sha256 `9b2eb1d007770c7ef8d197172ec0200f3983c06b59f8c6d0536a569261765caf` |
| GUI harness (real binary, control socket) | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene logs/harness-shots > logs/08-gui-harness.log 2>&1` | 0 | `08-gui-harness.log`: `PASS: shell control-surface driver (every check held)` |
| 4b: the product patch | `git diff -- src/gui/AccessibilityReportWindow.cpp include/AccessibilityReportWindow.h src/gui/CMakeLists.txt src/gui/WorkspaceMenus.cpp > logs/fix.patch` (`git add -N` for the two new files first) | 0 | `fix.patch` (236 lines) |
| 4b: reverse it | `git apply -R logs/fix.patch` | 0 | — |
| 4b: build without the fix | `CCACHE_DISABLE=1 cmake --build build --target zene GrooveMenuTest -j4 > logs/09-build-reversed.log 2>&1` | 0 | `09-build-reversed.log` |
| 4b: the test without the fix | `cd build/tests && ./GrooveMenuTest theAccessibilityReportIsStillThereAfterItsNoticeCloses > logs/10-test-reversed.log 2>&1` | 1 | `10-test-reversed.log`: same `report != nullptr` failure at `tests/src/gui/GrooveMenuTest.cpp:824` |
| 4b: put it back | `git apply logs/fix.patch` | 0 | — |
| 4b: build with the fix | `CCACHE_DISABLE=1 cmake --build build --target zene GrooveMenuTest -j4 > logs/11-build-restored.log 2>&1` | 0 | `11-build-restored.log` |
| 4b: the test with the fix | `ZENE_EVIDENCE_PNG=logs/a11y-report-after-notice.png ./GrooveMenuTest theAccessibilityReportIsStillThereAfterItsNoticeCloses > logs/12-test-restored.log 2>&1` | 0 | `12-test-restored.log`: `PASS`, `Totals: 3 passed, 0 failed`; the PNG is byte-identical to log 07's |
| 4b: the family again | `cd build/tests && ctest -R '^GrooveMenuTest$' --output-on-failure > logs/13-ctest-family-restored.log 2>&1` | 0 | `13-ctest-family-restored.log`: `100% tests passed out of 1` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/14-feature-check.log 2>&1` | 0 | `14-feature-check.log`: `RESULT: PASS`, 8/8 (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| pre-submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-menu-help-accessibility-check-b2-34b5e30a245f > logs/15-submit-check.log 2>&1` | 0 | `15-submit-check.log`: every mechanical item PASS, `RESULT: PASS - submit` |

Round 1's own runs (the FALSE-POSITIVE submission) are in `…r1/logs/`; they measured only the immediate state and
are superseded by the RED/GREEN pair above.

## The screenshot

`logs/a11y-report-after-notice.png` (sha256 `9b2eb1d007770c7ef8d197172ec0200f3983c06b59f8c6d0536a569261765caf`)
shows the driven result: the report window with `Duplicates: 0 / Focus: 21 / Name: 6 / Role: 14 / Value: 0`,
`Checked: 99`, and the per-check rows (`Roleless: 14 item(s)`, `Unnamed: 6 item(s)`, `Unreachable: 21 item(s)`,
`Valueless: 0`), with `Copy` and `Close`. It is captured by the regression test itself (`report->grab()`, written
when `ZENE_EVIDENCE_PNG` is set) after the real Help-menu click and after the notice was closed — the control socket
has no way to click a menu, and `window.screenshot` grabs the main window or the active top-level window
(`src/gui/ControlCommandsShell.cpp:406-419`), so a dialog opened by a menu click is only reachable from the test. The
GUI harness (`tests/control-shell.py`) was run as required and wrote its own three view screenshots to
`logs/harness-shots/` (log 08, EXIT=0).

## What I did not verify

- No real display is available in this session (`DISPLAY` empty, no Xvfb/xdotool), so the report window is captured by
  a widget grab under `QT_QPA_PLATFORM=offscreen`, not a screen capture of an attended session.
- I did not re-run the ux-sweep flip. Note that with this fix the report window also opens in an agent instance (the
  entry opens it regardless of the registry's headless flag), so the same flip would now see a window.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, measured this
  session: reverted (`git apply -R logs/fix.patch`, EXIT=0) → build EXIT=0 (log 09) → test EXIT=1 (log 10, the same
  `tests/src/gui/GrooveMenuTest.cpp:824` assertion); restored (`git apply logs/fix.patch`, EXIT=0) → build EXIT=0
  (log 11) → test EXIT=0 (log 12) → family EXIT=0 (log 13). The first RED, before the fix existed, is log 02
  (EXIT=1).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses the existing seams: the notice's own
  timer slot (`close()`, what `TextFloat.cpp:167` schedules) instead of waiting 8 s, and
  `sendPostedEvents(DeferredDelete)` instead of waiting for the deferred delete. Fixed geometry, `QMenu::popup`,
  `QTest::mouseClick`, `processEvents`. Two runs produced a byte-identical PNG (`9b2eb1d0…`).
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is that the Help entry's answer
  had no surface but the notice; the fix adds that surface to that entry only. `announce()` keeps both its callers
  unchanged (`src/gui/CommandRun.cpp:127`, `src/gui/CommandForm.cpp:371` — and the sibling entrances
  `src/gui/GrooveMenu.cpp:76`, `src/gui/ControlCommandsArrangerView.cpp:378`), `TextFloat` is unchanged, `run()` is
  unchanged, and the command `window.accessibility_report` is unchanged, so an agent's call still opens no window and
  returns the same reply. `showAccessibilityReport` has one caller (`src/gui/WorkspaceMenus.cpp:82`), and
  `fillHelpMenu` one entry using it (`:185`).
- **No collateral damage: old projects and saved data still load as before, and any limit added does not hit other
  callers.** No project, song, config or undo data is read or written by this change; the report window holds only the
  reply of a read-only command. No limit or check was added. The other commands' notices are untouched (proved by the
  three gui-1115/1030/1105 slots and the whole family, logs 05, 06, 13), and the surfaces a new focusable window
  could disturb still hold: AccessibilityWalkTest (no unnamed focusable widget), AccessibilityHelperTest and
  PanelShortcutsTest pass together, 3/3 (log 18).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, with the RED/GREEN pair above.
- **Realtime and undo.** No audio-thread code, no allocation or lock on the audio path (nothing in `src/core/` or any
  process/render file changed), no undo step (the command is `NotMutating` and stays so), no control command, so the
  ControlCommandsSnapshot canary does not move.
- **Registration and gates.** The two new product files are in `tests/fork-sources.txt` and `tests/all-sources.txt`
  (header order kept), `src/gui/CMakeLists.txt` builds the source, and all 8 gates pass (`14-feature-check.log`,
  EXIT=0).
- **The GUI test drives the visible control and checks the same registered command ran.** It opens the real Help menu
  and clicks the entry with `QTest::mouseClick`; the answer it then reads is `window.accessibility_report`'s own
  (the five per-check counts and the 17-line reply), which no other command produces.

## Other findings

- The flip harness cannot see any command notice, because `--control-socket` makes the instance headless
  (`src/gui/CommandRun.cpp:103`). That is why this entry looked dead in the sweep; it is a separate harness matter and
  is not changed here.
- Not changed: the notice duration (8 s) and `announce()` itself stay as they are for every other command.

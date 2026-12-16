FIXED

# new-p15-107: missing STK files can block an unattended run with a modal dialog

## Verdict and evidence

REAL. Before the fix, `MalletsInstrumentView::MalletsInstrumentView` in
`plugins/Stk/Mallets/Mallets.cpp` opened the modal box under only
`_instrument->m_filesMissing && getGUI() != nullptr`: an unattended
GUI/control-socket session (a `GuiApplication` exists, so `getGUI()` is non-null,
but the process was started with `--control-socket`) that opened a Mallets view on
a machine without the STK rawwaves parked in the dialog's nested event loop.
`include/UnattendedRun.h:44-51` describes exactly this hazard for
`isUnattendedRun()`, and `src/core/ConfigManager.cpp:563` / `:726` already guard
their `QMessageBox` calls with `gui::getGUI() != nullptr && !lmms::isUnattendedRun()`;
the Mallets view lacked that second term.

Fix (`plugins/Stk/Mallets/Mallets.cpp:690-709`, unchanged in round 2): the dialog is
taken only when `getGUI() != nullptr && !lmms::isUnattendedRun()` (:692), with the
attended text unchanged; an unattended run instead reports the missing directory
through `qWarning` (:700-707). Heads without a GUI and without unattended mode stay
silent in the view as before, `loadSettings` still reports through
`collectErrorForUI` (cluster new-p17-91), and `playNoteImpl` is unchanged, so
nothing new runs on the audio thread. This file holds the only `QMessageBox` site
in `plugins/Stk` (the whole Stk plugin tree is Mallets), so there is no sibling
dialog left unguarded.

## Round 2: behavioural regression (reviewer: test-proves-nothing)

Round 1's cases ran with `getGUI() == nullptr`, so they never entered the dialog
branch, and the reviewer's negative control (guard bypassed, guard text retained)
still passed. Round 2 keeps every round-1 assertion and adds a GUI-present case,
`MalletsInstrumentViewTest::aGuiPresentUnattendedRunOpensNoModalDialogForMissingRawwaves`
(last test in `tests/src/plugins/MalletsInstrumentViewTest.cpp`, same binary, so
`ctest -R MalletsInstrumentViewTest` runs it):

- It replaces the render-only engine with the real application
  (`guitest::startGui`, tests/src/gui/GuiTestApplication.h:42, the helper the GUI
  tests use) and asserts the precondition `gui::getGUI() != nullptr` with a main
  window, then `setAgentInstance(true)` on the offscreen platform makes the run
  unattended - the exact session the finding describes.
- A `MissingFilesDialogProbe` event filter armed around view construction records
  every `QMessageBox` shown (`QEvent::Show`) and dismisses it with a queued
  `accept` - the synchronisation hook that runs inside the dialog's own `exec()`
  loop. No wall-clock timing, sleeps or races: the attempt is counted
  deterministically and cannot hang the test.
- Failure path (rawwaves missing): attempts must be 0 and the captured warning must
  name the missing directory. Normal/reconfiguration path (STK dir restored to the
  good directory, same GUI session): still 0 attempts and no missing-files warning.
  Agent flag, STK dir, message handler and event filter are restored before the
  asserts. The attended branch remains unreachable on the offscreen platform
  (`isUnattendedRun()` is always true there), so the round-1 source pin for that
  guard is retained unchanged.

Negative controls run this round (logs in .../runs/new-p15-107.r2/logs):

- Product fix reverted (`git apply -R fix.patch`): the new case FAILS with
  "the view attempted 1 modal QMessageBox(es) in an unattended GUI run:
  Missing files | Your Stk-installation seems to be incomplete..." - the attempted
  dialog was detected and auto-dismissed, exit 8, no hang (test-2-red-nofix.log).
- Guard bypassed only (`!lmms::isUnattendedRun()` removed from the dialog condition,
  include and warning text retained - the reviewer's mutation): the new case FAILS
  the same way (attempts = 1), exit 8 (test-4-mutant.log).
- Fix restored: exit 0 (test-3-green.log, test-5-final-family.log).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-107.r2/logs)

| Step | Command | Result |
| --- | --- | --- |
| GREEN sanity (new test, fix in) | build `MalletsInstrumentViewTest` (build-1.log compile error `getGUI` unqualified, fixed; build-2.log EXIT=0); `ctest -R MalletsInstrumentViewTest --output-on-failure > test-1-green-sanity.log` (build/tests) | EXIT=0 |
| RED (4b revert) | `git diff 8e48d6bd35 HEAD -- plugins/Stk/Mallets/Mallets.cpp > logs/fix.patch && git apply -R logs/fix.patch` (REVERT_EXIT=0); build-3-nofix.log EXIT=0; `ctest -R MalletsInstrumentViewTest > test-2-red-nofix.log` | EXIT=8, new GUI-present case fails: 1 modal attempt detected |
| GREEN (4b reapply) | `git apply logs/fix.patch` (REAPPLY_EXIT=0); build-4-fix.log EXIT=0; `ctest -R MalletsInstrumentViewTest > test-3-green.log` | EXIT=0 |
| Mutation control | dialog condition edited to drop `!lmms::isUnattendedRun()` only; build-5-mutant.log EXIT=0; `ctest -R MalletsInstrumentViewTest > test-4-mutant.log` | EXIT=8 (attempts = 1); product file then restored from HEAD |
| Final | `cmake --build build --target zene MalletsInstrumentViewTest -j4 > build-6-final.log`; `ctest -R Mallets > test-5-final-family.log` | build EXIT=0, ctest EXIT=0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check.log` | EXIT=0, RESULT: PASS (all 8 rows) |

## Registration

No new files in round 2: the behavioural case lives in the already-registered
`MalletsInstrumentViewTest` binary, and `tests/upstream-modifications.txt` already
carries the round-1 `cluster new-p15-107` line for
`plugins/Stk/Mallets/Mallets.cpp`. The product file is byte-identical to round 1.

## Self-check

- Red/green: without the product change the GUI-present case fails (RED_EXIT=8,
  test-2-red-nofix.log, dialog attempt counted); with it, exit 0
  (test-3-green.log). The reviewer's bypass mutation also fails it (EXIT=8,
  test-4-mutant.log).
- Deterministic: seam is the real `GuiApplication` via `guitest::startGui` plus
  `setAgentInstance(true)`; the modal attempt is caught by an application event
  filter and dismissed with a queued `accept` inside the dialog's nested loop.
  No sleeps, wall-clock waits or threads are driven by the test.
- Complete: the guard now sits on the only `QMessageBox` in the Stk tree;
  `m_filesMissing`'s other readers (`loadSettings` reporting, `playNoteImpl`'s
  silent return) are untouched and stay consistent with ConfigManager's guard.
- No collateral: attended dialog text/behaviour and no-GUI behaviour unchanged;
  rawwaves-present instruments warn about nothing (asserted in both GUI phases);
  saved data untouched; no control command added.
- Realtime/undo: change is in the view constructor and the test only; nothing new
  on the audio thread.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable; verdict FIXED (REAL),
  shown by the unguarded condition at pre-fix Mallets.cpp:688 vs the
  UnattendedRun.h:44-51 contract.

## Other findings

- The attended branch (GUI present, not unattended) still cannot be entered on
  the offscreen test platform, so it is covered only by the retained source pin
  plus the unchanged dialog code; the unattended dialog attempt - the reported
  bug - is now covered behaviourally with a GUI present.
- The vendored CarlaBase frontend under `plugins/CarlaBase/carla/` has its own
  modal boxes; upstream third-party code outside this finding, unchanged.

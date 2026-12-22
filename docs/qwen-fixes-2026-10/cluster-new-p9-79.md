FIXED

# cluster new-p9-79: Settings dialog reused while queued for deletion

## Verdict and root cause

REAL, fixed. The `window.settings` handler kept the reusable dialog in a static
`QPointer<gui::SetupDialog>` and only checked `isNull()` before re-showing it
(old `src/gui/ControlCommandsShell.cpp:142-152`). With `WA_DeleteOnClose`,
`close()` only posts a deferred-delete event: the dialog is hidden but still
non-null until the event loop flushes it, and `show()` does not cancel the
pending deletion. A second `window.settings` request in that window therefore
re-showed the closing dialog, reported `shown: true`, and the pending event
then deleted it under the just-reopened window.

Evidence for the semantics, in-tree before this fix:
`tests/src/gui/CrossfadeEditorTest.cpp:214-216` asserts `!closingGuard.isNull()`
immediately after `close()` ("close() has queued deletion, but it has not run
yet"), and `tests/src/gui/MainWindowTest.cpp:327-330` needs
`sendPostedEvents(nullptr, QEvent::DeferredDelete)` before the closed Settings
dialog is null.

## Fix

`src/gui/ControlCommandsShell.cpp:145-155` (handler at `:141-166`): before the
reuse decision, flush any queued `DeferredDelete` for the held dialog with
`QCoreApplication::sendPostedEvents(dialog.data(), QEvent::DeferredDelete)`.
After that call a closing dialog is actually gone (`dialog.isNull()`), so the
existing `:156-161` branch constructs a fresh dialog; a dialog that is simply
open has no queued deletion, the flush is a no-op, and it is reused as before.

Flush-first (rather than a naive `isVisible()`-style create-new) is forced by
the journalling lifecycle the scout flagged: the `SetupDialog` constructor
turns project journalling off (`src/gui/modals/SetupDialog.cpp:192`) and the
destructor turns it back on (`src/gui/modals/SetupDialog.cpp:1004`). Creating
a replacement before the old dialog's deferred delete ran would let the old
destructor re-enable journalling while the new dialog is open. Flushing first
runs the old destructor before any replacement constructor. The regression
test asserts journalling is still off while the reopened dialog is up.

Dropping `WA_DeleteOnClose` was rejected: `MainWindowTest` expects the closed
Settings dialog to be deleted (`tests/src/gui/MainWindowTest.cpp:330`), and a
persistent dialog would need journalling-lifecycle rework.

Siblings checked: `MainWindow::showSettingsDialog()`
(`src/gui/MainWindow.cpp:1359-1364`) dispatches this same `window.settings`
command, so the Edit > Settings menu (`src/gui/MainWindow.cpp:471-472`) and
control-socket callers share the fixed handler. `app.about` in the same file
(`src/gui/ControlCommandsShell.cpp:177-184`) constructs a fresh
`WA_DeleteOnClose` dialog per invocation and keeps no static pointer, so it is
not affected. `CrossfadeEditorDialog::openFor`
(`src/gui/CrossfadeEditorDialog.cpp:209`) already guards reuse with
`isVisible()`; its dialog has no journalling side effect, so no flush is
needed there.

## Regression test

`tests/src/gui/SettingsDialogReopenTest.cpp:108`
`reopeningBeforeDeferredDeleteSurvivesTheFlush` (new dedicated file, registered
in `tests/CMakeLists.txt`, `tests/all-sources.txt` and
`tests/fork-sources.txt`): open Settings via `window.settings`, `close()` it,
assert hidden but the `QPointer` guard still non-null with no event processing
in between, run `window.settings` again synchronously, then flush
`DeferredDelete`. It asserts the closing guard is null, exactly the reopened
dialog is visible afterwards, journalling is off while it is up, and after
closing it delete-on-close removes it and journalling returns. Fully
deterministic: no sleeps, no timing; synchronisation is the explicit
`sendPostedEvents` flush.

Note on placement: the test was first written into
`tests/src/gui/MainWindowTest.cpp` (logs `test-1-red.log` / `test-3-green.log`
show the same assertion failing/passing there), but that file already stood at
491 of the gate's 500 code lines, so the gate rejected it (556 after the
addition, `gates-1.log` EXIT=1). The test therefore lives in its own file;
`MainWindowTest` itself is untouched by this change and still passes.

The test also asserts with a `QPointer` guard rather than raw-pointer
inequality: after flushing, the allocator reused the freed dialog's address
for the fresh dialog in one run, which made a pointer comparison meaningless.

## Commands and EXIT codes

All build/test output is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-79.r1/logs`. Builds used
`-j4`; `ctest` was run from `build/tests`.

| step | command | EXIT |
| --- | --- | --- |
| build new test (fix applied) | `cmake --build build --target SettingsDialogReopenTest -j4` (`build-11-newtest-green.log`) | 0 |
| GREEN | `ctest -R '^SettingsDialogReopenTest$' --output-on-failure` (`test-7-newtest-green.log`) | 0 |
| GREEN with screenshot (`ZENE_GUI_PROOF_DIR=.../logs/shots`) | same ctest (`test-8-newtest-shot.log`) | 0 |
| product patch extracted | `git diff -- src/gui/ControlCommandsShell.cpp > .../logs/fix.patch` | 0 |
| **4b revert** | `git apply -R .../logs/fix.patch` | 0 |
| build reverted | `cmake --build build --target SettingsDialogReopenTest -j4` (`build-13-revert-red.log`) | 0 |
| **4b RED** | `ctest -R '^SettingsDialogReopenTest$' --output-on-failure` (`test-10-revert-red.log`): `FAIL! ... 'surviving != nullptr' (reopening before the deferred delete left no visible Settings dialog)`, Totals 2 passed, 1 failed | 8 |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 |
| build re-applied | `cmake --build build --target SettingsDialogReopenTest -j4` (`build-14-reapply-green.log`) | 0 |
| **4b GREEN** | `ctest -R '^SettingsDialogReopenTest$' --output-on-failure` (`test-11-reapply-green.log`) | 0 |
| sibling family | `cmake --build build --target MainWindowTest -j4` (`build-12-mainwindow.log`) then `ctest -R '^MainWindowTest$' --output-on-failure` (`test-9-mainwindow-green.log`) | 0 / 0 |
| main binary | `cmake --build build --target zene -j4` (`build-15-zene-final.log`) | 0 |
| gates (first attempt, test in MainWindowTest) | `python3 .../feature_check.py <worktree>` (`gates-1.log`): FAIL file-length `MainWindowTest.cpp (556)` | 1 |
| gates (final) | `python3 .../feature_check.py <worktree>` (`gates-3.log`, after staging): all eight rows PASS, RESULT: PASS | 0 |

Screenshot: `logs/shots/settings-reopened-before-deferred-delete.png`
(sha256 `2690d3db4576b5f0b2c3dffab07070af44a489e54c140e7542aee0c216a577d2`),
driven by the test itself: after the close-then-reopen-before-flush sequence
and the `DeferredDelete` flush, it captures the surviving dialog through the
product's own `window.screenshot` (`window: "active"`), falling back to the
dialog's `grab()` only if the offscreen platform names another window active
(the `ChannelPickDialogTest::captureDialog` precedent). I opened the PNG: it
shows the Settings dialog (General page, OK/Cancel) - the state the fix
changes, captured after the flush that deleted it before the fix.

## Self-check

- Regression test fails without the fix, passes with it (exit codes): with the
  product patch reverted (`git apply -R logs/fix.patch`, EXIT=0, build EXIT=0)
  the ctest run failed, EXIT=8, at
  `'surviving != nullptr' (reopening before the deferred delete left no visible
  Settings dialog)` (`test-10-revert-red.log`, Totals 2 passed, 1 failed);
  with the patch re-applied (EXIT=0, build EXIT=0) the same ctest passed,
  EXIT=0 (`test-11-reapply-green.log`). The same assertion also failed in the
  first MainWindowTest placement (`test-1-red.log`, EXIT=8).
- Deterministic, no wall-clock timing/sleeps/races: the seam is the explicit
  event-queue flush. The test runs `close()` then the second `window.settings`
  with no `processEvents`/`sendPostedEvents` in between (asserting the guard
  is still non-null), then flushes with
  `sendPostedEvents(nullptr, QEvent::DeferredDelete)` - modelled on
  `CrossfadeEditorTest::reopeningBeforeDeferredDeleteCreatesNewEditor`
  (`tests/src/gui/CrossfadeEditorTest.cpp:207-224`). No timers, sleeps or
  injected timestamps are involved; timing cannot change the outcome.
- Fix at the cause and complete: single handler change at
  `src/gui/ControlCommandsShell.cpp:145-155`; both callers (Edit > Settings
  menu via `MainWindow::showSettingsDialog` at `src/gui/MainWindow.cpp:1359-1364`,
  and the control socket) funnel into it, so fixing the handler covers both.
  No new control command added, so no snapshot/canary movement.
- No collateral damage: no project/config/undo format touched and no limit or
  check added (the flush is a no-op when no deletion is queued, so legitimate
  reuse-while-open is unchanged); normal reuse and delete-on-close behaviour
  unchanged and covered by the untouched `MainWindowTest` (EXIT=0) and by the
  new test's own close/flush assertions. Realtime/audio threads untouched
  (GUI handler only); undo untouched (journalling toggle behaviour preserved
  and asserted). Local TSan does not run on this box (per brief); the change is
  GUI-thread event-queue flushing only, no new cross-thread state.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable - verdict is FIXED (REAL bug,
  reproduced above on this branch before the fix).
- Sibling commands (submit_check ASK list): this commit's product diff touches
  only the `window.settings` handler body in
  `src/gui/ControlCommandsShell.cpp` (plus two includes); the `static
  QPointer<gui::SetupDialog>` at `:144` is local to that handler's lambda, so
  no sibling command can share or be affected by it. In the same file:
  `app.about` (`:170-187`) constructs a fresh dialog per invocation and holds
  no static pointer, so the queued-delete reuse pattern cannot occur;
  `app.online_help` (`:189-209`) opens a browser URL and holds no dialog.
  The remaining listed commands - `app.ask`, `app.help`, `app.task_cancel`,
  `app.tasks`, `app.tour`, `app.tours`, `app.update_check_get`,
  `app.update_check_run`, `app.update_check_set`, `app.version`,
  `app.whats_new` - are registered outside this file, their code is untouched
  by this diff, and none shares state with the settings handler (no helper,
  schema or shared variable was changed), so each stays consistent by
  construction. The other `WA_DeleteOnClose` handlers in this file
  (command palette `:226`, shortcuts `:249`, panels `:273-396`) likewise
  construct a fresh dialog per invocation with no static reuse.
- Registration: new test file added to `tests/CMakeLists.txt`,
  `tests/all-sources.txt` (sorted position) and `tests/fork-sources.txt`
  (ends with newline); gates PASS (`gates-3.log`).
- `git status` clean except this cluster's files at commit time.

## Other findings

- `src/gui/SampleEditorDialog.cpp:161` (`openFor`) reuses an existing editor
  on `open != nullptr && open->clip() == clip` with no `isVisible()`/closing
  check, despite `WA_DeleteOnClose` at `src/gui/SampleEditorDialog.cpp:121` -
  the same latent pattern as this bug (a close-then-immediately-reopen for the
  same clip would re-show the closing editor and lose it to the pending
  delete). Not the reported bug; left unfixed here per scope (finish only the
  reported behaviour). A follow-up should mirror the
  `CrossfadeEditorDialog::openFor` visibility guard there.

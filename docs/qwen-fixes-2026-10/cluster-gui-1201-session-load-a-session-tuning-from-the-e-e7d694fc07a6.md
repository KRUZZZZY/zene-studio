FIXED

gui-1201-session-load-a-session-tuning-from-the-e-e7d694fc07a6: FIXED

## What the finding claimed, and what the code did

Luna's sweep loaded `19-edo.scl` through Edit > Session Tuning, then attempted `broken.scl` and
`middle-c.kbm`.  The scale was refused, the previous table correctly stayed, and the reason appeared
only in the main window's status bar - never as the warning dialog the use names.  The finding's
line (`src/gui/SessionTuningMenu.cpp:70`) is the unattended branch of `run()`:

```cpp
// base e7d694fc07, src/gui/SessionTuningMenu.cpp:66-73
void run(const QString& command, const QJsonObject& args = QJsonObject{})
{
	const ControlResult result = ControlRegistry::instance()->invoke(command, args);
	if (result.ok) { return; }
	if (isUnattendedRun()) { sayUnattendedRefusal(command, result.errorMessage); }   // :70 - log + status bar
	else { QMessageBox::warning(...); }                                             // :71 - the dialog
}
```

and `sayUnattendedRefusal` (`:56-64` at base) posted `statusBar()->showMessage(...)` and nothing else:
no `QMessageBox` was ever constructed on that path.  In the instance the sweep drives this branch is
always taken: `isUnattendedRun()` is `s_agentInstance || platformHasNoDisplay()`
(`src/core/UnattendedRun.cpp:81-84`), and `--control-socket` sets `s_agentInstance`
(`src/core/main.cpp:1334`, `setAgentInstance(true)`; `include/UnattendedRun.h:29-34`).

Verdict: **REAL**.  The expected warning dialog did not exist in the agent-driven session; the status
bar was the whole story, and a status bar elides a long reason (the sweep's own words: "a truncated
error in the status bar").  Luna's doubt was right about one half and wrong about the other: a *modal*
box must never be used there (a nested `exec()` in an agent instance is a wait for a click nobody
makes - `include/UnattendedRun.h:36-45`, task #625), but the answer is a **non-modal** warning box,
which is the pattern this tree already uses for a notice in exactly that situation
(`src/gui/MissingDevicesNotice.cpp:33-42`, `src/gui/SafeStartPrompt.cpp:88-103`).

## The fix (smallest change at the cause)

`src/gui/SessionTuningMenu.cpp:56-70` - the box, shown and raised, never `exec()`'ed:

```cpp
void showRefusalBox(QWidget* parent, const QString& reason)
{
	auto* box = new QMessageBox(QMessageBox::Warning, QMenu::tr("Session Tuning"), reason, QMessageBox::Ok, parent);
	box->setObjectName(QStringLiteral("sessionTuningRefusal"));
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setWindowModality(Qt::NonModal);
	box->show();
	box->raise();
	box->activateWindow();
}
```

`src/gui/SessionTuningMenu.cpp:72-82` (`sayUnattendedRefusal`) now raises that box *and* keeps the
`qWarning` and the status-bar message (`gui-1129`'s half, unchanged and still held by its own test).
The attended branch (`:88-89`) keeps its modal `QMessageBox::warning` - unchanged behaviour.
`include/SessionTuningMenu.h:44-46` documents the corrected contract.

Why nothing blocks: `show()` never enters a nested event loop; `Qt::NonModal` means the box cannot
take the event loop away from the engine or the socket either.  Why the box is still seen: it is
parented to the main window, `raise()`d and given the keyboard, as `ClipEffectsDialog.cpp:136-139` and
`SafeStartPrompt.cpp:101-103` do for their own windows.

## Test matrix (what was checked, and where)

| Path | Case | Test |
| --- | --- | --- |
| normal | a scale that loads: no box, no status-bar text | `aLoadThatWorksSaysNothingInTheStatusBar` (gui-1129), `aLoadThatWorksRaisesNoWarning` (new) |
| failure | invalid `.scl` through Load Scala Scale...: one box, the registry's own reason, `Qt::NonModal`, visible, not modal | `aRefusedScaleLoadRaisesANonModalWarning` (new) |
| failure, sibling entry | invalid `.kbm` through Load Keymap...: its own box with its own reason | `aRefusedKeymapLoadRaisesItsOwnWarning` (new) |
| exhaustion | a second refusal while the first box is up: a second box, and `mts.get_state` still answers (nothing parked in a nested loop) | `repeatedRefusalsLeaveTheWindowAnswering` (new) |
| reconfiguration | load -> reset to 12-TET -> load again, the line re-read from `mts.get_state` | `aScaleIsLoadedAndResetFromTheMenu` (unchanged, still green) |
| evidence | the box renders as a real window (PNG, `SESSION_TUNING_NOTICE_SHOT`) | `theRefusalBoxIsARenderedWindow` (new) |
| audio thread | nothing added runs per period: the change is a `QMenu`/`QAction` handler on the GUI thread; no allocation, lock, wait, file I/O or signal on any audio path (`git diff` touches `SessionTuningMenu.cpp`, its header and one GUI test) | reasoned; see Self-check |
| platforms | `QMessageBox` + `setWindowModality` + `WA_DeleteOnClose` are Qt 4/5/6 API; no Qt-6-only call, no `windows.h` macro, no `std::filesystem`, no POSIX path test (the gate's POSIX check is green) | `tests/fork-sources-gate.sh`, `no-upstream-compile` gates below |

## Commands and results (every log is in this run's `logs/` folder)

| Step | Command | EXIT |
| --- | --- | --- |
| build the test target before any change | `cmake --build build --target SessionTuningMenuTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| baseline run, product untouched | `cd build/tests && ctest -R '^SessionTuningMenuTest$' --output-on-failure > logs/test-1-baseline.log 2>&1` | 0 (5 tests) |
| build the new tests, product still untouched | `cmake --build build --target SessionTuningMenuTest -j4 > logs/build-2-red.log 2>&1` | 0 |
| **RED** | same `ctest` > `logs/test-2-red.log` | **8** - `aRefusedScaleLoadRaisesANonModalWarning`, `aRefusedKeymapLoadRaisesItsOwnWarning`, `theRefusalBoxIsARenderedWindow`: "'box != nullptr' returned FALSE. (no warning box: the reason is only in the status bar)" |
| build the fix (`zene` relinked: the header changed) | `cmake --build build --target zene SessionTuningMenuTest -j4 > logs/build-3-green.log 2>&1` | 0 |
| first green attempt | `ctest` > `logs/test-3-green.log` | 8 - the three tests above passed; the screenshot case failed on `QApplication::activeWindow() == box` (the offscreen platform does not activate a non-modal window). The case was replaced by `theRefusalBoxIsARenderedWindow`, which renders the box itself |
| rebuild | `cmake --build build --target SessionTuningMenuTest -j4 > logs/build-4-green2.log 2>&1` | 0 |
| **GREEN** | `cd build/tests && ctest -R '^SessionTuningMenuTest$' --output-on-failure > logs/test-4-green.log 2>&1` | **0** |
| **GREEN + the evidence PNG** | `SESSION_TUNING_NOTICE_SHOT=<logs>/gui/session-tuning-refusal.png ./SessionTuningMenuTest > logs/test-5-shot.log 2>&1` | 0 |
| GUI route A: a visible `--control-socket` session on a private Xvnc screen | `cd <logs>/gui/real-session && .../venv/bin/python .../ux-sweep/gui.py start build/zene --size 1600x1000 > logs/gui-harness-1.log 2>&1` | 1 - "the instance exited (code -6) before its control socket was usable" |
| GUI route A with software GL (`QT_XCB_GL_INTEGRATION=none LIBGL_ALWAYS_SOFTWARE=1`) | same > `logs/gui-harness-2.log` | 1 - the same abort |
| **GUI harness** (the real binary over its control socket) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui > logs/gui-harness-3.log 2>&1` | **0** - `PASS: shell control-surface driver (every check held)`, `window.screenshot` PNGs `logs/gui/shell-{arrange,mix,edit}.png` |
| 4b save the product patch | `git diff -- src/gui/SessionTuningMenu.cpp include/SessionTuningMenu.h > logs/fix.patch` | 0 |
| 4b revert it | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild reverted | `cmake --build build --target zene SessionTuningMenuTest -j4 > logs/build-12-reverted-final.log 2>&1` | 0 |
| **4b RED** | `cd build/tests && ctest -R '^SessionTuningMenuTest$' --output-on-failure > logs/test-13-red-final.log 2>&1` | **8** - `aRefusedScaleLoadRaisesANonModalWarning`, `aRefusedKeymapLoadRaisesItsOwnWarning`, `repeatedRefusalsLeaveTheWindowAnswering`, `theRefusalBoxIsARenderedWindow` all fail on the missing box (`Totals: 7 passed, 4 failed`) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene SessionTuningMenuTest -j4 > logs/build-13-reapplied-final.log 2>&1` | 0 |
| **4b GREEN restored** | same `ctest` > `logs/test-14-green-final.log` | **0** (100% of 1) |
| GREEN + the final PNG | `cd build/tests && SESSION_TUNING_NOTICE_SHOT=<logs>/gui/session-tuning-refusal.png ./SessionTuningMenuTest > logs/test-15-green-final-shot.log 2>&1` | 0 (11 tests, `Totals: 11 passed, 0 failed`) |
| family build | `cmake --build build --target SessionTuningTest SessionTuningPublicationTest MicrotunerScaleFileTest MenuRefusalNoticeTest OnlineHelpNoticeTest -j4 > logs/build-7-family.log 2>&1` | 0 |
| **family run** | `cd build/tests && ctest -R '^(SessionTuningMenuTest\|SessionTuningTest\|SessionTuningPublicationTest\|MicrotunerScaleFileTest\|MenuRefusalNoticeTest\|OnlineHelpNoticeTest)$' --output-on-failure > logs/test-16-family-final.log 2>&1` | **0** (6 / 6) |
| **gates** | `FEATURE_CHECK_LOG_DIR=<logs>/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | **0** - 8 rows, all PASS, `RESULT: PASS` |

The same cycle ran twice more while the suite was being settled; `logs/build-5-reverted.log` +
`logs/test-6-red-reverted.log` (EXIT 0 / 8) and `logs/build-9-reverted.log` +
`logs/test-10-red-reverted.log` (EXIT 0 / 8) are the earlier identical RED proofs, and
`logs/build-6-reapplied.log` + `logs/test-7-green-restored.log`,
`logs/build-10-reapplied.log` + `logs/test-11-green-restored.log`,
`logs/build-8-final.log` + `logs/test-9-final.log` and `logs/build-11-exhaustion.log` +
`logs/test-12-final.log` the green ones.  `logs/test-3-green.log` (EXIT 8) is kept on purpose: it is
the run in which the over-strong `activeWindow()` assertion was found, before it was replaced.

## The GUI evidence

| file | sha256 | what it shows |
| --- | --- | --- |
| `logs/gui/session-tuning-refusal.png` (400x139) | `23a44c8482ac71dfeed9fb623ae1b307d8d1524da22c020b21e4c0ed30dcc367` | the box the product raised for a refused `Load Scala Scale...`, rendered by the test from the very widget the product created: warning icon, the registry's whole reason (`... 'shot.scl' does not look like a .scl file (the .scl file declares 5 degrees but carries 1 interval lines)`) and OK. Driven by `theRefusalBoxIsARenderedWindow`, which triggers the real `QAction` found in the real `MainWindow` menu bar |
| `logs/gui/shell-arrange.png`, `shell-mix.png`, `shell-edit.png` | see `gui-harness-3.log` | `window.screenshot` of the running `zene` binary from the GUI harness (the same binary this fix built), three views |

Honest limit of the evidence: a *visible* `--control-socket` session could not be started on this box -
`Xvnc` + Qt's `xcb` backend abort the instance (both attempts above, code -6; the same failure the
`gui-1129` MIDI-learn lane recorded).  So the PNG of the refusal box comes from the product's real
window in the widget test (driven through the real menu action, not through the command), and
`window.screenshot`'s "active" window could not be made to be the box under the offscreen platform
(`QApplication::activeWindow()` stays the main window there - measured in `logs/test-3-green.log`).
Consequence for a reviewer on a real display: the box is raised and given the keyboard, but I have not
seen it become `activeWindow()` offscreen, so `window.screenshot {"window":"active"}` may capture the
main window instead of the box; `grab()` of the box is what the artifact above is.

## Callers and siblings checked

- All four entries of the menu go through the one `run()` (`src/gui/SessionTuningMenu.cpp:84-90`):
  Load Scala Scale... and Load Keymap... (`addLoad`, `:147-148`), Reset to 12-TET (`:149-151`),
  Publish as MTS-ESP Master (`:152-159`).  The two load entries are held by the two refusal tests; the
  reset/master entries are unchanged in behaviour (`result.ok` -> nothing, as before).
- `showState()` (`:98-105`) is untouched: it reports `mts.get_state` in the menu line, no dialog.
- The attended branch keeps its modal `QMessageBox::warning`: no change for a person at the desktop.
- `include/SessionTuningMenu.h` has one other includer (`src/gui/MainWindow.cpp:91`); `zene` was rebuilt
  for it (`build-3-green.log`, `build-13-reapplied-final.log` both compile `MainWindow.cpp`).
- The other menus that post a status-bar-only refusal (`src/gui/ChainPresetMenu.cpp:70,79`,
  `src/gui/ClipEditsMenu.cpp:79`, `src/gui/ClipEffectsDialog.cpp:168`,
  `src/gui/CommandRun.cpp:55-60`) are separate findings, not this cluster - listed under Other findings.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes.  `logs/fix.patch` = `git diff -- src/gui/SessionTuningMenu.cpp include/SessionTuningMenu.h`
(EXIT 0), `git apply -R logs/fix.patch` EXIT 0, rebuild EXIT 0
(`logs/build-12-reverted-final.log`), `ctest` **EXIT=8** with four failures
(`logs/test-13-red-final.log`), `git apply logs/fix.patch` EXIT 0, rebuild EXIT 0
(`logs/build-13-reapplied-final.log`), `ctest` **EXIT=0** (`logs/test-14-green-final.log`), and the
same test binary with the PNG seam EXIT=0, 11 passed (`logs/test-15-green-final-shot.log`).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
No sleep, no timer, no thread, no retry, no wall clock.  The seams are the ones this file already had
and one new env var: `setSessionTuningPicker` (`include/SessionTuningMenu.h:52`) returns the fixture
path instead of opening a file dialog, so the refusal is produced synchronously on the GUI thread by
the real `QAction::trigger()`; the box is found by the object name the product sets
(`sessionTuningRefusal`) plus the registry's exact reason; the PNG is written only when
`SESSION_TUNING_NOTICE_SHOT` names a path.  `dismiss()` / `dismissAll()` close the boxes and flush the
deferred deletes, so the next case starts from a known window state.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and**
**stays consistent.**  The cause is the unattended branch never constructing a dialog; the fix is in the
one helper every refused entry of this menu calls (see "Callers and siblings checked"), the status bar
and the log are kept, and the attended modal branch is untouched.  The two load entries and the repeat
case are exercised by tests; `MicrotunerScaleFileTest`, `SessionTuningTest`,
`SessionTuningPublicationTest`, `MenuRefusalNoticeTest` and `OnlineHelpNoticeTest` stay green
(`logs/test-16-family-final.log`, 6/6).

**? No collateral damage: old projects and saved data still load as before, and any limit or check you**
**added does not hit other callers that legitimately exceed it.**  No project, XML or session data is
touched: the change adds one window and deletes itself on close (`Qt::WA_DeleteOnClose`); no limit or
check was added anywhere.  Loading a project cannot reach this code at all (it needs a menu refusal).
The saved-data path is unchanged, and the tuning table itself is loaded by the same `mts.*` commands as
before - `logs/test-16-family-final.log` re-runs `SessionTuningTest` (scale/keymap parsing) and
`SessionTuningPublicationTest`.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.**
Not claimed - the verdict is FIXED, and the pre-fix code that shows the defect is quoted above
(`src/gui/SessionTuningMenu.cpp:70` at base `e7d694fc07`, with `sayUnattendedRefusal` constructing no
dialog).

**? Nothing you added runs on the audio thread (allocation, free, lock, wait, I/O, signal).**
Yes, nothing.  The whole diff is one `QMenu` handler pair plus a static-cast-free helper, on the GUI
thread, reached only from `QAction::triggered`; `git diff` touches `src/gui/SessionTuningMenu.cpp`,
`include/SessionTuningMenu.h` and `tests/src/gui/SessionTuningMenuTest.cpp` - no `Song`, `Engine`,
`AudioEngine`, `Effect` or `PlayHandle` file.  No undo step is created (the tuning table is not
project state): undo depth is unchanged, and no control command was added.

## Other findings

- The same refusal shape is status-bar-only in `src/gui/ChainPresetMenu.cpp:70,79`,
  `src/gui/ClipEditsMenu.cpp:79`, `src/gui/ClipEffectsDialog.cpp:168` and
  `src/gui/CommandRun.cpp:55-60` (`logHeadlessRefusal`).  If the owner's expectation is "a refused
  menu command gives a warning dialog", those menus carry the same defect and deserve their own
  findings; this cluster changed only Session Tuning.
- The Session Tuning file picker (`src/gui/SessionTuningMenu.cpp:50-54`) is a modal
  `QFileDialog::getOpenFileName`.  In an agent-driven instance that call blocks until someone answers
  it - the very hazard this fix avoids for the refusal.  Out of this cluster's scope (it is how the
  sweep reached the menu at all, through a real screen), but it is the reason the box can only be
  produced after the picker returns.
- A visible `--control-socket` session cannot be started on this box: `Xvnc` + Qt's `xcb` backend abort
  the instance (`logs/gui-harness-1.log`, `logs/gui-harness-2.log`, exit 1 / instance code -6).  That is
  an environment limitation, recorded here so the next lane does not re-derive it.

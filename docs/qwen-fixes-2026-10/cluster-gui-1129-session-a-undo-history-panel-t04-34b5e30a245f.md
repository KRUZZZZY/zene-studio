FIXED

gui-1129-session-a-undo-history-panel-t04-34b5e30a245f: FIXED. The Undo History rows name the edit the way the palette, the command forms and the keyboard-shortcuts page name it ("Set Memory Budget"), never the command id it was recorded under ("script.set_memory_budget"); the id stays in the row's tooltip.

## Decision and evidence

REAL. The row text was built from the transaction's `command` field verbatim, which is the command id. `src/gui/UndoHistoryPanel.cpp` at HEAD `34b5e30a24`:

* `transactionText()` started the row with `tx.value(QStringLiteral("command")).toString()` (`src/gui/UndoHistoryPanel.cpp:74` at HEAD).
* its only caller built the list item from it: `new QListWidgetItem(transactionText(tx), m_list)` (`src/gui/UndoHistoryPanel.cpp:315` at HEAD).
* `command` is the id by construction: `tx.command = commandId` (`src/core/ControlRegistry.cpp:608` for the `__transaction` path, `:589` for the honest no-payload path), and `control.transactions` publishes it as `"command"` (`src/core/ControlTransactions.cpp:138`).

Measured this session, not inferred: the RED run below printed the row text `script.set_memory_budget | track.add` - the sweep's two examples (`script.set_memory_budget`, `clock.slave_set`) are ids this panel renders as-is.

The intended contract that makes it a defect, not a choice: commands are shown to a person by a derived name, with the id secondary. `include/CommandMetadata.h:37-43` states it ("the palette and the command forms show a command by a name a musician reads, with its id secondary") and `commandName()` implements it (`src/gui/CommandMetadata.cpp:255-268`, declared at `include/CommandMetadata.h:48`). The existing GUI surfaces already use it - the palette (`src/gui/CommandPalette.cpp:158`), the command forms (`src/gui/CommandForm.cpp:81`), the shortcuts page, which is the closest sibling (a table cell shows `commandName(entry.command)` and the row's tip carries the id, `src/gui/ShortcutsPage.cpp:59-62`), and the assistant (`src/gui/WorkspaceWindows.cpp:62`). Undo History was the one list of commands that skipped it.

## Fix

`src/gui/UndoHistoryPanel.cpp` only (three edits, 22 lines):

* `commandText(id)` (`:72-78`) - the row's name: `commandName(id)`, falling back to the id only when the derivation is empty (`commandName` always returns something for a non-empty id).
* `transactionText()` now starts from `commandText(tx.command)` (`:92`); the "(x%1, one step)" and "- cannot be undone" suffixes are unchanged.
* `transactionTip(tx)` (`:80-87`) - the row's tooltip: the command id the step was recorded under, then the mechanism text the tooltip already carried. This is the `ShortcutsPage` arrangement (name in the cell, id in the tip), so nothing the old row told a person is lost, and a person who wants to script the step can still read which command it was.
* `refresh()` uses it at the one place the rows are built (`:333-334`).

Siblings checked, all consistent: the wire format is untouched - `control.transactions` still reports `command` as the id (`src/core/ControlTransactions.cpp:138`), so agents and scripts see exactly what they saw before; `stepsBackTo()` / the jump (`:164-176`, `:226-238`) and every other panel member is unchanged; the palette, forms, shortcuts page and help already name commands and are not touched. No command was added and no control behaviour changed, so the `ControlCommandsSnapshot` canary does not move.

Not changed, deliberately: the note at the foot of the panel still says "(control.history_jump)" (`:201-204`). That is a prose cross-reference naming the command the button runs - the same convention the panel's own command description uses (`src/gui/ControlCommandsShell.cpp:248-253`) - and it is not a history row. See "Other findings".

## Regression test

`tests/src/gui/UndoHistoryPanelTest.cpp::theRowsNameTheActionInsteadOfItsCommandId` (file already registered; no new file). It drives the finding's repro through the registry - `script.set_memory_budget` to the smallest budget the command declares, whose id is snake_case - opens the panel over the real engine, and asserts:

* a row contains `Set Memory Budget` (the readable name of `script.set_memory_budget`);
* no row's text contains `_` or `.` (the T04 heuristic, as an invariant over every row the record holds);
* that row's tooltip contains `script.set_memory_budget` (the id is still reachable from the panel).

Deterministic: no clock, sleeps, threads or wall-clock values. It reads the budget back from `ScriptEngine::memoryBudget()` and restores it at the end, so the later slots in the file see the engine state they saw before. `ScriptEngine::instance()` is a function-local static with inline atomic accessors (`include/ScriptEngine.h:354-355`), so no engine start is involved.

### Test matrix (procedure step 3)

| Path | Coverage |
| --- | --- |
| Normal | A recorded command with a snake_case id (`script.set_memory_budget`) renders as its name; the invariant loop covers every row the record holds, including ids without an underscore (`track.add` -> `Add Track`). |
| Failure | The panel cannot fail this way: `commandName()` is total over an id, and `commandText()` falls back to the id only if the derivation is empty. An empty `command` cannot occur - `tx.command = commandId` from `recordTransactionOf`, and `recordCompletedEdit` passes a command id too. |
| Exhaustion / reconfiguration | Row text does not depend on the record's bounds or on the panel's cap boxes: eviction happens in `ControlRegistry::trimTransactions()`, before the panel reads, and the panel renders whatever `control.transactions` retained. The cap boxes and the saved-history row are untouched by this change (their slots pass). |
| Audio thread | Nothing added on the audio thread: the whole change is in a dialog opened from the menu, on the GUI thread; no allocation, lock, wait or log was added to render/process code. |
| Platforms | Only Qt-5-compatible API is used (`QString`, `QLatin1Char`, `QListWidgetItem::setToolTip`); `commandName()` is already compiled and linked by Qt 5 and MSVC builds (`src/gui/CMakeLists.txt:112`). |

## Commands and exit codes

Logs are the numbered files in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-undo-history-panel-t04-34b5e30a245f.r1/logs/`. Every command was run from this worktree; nothing was piped.

| Evidence | Command | Result |
| --- | --- | --- |
| Build with the test, fix absent | `cmake --build build --target UndoHistoryPanelTest -j4` (log `build-1-red.log`) | EXIT=0 |
| RED | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure` (log `test-1-red.log`) | EXIT=8 - `FAIL!  : UndoHistoryPanelTest::theRowsNameTheActionInsteadOfItsCommandId() 'budgetRow >= 0' returned FALSE. (script.set_memory_budget \| track.add)`; `Totals: 8 passed, 1 failed, 0 skipped` |
| Build with the fix | `cmake --build build --target zene UndoHistoryPanelTest -j4` (log `build-2-green.log`) | EXIT=0 |
| GREEN | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure` (log `test-2-green.log`) | EXIT=0 - `1/1 Test #540: UndoHistoryPanelTest ... Passed`, `100% tests passed out of 1` |
| Family build | `cmake --build build --target UndoHistoryPersistenceTest UndoHistoryOptionsTest -j4` (log `build-3-family.log`) | EXIT=0 |
| Family | `cd build/tests && ctest -R UndoHistory --output-on-failure` (log `test-4-family.log`) | EXIT=0 - `UndoHistoryPersistenceTest`, `UndoHistoryOptionsTest`, `UndoHistoryPanelTest` all `Passed`, `100% tests passed out of 3` |
| 4b: product patch out | `git diff -- src/gui/UndoHistoryPanel.cpp > <logs>/fix.patch; echo DIFF_EXIT=$?` then `git apply -R <logs>/fix.patch; echo REVERSE_EXIT=$?` | DIFF_EXIT=0, REVERSE_EXIT=0 (`git status` then showed only the test file modified) |
| 4b: rebuild without the fix | `cmake --build build --target zene UndoHistoryPanelTest -j4` (log `build-4-red2.log`) | BUILD_EXIT=0 |
| 4b: RED again | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure` (log `test-5-red2.log`) | TEST_EXIT=8 - the same `'budgetRow >= 0' returned FALSE. (script.set_memory_budget \| track.add)`; `Totals: 8 passed, 1 failed` |
| 4b: patch back | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | APPLY_EXIT=0 (`git status`: both files modified) |
| 4b: rebuild with the fix | `cmake --build build --target zene UndoHistoryPanelTest -j4` (log `build-5-green2.log`) | BUILD_EXIT=0 |
| 4b: GREEN again | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure` (log `test-6-green2.log`) | TEST_EXIT=0 - `1/1 ... Passed` |
| GUI harness (real binary, control socket) | `QT_QPA_PLATFORM=offscreen python3 <run tmp>/drive_undo_history.py <worktree>/build/zene <logs>` (log `gui-2-harness.log`) | EXIT=0 - `script.set_memory_budget -> changed:true`, `clock.slave_set -> enabled:false`, `window.undo_history -> {"rows": 2, "shown": true}`, two screenshots written |
| Screenshot of the panel after the driven edits | `window.screenshot {path: <logs>/undo-history-active.png, window: "active"}` via the same driver | 609x420 PNG, `sha256=baaa1f510fbdd996b7e5d130c7489d50233df5375277a783a80a9750e6ca86bd`; the rows read `Set Slave` and `Set Memory Budget` |
| Screenshot of the main window | `window.screenshot {path: <logs>/undo-history-main.png, window: "main"}` | 1600x1000 PNG, `sha256=f6493edfc847c8ea39ccb09ab7acd2116be5faa0446c1ccf3f79d17ba87cb1f1` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `gates-1-feature-check.log`) | EXIT=0, `RESULT: PASS` - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS |

Step 4b exactly as run:

```
git diff -- src/gui/UndoHistoryPanel.cpp > <logs>/fix.patch          # DIFF_EXIT=0
git apply -R <logs>/fix.patch                                        # REVERSE_EXIT=0
cmake --build build --target zene UndoHistoryPanelTest -j4           # BUILD_EXIT=0
cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure  # TEST_EXIT=8  (FAIL!)
git apply <logs>/fix.patch                                           # APPLY_EXIT=0
cmake --build build --target zene UndoHistoryPanelTest -j4           # BUILD_EXIT=0
cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure  # TEST_EXIT=0  (PASS)
```

The first family run (`test-3-family.log`, EXIT=8) is reported as it happened: `UndoHistoryPersistenceTest` and `UndoHistoryOptionsTest` are in this tree's test list but their binaries had never been built here, so ctest said `Not Run` / `Unable to find executable`. They were built (log `build-3-family.log`) and the family then passed 3/3. That is a build-tree state, not a result of this change.

## Files committed

* `src/gui/UndoHistoryPanel.cpp` - the fix (already listed in `tests/fork-sources.txt:2495` as a fork file; no list change).
* `tests/src/gui/UndoHistoryPanelTest.cpp` - the regression test (existing file).
* `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-undo-history-panel-t04-34b5e30a245f.md` - this report.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** RED before the fix: `test-1-red.log`, EXIT=8, `'budgetRow >= 0' returned FALSE. (script.set_memory_budget | track.add)`. RED again through the 4b reversal: `test-5-red2.log`, EXIT=8, same message. GREEN with it: `test-2-green.log` and `test-6-green2.log`, EXIT=0. The reversal only touched `src/gui/UndoHistoryPanel.cpp`, and the library and test binary were rebuilt each way before the run.
* **The test is deterministic.** No sleeps, no wall-clock values, no threads and no races: one synchronous command call, one synchronous panel construction, then string comparisons. The engine's memory budget is read back and restored, so slots are independent. No skip, no `QEXPECT_FAIL`.
* **The fix is at the cause and complete.** The cause is the row text, not the record: `transactionText()` took the raw `command`, and `command` is the id by construction. Every path into it was checked (its one caller, `refresh()`), and the wider value it reads was checked (`control.transactions` still publishes the id, so no wire or agent-facing change). The sibling surfaces that already name commands were checked and are consistent; the shortcuts page supplied the shape (name in the cell, id in the tip).
* **No collateral damage.** Old projects and saved data are untouched: no serialisation, no journal, no snapshot, no record format changed, and the panel still counts journal steps for a jump exactly as before. No limit or check was added, so no other caller can be rejected by one. No control command was added or changed, so the snapshot canary is unmoved. Nothing new runs on the audio thread - the change is inside a dialog opened from the menu, on the GUI thread; the undo stack still takes one step per edit because this change records nothing.
* **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. It was not already fixed on this branch (the code at HEAD read the id verbatim, and the RED run reproduced it), and it is not the intended contract (the panel's own note and the product's naming rule say a command is shown by its name, with the id secondary).
* **Gates:** `feature_check.py` EXIT=0, `RESULT: PASS`, all eight rows PASS (log `gates-1-feature-check.log`). Complexity and file-length report "no new item in your files".
* **GUI harness:** run on the real binary over the control socket (`gui-2-harness.log`, EXIT=0); the panel after the driven edits is in `undo-history-active.png` (`sha256=baaa1f51...`), showing `Set Slave` and `Set Memory Budget` where the sweep saw `clock.slave_set` and `script.set_memory_budget`.

## Other findings

* The panel's foot note still contains `(control.history_jump)` (`src/gui/UndoHistoryPanel.cpp:204`). It is prose naming the command the "Undo to Here" button runs, in the same style as the panel's command description, and it is not a history row - out of scope for this finding, so it was left alone. A later sweep may still want it reworded.
* `UndoHistoryPersistenceTest` and `UndoHistoryOptionsTest` were not built in this tree's `build/` (ctest reported `Unable to find executable`). Built and run here; both pass.

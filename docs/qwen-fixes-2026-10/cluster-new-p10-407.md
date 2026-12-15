FIXED

Cluster new-p10-407: the Tasks list rebuild preserved the focused row **number**; it now preserves the focused job's **id**, so a job that begins (or goes) while a Cancel is focused can no longer hand Enter to a different job.

## Verdict basis

REAL, on this branch. `src/gui/TaskIndicator.cpp:219-237` (pre-fix `rebuild`):

```cpp
int focused = -1;
for (int i = 0; i < rowCount(); ++i)
{
    if (cancelButton(i) != nullptr && cancelButton(i) == focusWidget()) { focused = i; }
}
clearRows();
...
if (QPushButton* again = cancelButton(focused)) { again->setFocus(Qt::OtherFocusReason); }
```

The list is newest first (`TaskIndicator.cpp:242`, `refresh()` reverses `TaskCenter::tasks()`), so when a new job begins it takes row 0 and every existing row moves down one. The saved number then names the new job's Cancel; pressing Enter/Space on it cancels that job (`TaskIndicator.cpp:197`, wired to `task.cancel` with the row's `task.id`). The same applies in reverse when a job above the focused one ends.

Not ALREADY-FIXED: the row-index code above is what was on the branch this session; `Row.id` already existed (`include/TaskIndicator.h:73-80`) and `updateInPlace` already compared ids (`TaskIndicator.cpp:210`), but `rebuild` never used the id for focus. Task ids are unique and never reused within a session (`include/TaskCenter.h:163`, `m_nextId = 1`, incremented per `begin`), so the id is a stable key for the restore.

## Fix (what changed)

`src/gui/TaskIndicator.cpp:219-246` only. `rebuild` now records the focused row's **task id** (from `Row.id`, the same id `makeRow` stamped at `TaskIndicator.cpp:176`), deletes and rebuilds the rows, then focuses the rebuilt row whose id matches — if that job is still there and still cancellable. If the focused job ended or lost its Cancel, no other job's button is focused (the old code would have focused whatever took the number). No header change: `Row` already carried `id`.

Sibling check: `popUpAt` (`TaskIndicator.cpp:284-289`) focuses row 0 on open — intended (first job, newest first), unchanged. No other caller restores focus by row number: a `multi_grep` of `focusWidget()`/`setFocus(` over `src/gui/*.cpp` this session found no sibling rebuild-restore pattern (the matches are open-time focuses and navigation). `TaskList::rebuild` is reached only from `refresh()` (`TaskIndicator.cpp:243`), itself from the poll timer, the queued `changed` connection, and `popUpAt`.

## Regression test

`tests/src/gui/TaskIndicatorTest.cpp:152-191`, `aRebuildKeepsFocusOnTheFocusedJobsCancel`. It drives the real `TaskList`: begins a cancellable job, shows the list, focuses its Cancel, begins a second (newer) job, refreshes (a rebuild), then asserts (a) the focus is on the **first** job's rebuilt Cancel (row 1, accessible name contains "Split stems"), and (b) clicking that focused button runs the first job's cancel function and not the second's.

Deterministic: no threads, timers or sleeps; the cancel functions are lambdas setting local bools. Two focus-reading notes learned this session, both in the test's comments: the popup's own focus is read with `QWidget::focusWidget()` (Qt 6 docs: "the last child of this widget that setFocus had been called on"), because `QApplication::focusWidget()` is null offscreen until activation lands; and no event-loop turn may intervene between `setFocus` and the read, because offscreen `processEvents()` drops the popup's focus (`CommandPaletteFocusTest.cpp:145` is the precedent).

## Proof that the test catches the bug (step 4b)

Product patch: `logs/fix.patch` (`git diff -- src/gui/TaskIndicator.cpp`). Commands from the worktree; tests from `build/tests`.

| Step | Command | Exit | Log |
|---|---|---|---|
| Create patch | `git diff -- src/gui/TaskIndicator.cpp > .../logs/fix.patch` | 0 | `step4b` (shell output this session) |
| Reverse it | `git apply -R .../logs/fix.patch` | 0 | same |
| Build without the fix | `cmake --build build --target TaskIndicatorTest -j4` | 0 | `build-12.log` |
| Test without the fix | `ctest -R '^TaskIndicatorTest$' --output-on-failure` | **8** | `test-11.log` — `FAIL! ... aRebuildKeepsFocusOnTheFocusedJobsCancel() Actual (list.focusWidget()): QPushButton/... Expected (olderCancel)` at `TaskIndicatorTest.cpp(184)`; 10 passed, 1 failed |
| Reapply | `git apply .../logs/fix.patch` | 0 | same |
| Build with the fix | `cmake --build build --target zene TaskIndicatorTest TaskCenterTest -j4` | 0 | `build-13.log` |
| Test with the fix | `ctest -R '^(TaskIndicatorTest\|TaskCenterTest)$' --output-on-failure` | **0** | `test-12.log` — 2/2 passed |

Earlier RED runs (`test-1.log`, `test-2.log`, exit 8) failed at the test's own focus setup (line 170/171, null focus) — a wrong test, fixed by reading `QWidget::focusWidget()` synchronously as described above; the final RED (`test-11.log`) fails at the rebuild assertion (line 184), which is the bug.

## GUI harness (the `src/gui` requirement)

`tests/src/gui/TaskIndicatorFocusCaptureTest.cpp` (new, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` — both recipe copies — and `tests/all-sources.txt`). It runs the real `GuiApplication`, **clicks the shell's own Tasks indicator** (`indicator->click()`, `src/gui/shell/ShellChrome.cpp:490` hosts it), focuses one job's Cancel, begins a newer job, refreshes, and renders the open list.

Rendering: the product's `window.screenshot` command (`src/gui/ControlCommandsShell.cpp:393-429`) with `window:"active"` is tried first (after `list->activateWindow()`); offscreen keeps no active-window bookkeeping (`ChannelPickDialogTest.cpp:90-110` documents the same), so the harness falls back to the list's own `grab().save()` — the precedent's mechanism, and the log line names which ran (`harness-direct.log`: "captured the task list with its own grab() (no active window on this platform)").

Captures, opened and checked this session (`$QWEN_CAPTURE_DIR` = the run's `logs/capture`):

- `task-focus-before.png`: one row ("Split stems", Running) with a blue focus ring on its Cancel.
- `task-focus-after.png`: two rows, newest first — "Extract audio" (Cancel **without** a ring) above "Split stems" (Cancel **with** the blue ring, one row down). That is the state the fix leaves; before the fix the ring goes to the top row.

Round 1's capture re-focused the button before grabbing (`olderCancel->setFocus(...)` at what was then `TaskIndicatorFocusCaptureTest.cpp:137`); the reviewer rightly sent it back as proving nothing. Round 2 removes every `setFocus` after the rebuild. What remains is only *delivery* of the focus the rebuild already set, probed this session (`harness-16.log` to `harness-22.log`):

- `QApplication::focusWidget()` and `QWidget::focusWidget()` disagree offscreen: after the rebuild the application's focus widget is the *old* generation's button, still alive because `clearRows()` defers its deletion (`deleteLater`, `TaskIndicator.cpp:157`); the widget-level getter names the new button. Flushing the deferred deletions (`QEvent::DeferredDelete`) empties the application focus (asserted).
- `QWidget::setFocus` docs: a focus set on an inactive window is delivered "when the window becomes active". Offscreen, `activateWindow()`/`qWaitForWindowActive` never delivers it for a top-level popup, and neither does a synthetic `QFocusEvent` nor re-`show()` (probed, all logged).
- Delivery in the before-case happened at `show()` time, because `popUpAt` focuses row 0 *before* `show()` (`TaskIndicator.cpp:285-288`: `show()` then `setFocus`... in fact its own ordering delivered). The harness therefore hides and re-shows the *window* — visibility only, no focus decision — after which `olderCancel->hasFocus()` is true and `QApplication::focusWidget() == olderCancel`, asserted before the grab. The only `setFocus` that ever ran on the new button is the rebuild's own (`TaskIndicator.cpp:240`).

The captured ring is thus the rebuild's own focus, delivered by the platform. Red/green on this round's logs: with `logs/fix.patch` reversed, both the product test (`TaskIndicatorTest.cpp:184`) and the harness (`TaskIndicatorFocusCaptureTest.cpp:134`) fail on the focus comparison (`test-red.log`, ctest exit 8); with it applied, 3/3 pass (`test-green.log`, exit 0) and the after-capture is byte-identical to round 1's (`sha256 1b6c6a3b…`, now honestly produced).

## Other tests and gates this session

| What | Command | Exit | Log |
|---|---|---|---|
| Build test (RED setup) | `cmake --build build --target TaskIndicatorTest -j4` | 0 | `build-2.log` |
| Family with fix | `ctest -R '^(TaskIndicatorTest\|TaskCenterTest\|TaskIndicatorFocusCaptureTest)$' --output-on-failure` | **0** | `test-19.log` — 3/3 passed |
| Capture harness (direct binary, `-v2`) | `./TaskIndicatorFocusCaptureTest -v2` with `QWEN_CAPTURE_DIR` set | **0** | `harness-direct.log` |
| Gate table | `python3 .../feature_check.py <worktree>` | see below | `gate-1.log` |

Gate table, first run (`gate-1.log`, uncommitted new file): `fork-sources` and `all-sources-reproduce` FAIL with a diff showing exactly one line — my new `tests/src/gui/TaskIndicatorFocusCaptureTest.cpp` — because both recipes derive from `git diff --name-only --diff-filter=A <base> HEAD`, which cannot see an uncommitted file. The other six gates PASS. Committing the file is the fix the gate itself prescribes ("Fix by re-deriving the list... never delete a path the recipe derives"). Re-run after commit `f7e5cedc47` (`gate-2.log`, exit 0): all eight PASS — `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` (no new item), `file-length` (no new item).

## Self-check

- **Decision with evidence:** REAL — `src/gui/TaskIndicator.cpp:219-237` pre-fix preserved the row number; newest-first ordering (`:242`) makes that number name a different job after an insertion; `Row.id` (`include/TaskIndicator.h:75`) and `updateInPlace`'s id comparison (`TaskIndicator.cpp:210`) show the id was available and stable; ids are unique per session (`include/TaskCenter.h:163`).
- **Regression test fails without the fix, passes with it:** `test-11.log` exit 8 (focus on the wrong button, line 184) with `logs/fix.patch` reversed; `test-12.log` exit 0 with it applied. Both builds exit 0 (`build-12.log`, `build-13.log`).
- **Test is deterministic:** no wall-clock, sleep or race — synchronous `setFocus`/`refresh`, local lambda flags. (An earlier draft used `QTest::qWaitFor` polling; replaced by the synchronous `QWidget::focusWidget()` read.)
- **Fix at the cause, complete:** only `rebuild` restored focus by number; it now restores by id. `popUpAt`'s row-0 focus on open is intended and untouched. No caller left inconsistent (`refresh` is the only `rebuild` caller).
- **No collateral damage:** behaviour changes only when the focused job's row moves or disappears — in the disappearance case the old code focused a stranger's Cancel, the new code focuses nothing. Progress-only refreshes still take `updateInPlace` (existing cases pass, `test-19.log`). No data, project or wire format touched; no new command (`commands_snapshot.json` untouched); nothing on the audio thread (GUI main-thread widget code only, no allocation beyond the existing row rebuild).
- **GUI harness:** `TaskIndicatorFocusCaptureTest` drives the indicator's own click and captures the popup after the rebuild; both PNGs opened and checked (ring on the first job's Cancel, one row down). Command and exit: `ctest -R '^TaskIndicatorFocusCaptureTest$'` from `build/tests`, exit 0; direct binary exit 0 (`harness-24.log`). It renders via the list's own `grab()` offscreen after trying `window.screenshot window=active` — the `ChannelPickDialogTest` precedent, logged either way. Round 2: no `setFocus` after the rebuild (see the GUI harness section); the ring is the rebuild's own focus delivered by a window hide/show cycle, asserted via `hasFocus()`/`QApplication::focusWidget()` immediately before the grab.
- **Gates:** first run `gate-1.log`: 6 PASS, `fork-sources`/`all-sources-reproduce` FAIL solely because the new harness file was uncommitted (the recipes derive from `HEAD`). Re-run after commit `f7e5cedc47`: `gate-2.log` exit 0, all eight PASS (table above).
- **Completion check:** `python3 .../submit_check.py <worktree> new-p10-407` exit **0** (`submit-1.log`): PASS for commits on the branch, clean tree, the report, tests added or changed, new test files registered in `tests/CMakeLists.txt`, and gates; RESULT: PASS. Its five "?" items are answered by the bullets above (red/green exits, determinism, completeness/siblings, collateral damage, and the verdict-basis citations — this verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE citation item does not apply).

## Other findings

- The offscreen platform drops a popup's focus on any event-loop turn and never names it the active window; every focus assertion in GUI tests has to work around this (this cluster's test, `CommandPaletteFocusTest`, `ChannelPickDialogTest` all do, differently). A shared helper would help, but it is outside this finding.
- `TaskList` is constructed with `Qt::Popup` (`TaskIndicator.cpp:99`) yet shown with `show()` in tests rather than `popUpAt`; production always goes through `popUpAt`/`setListShown`. Noted, not changed.

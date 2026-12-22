FIXED

# Cluster new-p21-225-port: ListTable::setRows keeps a stale sort column across same-sized header changes

**Verdict: FIXED (REAL).** Port of the earlier new-p21-225 fix (commit `f7f30884eb` on another branch, not
an ancestor of this one) onto this train. `ListTable::setRows` dropped the sort only when the new header
list was *shorter* than the sort index (`if (headers != m_headers && m_sortColumn >= headers.size())`,
`src/gui/ListTable.cpp:96` as found on this branch). A header list of the same length under other names
left the index in range, so `redraw` sorted the new rows by whatever column took that place, with the
header arrow and the "Sort By" tick on it. The guard now drops the sort whenever the header list changes
at all (`src/gui/ListTable.cpp:96-99`); a refresh under the same headers keeps the sort, which is what
`setRows` documents (`include/ListTable.h:67`: "Show @a rows under @a headers, sorted and filtered as
they were").

## Evidence, in the code

- Before: `src/gui/ListTable.cpp:96` kept `m_sortColumn` unless the new list was shorter. `setRows` is the
  only writer of `m_headers`, so a same-sized change left the sort index pointing at a different column.
- After: `src/gui/ListTable.cpp:96-99` - `if (headers != m_headers) { m_sortColumn = -1; }` before the new
  headers are adopted. `redraw` then shows the list's own order and hides the indicator
  (`src/gui/ListTable.cpp:127-128`); `addSortMenu` ticks "List Order"; `sortRows` validates the index
  (`src/gui/ListTable.cpp:184`).
- Why at the cause: the widget owns three states that must agree - the sort index, the rows' order and the
  header's arrow/tick. The index is only meaningful against the header list it was chosen under, so it
  must be dropped when that list is replaced. Resetting only on a *shorter* list fixes the out-of-range
  case and leaves the wrong-column case.

### Callers and siblings checked

`setRows` is the only function that sets the header list. Its call sites on this branch:

| Caller | Header list | Effect |
| --- | --- | --- |
| `src/gui/CommandListDialog.cpp:255` (`fill`) | `titles` from `m_spec.columns`, fixed when the dialog is built | none: never changes in a dialog's life |
| `src/gui/ShortcutsPage.cpp:147` | five literal titles, called once | none |
| `src/gui/WorkflowRunReport.cpp:110` | three literal titles | none |
| Tests | `tests/src/gui/CommandFormTest.cpp` | the regression below |

`sortRows`, the header click (`cycleSort`), the indicator and the Sort By menu all read the same
`m_sortColumn`, so dropping it keeps them consistent; no other path stores a sort. Each `ListTable` is
built once per surface, so no shipped dialog changes its header list today - the defect is in the shared,
exported class's own contract, which is why the regression drives the class.

## The regression test

`tests/src/gui/CommandFormTest.cpp:985-1021` - `aChangedHeaderListDropsTheSortItNoLongerNames`:

1. two columns `Name`/`Type`, rows `b|zulu` and `a|alpha`, sort by column 1: `sortColumn() == 1`, `a` first;
2. the same headers again (the refresh): the sort and the order stay;
3. `Name`/`Value` with rows `a|10`, `b|9` (same count, other names): `sortColumn() == -1`, the header
   indicator is hidden, and the first cell is `a` (its own order), not the new column's;
4. the list still sorts when asked: `sortRows(1)` puts `9` before `10` by value;
5. the shorter header list still drops the sort (the path the old guard already had).

The env-gated `QWidget::grab()` at `:1006-1011` writes the state at step 3 for the pictures below; it is
not an assertion and runs only when `ZENE_LIST_HEADER_SHOT` is set.

### Test matrix

| Path | Coverage |
| --- | --- |
| normal path | same headers re-passed: the chosen sort and order survive; the list sorts again after the reset |
| failure (the bug) | same-size header change after a valid sort: RED `sortColumn()` was `1`, expected `-1` |
| exhaustion | the header list shrinks under the sort: index dropped |
| reconfiguration | headers replaced, then sorted again by the new column: the new column orders the rows |
| audio thread | none: `ListTable` is a GUI widget, no render/process code touched; no allocation, lock, wait or I/O added to any audio path |
| supported platforms | `QStringList`, `QHeaderView::isSortIndicatorShown`, `QWidget::grab` are Qt 5.15- and Qt 6-safe; the test runs under `QT_QPA_PLATFORM=offscreen` |

## Commands and exit codes (copied from the logs)

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-225-port.r2/logs`. Builds ran from the worktree
root; the test binary and ctest ran from `build/tests`. Each exit code is the value its `echo EXIT=$?`
printed; no command whose exit code is reported was piped.

| Step | Exact command | EXIT |
| --- | --- | ---: |
| RED build (test only, no product change) | `cmake --build build --target CommandFormTest -j4 > LOG/build-1-red.log 2>&1; echo EXIT=$?` | 0 |
| RED run | `./CommandFormTest aChangedHeaderListDropsTheSortItNoLongerNames > LOG/test-1-red.log 2>&1; echo EXIT=$?` | 1 - `Actual (table.sortColumn()): 1`, `Expected (-1)`, `Loc: [../../tests/src/gui/CommandFormTest.cpp(1012)]` |
| GREEN build (list + app) | `cmake --build build --target zene CommandFormTest -j4 > LOG/build-2-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `./CommandFormTest aChangedHeaderListDropsTheSortItNoLongerNames > LOG/test-2-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN family | `ctest -R '^CommandFormTest$' --output-on-failure > LOG/test-3-green-family.log 2>&1; echo CTEST_EXIT=$?` | 0 |
| 4b: save the product patch | `git diff -- src/gui/ListTable.cpp > LOG/fix.patch; echo DIFF_EXIT=$?` | 0 |
| 4b: reverse it | `git apply -R LOG/fix.patch; echo REVERSE_EXIT=$?` | 0 |
| 4b: rebuild reversed | `cmake --build build --target CommandFormTest -j4 > LOG/build-3-reversed.log 2>&1; echo EXIT=$?` | 0 |
| 4b: RED again + before picture | `ZENE_LIST_HEADER_SHOT=LOG/listtable-before.png ./CommandFormTest aChangedHeaderListDropsTheSortItNoLongerNames > LOG/test-4-reversed-red.log 2>&1; echo EXIT=$?` | 1 - the same `1` vs `-1` assertion |
| 4b: restore | `git apply LOG/fix.patch; echo APPLY_EXIT=$?` | 0 |
| 4b: rebuild restored | `cmake --build build --target zene CommandFormTest -j4 > LOG/build-4-restored.log 2>&1; echo BUILD_EXIT=$?` | 0 |
| 4b: GREEN again + after picture | `ZENE_LIST_HEADER_SHOT=LOG/listtable-after.png ./CommandFormTest aChangedHeaderListDropsTheSortItNoLongerNames > LOG/test-5-restored-green.log 2>&1; echo EXIT=$?` | 0 |
| 4b: family again | `ctest -R '^CommandFormTest$' --output-on-failure > LOG/test-6-final-family.log 2>&1; echo CTEST_EXIT=$?` | 0 |
| GUI harness (normal path) | `QT_QPA_PLATFORM=offscreen python3 LOG/gui-drive-list.py build/zene LOG/gui-list-normal-path.png > LOG/gui-drive-1.log 2>&1; echo EXIT=$?` | 0 - `window.shortcuts -> {'entries': 35, 'shown': True}`, `window.screenshot -> {'height': 1000, 'width': 1600}` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1; echo EXIT=$?` | 0 - 8/8 PASS, `RESULT: PASS` |

## Pictures of the driven state

The finding's state - a header list replaced under a valid sort - cannot be reached from a shipped dialog:
every caller passes a fixed header list. It is driven through the widget's own `setRows` inside the
regression and captured from the widget itself (`ZENE_LIST_HEADER_SHOT` grab); both pictures were opened
and checked. The running app's normal path (the Shortcuts page, a real `ListTable` user, driven over the
control socket) is captured too; `window.screenshot` renders the whole shell, so the shortcuts window
itself is not in that frame - the widget grabs are the pictures of the changed state.

| File (in LOG) | sha256 | What it shows |
| --- | --- | --- |
| `listtable-before.png` | `fa40d14414e2c3e2a007bf2a86adef05673bd2a9ce7d2e1eae60277b70336ecd` | product patch reversed: headers `Name`/`Value` under the old sort, an ascending arrow on **Value** (a column nobody picked) and the rows ordered by it (`b|9`, `a|10`) |
| `listtable-after.png` | `4bd49939b34ff2f2664668e05d490a69b7f77050ea9aee0ffcb1c1c017b9ddb6` | with the fix, same rows: no sort arrow, the list in its own order (`a|10`, `b|9`) |
| `gui-list-normal-path.png` | `14ae7e247e386cfd751c863d37942a3156b7e4f8ced736c7d113e86bcd6c2a8c` | the running app after `window.shortcuts` opened the page (35 entries): the shell renders unchanged by the fix |

Driver: `LOG/gui-drive-list.py` (the command in the table above). The two widget pictures are produced by
the regression's `ZENE_LIST_HEADER_SHOT` grab, with the product patch reversed and restored.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Before
  any product change: EXIT=1 (`test-1-red.log`, `Actual (table.sortColumn()): 1 / Expected (-1)`).
  Reverted via `git apply -R` (EXIT=0), rebuilt (EXIT=0), run EXIT=1 (`test-4-reversed-red.log`);
  restored via `git apply` (EXIT=0), rebuilt (EXIT=0), run EXIT=0 (`test-5-restored-green.log`), family
  EXIT=0 (`test-6-final-family.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
  It drives only synchronous `QTableWidget`/`QHeaderView` state: `setRows`, `sortRows`, `sortColumn()`,
  `isSortIndicatorShown()`, `item(0,0)->text()`. No timer, no event-loop wait, no thread. The only seam is
  the `ZENE_LIST_HEADER_SHOT` environment variable used to save a picture (no assertion depends on it).
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** `setRows` is the only header-list writer; its three product call sites are listed
  above and none changes headers in a dialog's life. The sort index's other readers (`redraw`, the
  indicator, `sortRows`, `cycleSort`, the Sort By menu) all follow it, so they stay consistent when it is
  reset. No header declaration changed, so no additional target rebuilds beyond `zene` and
  `CommandFormTest` (both rebuilt, EXIT=0).
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No save, project, command or wire format
  is touched; the change is one condition inside a GUI widget, and the three callers with fixed header
  lists see exactly the old behaviour (their headers never differ, so `m_sortColumn` is untouched on a
  refresh). No limit or check was added anywhere.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.**
  Not applicable: the verdict is FIXED. The bug was present on this branch (the old condition at
  `src/gui/ListTable.cpp:96` as found; RED exit 1 above) and is gone with the fix (`:96-99`).
- **Undo and commands.** No command, control command, reversibility row or undo step is added or changed;
  `ListTable` is not part of the audio thread and performs no allocation, lock, wait or I/O in render code.
- **Other sends of this run.** The change is under `src/gui`, so the GUI harness was run
  (`gui-drive-1.log`, EXIT=0, `window.shortcuts` opened the page) and its screenshot is named above; the
  changed state itself is in the two widget grabs from the regression (`listtable-before.png`,
  `listtable-after.png`), opened and checked. There is no new menu item, key or command to open, because
  the fix changes the list's state handling, not an entry point. No test skip was added.

## Files committed

- `src/gui/ListTable.cpp`
- `tests/src/gui/CommandFormTest.cpp`
- `tests/upstream-modifications.txt` (reason for the inherited test file, appended; list ends with a newline)
- `docs/qwen-fixes-2026-10/cluster-new-p21-225-port.md`

## Other findings

- None beyond the port itself. (The earlier new-p21-225 lane's report noted that
  `CommandListDialog::fill`'s no-columns fallback could change headers between refreshes; no shipped
  `ListSpec` leaves `columns` empty, and with this fix such a change now drops the sort rather than
  sorting by a renamed column. Not changed here.)

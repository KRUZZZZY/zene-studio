FIXED

# cluster-gui-1203-session-browse-project-revisions-in-the--3121c182d6f2: revision timestamps clipped in the Revisions table

## Verdict: REAL (fixed)

The finding's line still pointed at the cause. The shared list kept every column but the last at the style's
default width:

- `src/gui/ListTable.cpp:84` — `horizontalHeader()->setStretchLastSection(true);` and nothing else about column
  widths, so section 0..n-2 are created at `QHeaderView`'s default section size and never measured against what
  they show. The last section takes every remaining pixel.
- `src/gui/CommandListDialog.cpp:255` — `fill()` hands the rows to that table (`m_table->setRows(...)`) and never
  asks for content widths, unlike its two siblings (`src/gui/ShortcutsPage.cpp:148`,
  `src/gui/WorkflowRunReport.cpp:111`, which both call `resizeColumnsToContents()` themselves).
- The Revisions spec puts the time third of four columns (`src/gui/CommandLists.cpp:37`:
  `id, source, timestamp, bytes`), and the value is a full ISO-8601 UTC string
  (`src/core/RevisionTimeline.cpp:370`: `entry.timestamp.toUTC().toString(Qt::ISODate)`, e.g.
  `2026-12-03T21:58:45Z`), so the default column elides exactly the part a person reads.

Measured in the offscreen run at HEAD, the regression test reported:

```
FAIL!  : RevisionsWorkflowTest::theTimestampColumnShowsEachRevisionsWholeTime() 'reason.isEmpty()' returned
FALSE. (row 0's "2026-12-03T21:58:45Z" is drawn as "2026-12-03T2…": the column is 100 px, 96 px of it for
text, "2026-12-03T21:58:45Z" needs 136 px)
```

That is the sweep's `2026-12-03T...` reproduced from HEAD's own product code: 100 px for a 20-character ISO time
that needs 136 px, with the delegate eliding the tail.

## Fix

`src/gui/ListTable.cpp:129-131` — the shared list sizes its own columns to what it shows, once per redraw, and the
last section keeps the window's free width (`setStretchLastSection` in the constructor):

```cpp
	// Every column as wide as the cells it shows, so a whole value reads (an ISO time, a path) instead of the style's
	// default width eliding it; the last column keeps the window's free width (setStretchLastSection in the constructor).
	resizeColumnsToContents();
```

`include/ListTable.h:57-58` records the contract in the class comment ("columns: each one as wide as the cells it
shows ... the last one taking the window's free width").

Why at the cause and not in the Revisions list: two of the three `ListTable` users already work around the missing
behaviour with the same call (`ShortcutsPage.cpp:148`, `WorkflowRunReport.cpp:111`); the third, every
`CommandListDialog` list, never did. After the fix the shared table does it for all of them, so those two explicit
calls are idempotent and the Revisions list, the Track Manager, Groups, Markers, Zones, Plug-ins and the take and
groove lists all show whole cells. No cap is added: a cell wider than the window scrolls, nothing is refused and no
text is dropped.

## Regression test

`tests/src/gui/RevisionsWorkflowTest.cpp` — new slot
`theTimestampColumnShowsEachRevisionsWholeTime()` (`RevisionsWorkflowTest.cpp:359`), driving the real entry point
the sweep used:
`init()` saves the project, mutes a track and saves again; the slot opens `Project tools > Revisions...` through
`ShellCommandMenus::populateProject` (the product's own menu action), and

- finds the column titled `fieldLabel("timestamp")` and requires at least two entries;
- for every row compares the cell text with the row's own `timestamp` field from `revisions.list`, so a row that
  carries a different time than the reply is caught;
- measures the delegate's own elision — `QFontMetrics::elidedText(cell, Qt::ElideRight, columnWidth - 2 *
  QStyle::PM_FocusFrameHMargin)` — and fails with the drawn text, the column's width and the width the text needs;
- repeats the check after `dialog->refresh()` (the list is re-read and redrawn) and after `sortRows(column, false)`
  (the other path into `redraw()`);
- renders the dialog with the product's own `window.screenshot` in its `window: "active"` form into
  `$QWEN_CAPTURE_DIR` (the dialog's own `grab()` only where the platform reports no active window), and logs which
  mechanism produced the PNG.

Helpers stay small (`columnTitled` :150, `cellMargin` :161, `cutCell` :169, `timeColumnReason` :188, `capture` :208);
the file is 396 lines.

## The test catches the bug (procedure step 4b)

`logs/proof-4b-transcript.log` — the product hunks reversed, rebuilt, run, re-applied, rebuilt, run:

| command | EXIT |
| --- | --- |
| `git diff -- src/gui/ListTable.cpp include/ListTable.h > .../fix.patch` | 0 |
| `git apply -R .../fix.patch` | 0 |
| `cmake --build <wt>/build --target zene RevisionsWorkflowTest -j4` (without the fix) | 0 |
| `ctest -R RevisionsWorkflowTest --output-on-failure` (without the fix) | **8** |
| `git apply .../fix.patch` | 0 |
| `cmake --build <wt>/build --target zene RevisionsWorkflowTest -j4` (with the fix) | 0 |
| `ctest -R RevisionsWorkflowTest --output-on-failure` (with the fix) | **0** |

The failing run is `logs/test-3-red-closed.log` (`0% tests passed, 1 tests failed out of 1`), the passing one
`logs/test-4-green-again.log` (`100% tests passed, 1 tests passed out of 1`).

## Commands and exit codes (as logged)

| step | log | EXIT |
| --- | --- | --- |
| `cmake --build build --target RevisionsWorkflowTest -j4` (test before the fix) | `build-1.log` | 0 |
| `ctest -R RevisionsWorkflowTest --output-on-failure` — RED | `test-1-red.log` | **8** |
| `cmake --build build --target zene RevisionsWorkflowTest RevisionsDocsTest CommandFormTest MasteringChoicesGuiTest MasteringReleaseGuiTest PanelShortcutsTest PluginShortcutsTest TrackManagerCpuColumnCaptureTest VcaStripViewTest -j4` | `build-2.log` | 0 |
| `ctest -R '^(RevisionsWorkflowTest\|RevisionsDocsTest\|CommandFormTest\|MasteringChoicesGuiTest\|MasteringReleaseGuiTest\|PanelShortcutsTest\|PluginShortcutsTest\|TrackManagerCpuColumnCaptureTest\|VcaStripViewTest)$' --output-on-failure` | `test-2-green.log` | **0** (9/9) |
| `./RevisionsWorkflowTest theTimestampColumnShowsEachRevisionsWholeTime` with `QWEN_CAPTURE_DIR` set | `test-5-capture.log` | 0 |
| `cmake --build build --target WorkflowFeedbackTest -j4` + `ctest -R '^WorkflowFeedbackTest$'` | `build-3.log`, `test-6-workflow.log` | 0, 0 |
| `cmake --build build --target ShortcutsPageTest -j4` + `ctest -R '^ShortcutsPageTest$'` | `build-4.log`, `test-7-shortcuts.log` | 0, 0 |
| `FEATURE_CHECK_LOG_DIR=... python3 .../feature_check.py <wt>` | `gates-1.log` | 0 (`RESULT: PASS`) |
| `python3 .../submit_check.py <wt> <unit>` | `submit-2.log` | 0 |

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-browse-project-revisions-in-the--3121c182d6f2.r1/logs`.

The gates table (`gates-1.log`), copied as printed:

```
feature-check kads-gui-1203-session-browse-project-revisions-in-the--3121c182d6f2 (base 8e48d6bd3, 3 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## GUI capture

`captures/revisions-timestamps.png` (sha256 `96547e32e261b71f71a4eda22e5f55373d56ebf445f1bfd7fba192cc9a2ba8f6`),
produced by the product's own `window.screenshot` in `window: "active"` form from the test run
(`test-5-capture.log`: `captured window.screenshot window=active -> .../revisions-timestamps.png`). It shows the
Revisions dialog the test opened from `Project tools > Revisions...`, two entries (`backup`, `live`) with the whole
UTC times `2026-12-03T22:04:17Z` readable in the Timestamp column, the sort indicator on that column, and the
`Restore` / `Compare With Now` / `Refresh` / `Close` buttons. I opened the PNG and read the times in it before
naming it here.

## Test matrix

| path | what covers it | result |
| --- | --- | --- |
| normal: two saves, open Revisions, read the Timestamp column | `theTimestampColumnShowsEachRevisionsWholeTime` | PASS (`test-2-green.log`) |
| reconfiguration: `refresh()` re-reads and redraws; `sortRows()` redraws by another path | same slot, both steps | PASS |
| failure (the bug): default 100 px column elides the ISO time | same slot, patch reversed (`test-3-red-closed.log`) | FAIL, exit 8 |
| empty timestamp (an entry with no readable time) | the slot tolerates an empty cell (it always fits) and still requires the row's cell to equal the reply; no fixture invents one, so no case is claimed for it | tolerated by design |
| exhaustion | the fix adds no bound or cap; column width follows the cells whatever their count, and the revision set's own bound (`Bounds::MaxEntries`) is untouched | no new limit |
| other callers of the shared list: ShortcutsPage, WorkflowRunReport, every CommandListDialog list | `ShortcutsPageTest`, `WorkflowFeedbackTest`, `CommandFormTest`, `VcaStripViewTest`, `MasteringChoicesGuiTest`, `MasteringReleaseGuiTest`, `PanelShortcutsTest`, `PluginShortcutsTest`, `TrackManagerCpuColumnCaptureTest` | PASS, exit 0 each |
| audio thread | `ListTable` is widget code; the diff touches no process, render, play-handle or mixer file | not on the audio path |
| platforms | `QTableView::resizeColumnsToContents()` and `QHeaderView` are Qt 5 and Qt 6 API, no guard needed; the test runs under `QT_QPA_PLATFORM=offscreen` | PASS |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `ctest -R RevisionsWorkflowTest` → EXIT 8 (`test-3-red-closed.log`, `FAIL! ...
  theTimestampColumnShowsEachRevisionsWholeTime()`), restored: EXIT 0 (`test-4-green-again.log`). The same pair
  exists as the first RED/GREEN cycle: `test-1-red.log` EXIT 8, `test-2-green.log` EXIT 0. The commands are in
  `proof-4b-transcript.log` with every intermediate `EXIT`.
- **The test is deterministic.** It injects nothing from the clock: it compares each cell with the row's own
  `timestamp` field in the `revisions.list` reply the dialog just read, and measures elision with the widget's
  font metrics at the column width. No sleep, no wait, no fixed date, no wall-clock comparison — the assertion is
  "the cell shows the reply's time, drawn in full", which holds whatever the current time is. The list is sized
  synchronously inside `setRows()`, so no layout pass or timer is needed for the widths read after it.
- **The fix is at the cause and complete.** `ListTable` has three users. `CommandListDialog` (every list; its
  `fill()` at `CommandListDialog.cpp:255` is the path that clipped the times), `ShortcutsPage`
  (`ShortcutsPage.cpp:148`) and `WorkflowRunReport` (`WorkflowRunReport.cpp:111`) — the latter two already called
  `resizeColumnsToContents()` themselves, so they are unchanged in behaviour and their tests pass
  (`test-7-shortcuts.log`, `test-6-workflow.log`). Both ways into `redraw()` are covered: `setRows()` (the fill) and
  `sortRows()` (a header click), and the test exercises both. The value that flows in is unchanged
  (`RevisionTimeline.cpp:370` emits the ISO time; the cell text is that string), and no column title, spec, command
  or reply field changed.
- **No collateral damage.** The diff is two product hunks: one call in `ListTable::redraw()` and a comment in the
  header. No project file, save format, settings, command, reply or undo step changes, so old projects and saved
  data load exactly as before (`RevisionsDocsTest` still holds the list against the manual, the live sources and
  the row actions; it passes). The fix adds no limit or cap, so nothing can reject a caller that exceeds one — a
  very wide cell scrolls horizontally instead of being clipped. No control command was added, so the
  ControlCommandsSnapshot canary is untouched (`gates-1.log`, and `submit_check` reports no command-file change).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED and the defect reproduced at
  HEAD from HEAD's own product code (`test-1-red.log`).

## Other findings

- `src/gui/ListTable.cpp:84`'s `setStretchLastSection(true)` pattern appears in other tables that set no resize
  mode (`src/gui/ChordProgressionPanel.cpp:137`, `src/gui/ItemListPanel.cpp:265`, `src/gui/TempoMapPanel.cpp:206`,
  `src/gui/LivecodePanel.cpp:152`, `src/gui/ModulatorPanel.cpp:169`, `src/gui/shell/CpuDiagnosticsDialog.cpp:56`).
  Each may clip a cell in its own first columns the same way; they are outside this finding and untouched.
- Unrelated warning printed by the product during every run of this test:
  `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative sizes (0,-32)` — pre-existing, not from this
  change.

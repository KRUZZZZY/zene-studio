FIXED

# cluster gui-1129-session-view-crash-reports-from-the-help — Crash Reports offered a status line, not the list

## Verdict: REAL

The finding is that Help ▸ Crash Reports answered a user who asked to *read the reports* with
a status line and nothing else. On this branch that was true:

- `src/gui/CrashReportMenu.cpp:122-130` at the branch's base (`34b5e30a2`, before the fix) built the
  submenu with exactly five items: `Report Crashes`, a disabled status line, `Show Report Folder`,
  `Stop Offering the Report`, `Delete the Report...`. Nothing opened a list.
- The status line only ever printed a COUNT: `crashReportStatusText`
  (`src/gui/CrashReportMenu.cpp:150-167`) formats `report_count` and `pending`. So with one
  report on disk the user saw "Armed, one report not yet offered" and **could not see which
  file it was, how big it was, or when it was written**, although `crash.list_reports` returns
  exactly that (`src/core/ControlCommandsCrash.cpp:226-243`: `reports` is an array of
  `{path, exists, bytes, modified_unix}`; `fileJson` at `:167-186`).
- The module's own contract claims the submenu IS the answer to "there is no way to see ... a
  report from the interface" (`include/CrashReportMenu.h:42-50`). It answered with a count. The
  finding's expected use — "Choose Help > Crash Reports and read the list (may be empty)" — is
  therefore met by the documented intent of the surface and not by its behaviour, which is why
  this is a defect and not a false positive. `docs/KNOWN-LIMITATIONS.md:1495-1504` now records
  the list as part of the same bullet.

Not covered by the brief's "By design" list: nothing there concerns the crash-report surface.

## Fix (smallest change at the cause)

- `src/gui/CrashReportMenu.cpp:210` — the submenu gains ONE entry, `Show Reports...`, placed in
  the action group after the status line (the status line stays `actions().at(1)`).
- `src/gui/CrashReportMenu.cpp:219-220` — it declares `crash.list_reports` in `data()` (the
  command it reads, SPEC A15) and carries a tooltip.
- `src/gui/CrashReportMenu.cpp:234-241` — triggering it opens `createCrashReportList(...)`
  non-modally, parented to the **menu's own window** (`menu->parentWidget()`), with
  `WA_DeleteOnClose` and `WA_QuitOnClose` off. Parenting to the window rather than to the popup
  is deliberate: a popup closes on the very click that opened it, and must not take the report
  it shows with it.
- `src/gui/CrashReportMenu.cpp:169-202` + `include/CrashReportMenu.h:50-58` — the dialog: an
  intro line, a three-column table (`Report`, `Size`, `Last written`), an empty-state label and
  a Close button box. Declaration and definition land in the same change.
- `src/gui/CrashReportMenu.cpp:123-144` — `fillReportList()` fills one row per entry of the
  reply's `reports` array: the file NAME (tooltip = full path), `QLocale::formattedDataSize` of
  `bytes`, and `modified_unix` in the reader's short date format. With no entry the table is
  hidden and the label says "No crash report is saved. The reporter writes one file when the
  program crashes while Report Crashes is armed." A failed read says so with the command's own
  message instead.

No control command was added or changed: the dialog reads the command that already existed, so
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched and
`ControlCommandsSnapshot` still passes (below). Nothing is uploaded, acknowledged or deleted
from the list; `Delete the Report...` remains the only writer.

## Regression test

`tests/src/gui/CrashReportMenuTest.cpp` (the existing file for this area):

- `theSubmenuOpensTheReportList()` (`:229-247`) — the finding's own path: the submenu must carry
  `Show Reports...`, it must be enabled, its `data()` must be `crash.list_reports`, and
  triggering it must produce a visible dialog titled "Crash Reports" with the table and the
  empty-state label.
- `theReportListShowsTheReportItHolds()` (`:249-292`) — opens the list the way a user does
  (`openReportList`, `:85-92`: build the menu, trigger the entry, take the dialog from the host
  widget). First with nothing saved: 0 rows, table hidden, the label says "No crash report".
  Then it writes a report where the reporter would write one (`writeReportFile`, `:120-132`),
  at an **injected** mtime (`kReportWrittenAt`, 2021-03-03T21:06:07Z), and requires one row that
  names that file, that size and that time (`checkReportRow`, `:105-117`), plus a hard-coded
  comparison of the time cell against the injected instant, so a dialog that shows "now"
  instead of the report's own time cannot pass.

Determinism: no sleep, no timer, no thread. The report state is made by writing a file in the
paths `crash.list_reports` itself names; the timestamp is injected with
`QFile::setFileTime`; the dialog is driven synchronously by `QAction::trigger()` and inspected
directly. Qt buffers the write, so the order in `writeReportFile` is load-bearing (flush, then
setFileTime — a flush afterwards re-stamps the mtime to now); the helper asserts the mtime it
set, so a platform where the injection silently failed fails loudly instead of passing.

On a build with no reporter (Windows is a documented no-op, `include/CrashReporter.h`) the
command names no `report_path`, so only the empty half can run there; the test branches on that
honestly rather than skipping — it makes no claim it cannot measure on such a build.

## Commands and exit codes (all from this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-view-crash-reports-from-the-help-34b5e30a245f.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Baseline build (before any edit) | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-1-baseline.log |
| Baseline test (before any edit) | `ctest -R '^CrashReportMenuTest$' --output-on-failure` (from `build/tests`) | 0 | test-1-baseline.log, 1/1 Passed |
| RED build (test added, no fix) | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-2-red.log |
| RED test | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-2-red.log: `theSubmenuOpensTheReportList` — "Help > Crash Reports has no entry that opens the report list"; `theReportListShowsTheReportItHolds` — "the entry did not open a report-list dialog" |
| GREEN build (fix) | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-3-green.log |
| GREEN test (first run) | `ctest -R '^CrashReportMenuTest$'` | 8 | test-3-green.log: the injected time did not stick — actual `29/11/2026 06:56`, expected `03/03/2021 21:06`. Cause found with a standalone Qt probe (see below), test ordering fixed. |
| GREEN build | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-4-green.log |
| GREEN test (still red) | `ctest -R '^CrashReportMenuTest$'` | 8 | test-4-green.log: `QFileInfo(reportPath).lastModified()` = 1795935396 (now), expected 1614805567 — `setFileTime` was being undone by the flush that followed it |
| Probe that isolated it | `g++ -std=c++17 -fPIC t.cpp -o t $(pkg-config --cflags --libs Qt6Core); ./t` in `…r1/tmp/sft` | 0 | output: `setFileTime=1`, `while open: 1614805567`, `after flush: 1795935400` — a flush AFTER setFileTime re-stamps mtime |
| GREEN build (flush moved before setFileTime) | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-5-green.log |
| GREEN test | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-5-green.log, 1/1 Passed |
| Family build | `cmake --build build --target CrashReporterArmTest CrashReporterTest RecordingCrashLossTest ControlCrashAcknowledgeTest -j4` | 0 | build-6-family.log |
| Family test | `ctest -R 'Crash' --output-on-failure` | 8 | test-6-family.log: `CrashReporterFramesTest` "Not Run" — its executable had never been built in this tree (not a code failure) |
| Build the missing one | `cmake --build build --target CrashReporterFramesTest -j4` | 0 | build-7-frames.log |
| Family test | `ctest -R 'Crash' --output-on-failure` | **0** | test-7-family.log, 8/8 Passed |
| 4b capture | `git diff -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > …/logs/fix.patch` | 0 | fix.patch, 187 lines |
| 4b reverse | `git apply -R …/logs/fix.patch` | 0 | working tree back to the pre-fix product code (test kept) |
| 4b RED build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-8-red-4b.log |
| 4b RED test | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-8-red-4b.log: the same two failures as the first RED run |
| 4b restore | `git apply …/logs/fix.patch` | 0 | |
| 4b GREEN build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-9-green-4b.log |
| 4b GREEN test | `ctest -R 'Crash' --output-on-failure` | **0** | test-9-green-4b.log, 8/8 Passed |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 …r1/tmp/gui-harness-driver.py build/zene …/logs/gui` | **0** | gui-harness-1.log |
| Collateral build | `cmake --build build --target MenuRefusalNoticeTest HelpAccessTest AccessibilityWalkTest -j4` | 0 | build-10-collateral.log |
| Collateral tests | `ctest -R '^(MenuRefusalNoticeTest\|HelpAccessTest\|AccessibilityWalkTest\|ControlCommandsSnapshot)$' --output-on-failure` | **0** | test-10-collateral.log, 4/4 Passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gate-1.log — all eight rows PASS |

### GUI harness (the changed entry point, driven on the real binary)

`gui-harness-1.log`: `control.surface_report` walks the live main window and reports
398 actions; the new one comes back as

```
{"command": "crash.list_reports", "container_class": "QMenu",
 "container_path": "Help/Crash Reports", "declared_unknown": false,
 "surface": "menu", "text": "Show Reports..."}
```

so the Help menu on the real binary carries the entry and it declares the read. The same run
took `window.screenshot` of the window: `logs/gui/help-crash-reports-main.png`, 1600x1000,
131208 bytes, sha256 `20fe2205e77066f6e0e8c4345acfb477ed3f06c7a63883bba021743566f8f298`.

Stated plainly: the socket has no command that opens a menu or triggers a menu action (there is
no `menu.*`, `input.*` or action-invoke command in the registry; `control.surface_report` is the
only menu reflection, and adding a command is forbidden for a bug fix because it moves the
`ControlCommandsSnapshot` canary), so the *dialog* itself is driven by the Qt regression test
above (`QAction::trigger()` → dialog → row/empty-state assertions) and the socket evidence is
the live surface report plus the rendered window.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted by `git diff -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > fix.patch` +
  `git apply -R fix.patch` (both EXIT 0), rebuilt with `cmake --build build --target zene
  CrashReportMenuTest -j4` (EXIT 0) and ran `ctest -R '^CrashReportMenuTest$'` → **EXIT 8**
  (test-8-red-4b.log: both new cases fail, the menu has no entry and no dialog opens). Restored
  with `git apply fix.patch` (EXIT 0), rebuilt (EXIT 0), reran → **EXIT 0** (test-9-green-4b.log;
  the whole Crash family 8/8). The first, independent RED run before the fix is test-2-red.log,
  also EXIT 8.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No timer, no
  `QTest::qWait`, no thread, no `processEvents`. The seam is the submenu's own `QAction`
  (`trigger()`) and the state is injected data: a report file written at the path
  `crash.list_reports` names, with its mtime set to the constant `kReportWrittenAt` and asserted
  right after (`writeReportFile`). The row is compared against the reply's own `bytes` and
  `modified_unix`, plus the hard-coded instant, so neither "now" nor a hard-coded row can pass.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause was the
  missing list on the submenu, so the list is built from the reply the submenu already reads.
  `addCrashReportMenu` has exactly one caller (`src/gui/MainWindow.cpp:550`, the Help menu) and
  got the new item; `showState` and `crashReportStatusText` are untouched, so the status line,
  the folder, acknowledge and delete paths behave exactly as before. Siblings checked:
  `crash.list_reports`'s other GUI consumer (`showState`, `:85-100`) reads only `armed`,
  `report_count`, `pending`, `report_directory`; the new `fillReportList` reads `reports` and
  `errorMessage`, and the `crashReportStatusText` wording fix from cluster new-p11-69 is intact
  (`theLineNamesTheState` still passes). No other place formats a report count. The dialog is
  the only new entry point and the header declaration ships with its definition.
- **No collateral damage.** Nothing in the project/save format, no limit or check, no
  validation: the change only adds a read-only window over an existing read command. Proof:
  the Crash family 8/8 (test-9-green-4b.log), the Help/menu/accessibility neighbours 3/3 plus
  `ControlCommandsSnapshot` (test-10-collateral.log), and the gates (gate-1.log). The submenu's
  item order was preserved where anything depended on it — the existing test asserts the status
  line at `actions().at(1)` and still passes.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, and the
  pre-fix code is quoted above (`src/gui/CrashReportMenu.cpp:206-215` at base `34b5e30a2`).
- **Realtime, undo, commands.** The whole change is GUI-thread menu/dialog code: nothing was
  added to any process, render, play-handle or mixer path (no file under `src/core/`, no
  `AudioEngine`, no `NotePlayHandle`). Undo: no state, no command, no journal entry — a read-only
  dialog is not undoable state, and the menu's existing actions keep their own behaviour. No
  control command was added or changed; `ControlCommandsSnapshot` passes.
- **Supported platforms.** No Qt-6-only API: the dialog uses `QDialog`, `QVBoxLayout`,
  `QTableWidget`, `QDialogButtonBox`, `QLocale::formattedDataSize` (Qt 5.10+) and
  `QLocale::toString(QDateTime, QLocale::ShortFormat)`; JSON numbers are read with
  `QJsonValue::toDouble` (not the Qt-6-only `toInteger`), and `QJsonArray::size()` is cast to
  `int` so Qt 5's `int` and Qt 6's `qsizetype` both compile. No `<windows.h>` macro names, no
  `std::filesystem`, no POSIX-only path in the test (the report path comes from the command).

## Other findings

- The build tree had several Crash-family test executables unbuilt (`CrashReporterFramesTest`
  reported "Not Run" by ctest). That is build-tree state, not a repository defect; after
  building it the family is 8/8.
- `control.surface_report` reports `unregistered_count=6` actions in the live window. Those are
  pre-existing (the baseline in `tests/agent-surface-baseline.txt` grandfathers them) and
  untouched by this change; the new item declares `crash.list_reports` and is not one of them.
- The crash reporter writes exactly one report file (`src/core/ControlCommandsCrash.cpp:226-227`),
  so the list shows at most one row today. The dialog iterates the reply's array rather than
  assuming one, so a reporter that holds several would show them all without further change; the
  test can only exercise 0 and 1 because that is all the reporter can produce.

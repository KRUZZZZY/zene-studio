FIXED

# cluster gui-1129-session-view-crash-reports-from-the-help — Crash Reports offered a status line, not the list

## Verdict: REAL

Help ▸ Crash Reports answered a user who asked to *read the reports* with a status line and nothing
else. On this branch that was true:

- `src/gui/CrashReportMenu.cpp:122-130` at the branch's base (`34b5e30a2`) built the submenu with
  exactly five items: `Report Crashes`, a disabled status line, `Show Report Folder`, `Stop Offering
  the Report`, `Delete the Report...`. Nothing opened a list.
- The status line only ever printed a COUNT (`crashReportStatusText`, now
  `src/gui/CrashReportMenu.cpp:150-167`), so with one report on disk a user saw "Armed, one report
  not yet offered" and could not see which file it was, how big it was or when it was written —
  although `crash.list_reports` returns exactly that (`src/core/ControlCommandsCrash.cpp:226-243`;
  `fileJson` at `:167-186`).
- The module's own contract claims the submenu IS the answer to "there is no way to see ... a report
  from the interface" (`include/CrashReportMenu.h:42-50`). It answered with a count, so the
  finding's expected use — "Choose Help > Crash Reports and read the list (may be empty)" — was met
  in intent and not in behaviour. Not one of the brief's "By design" items.

## Fix (at the cause)

- `src/gui/CrashReportMenu.cpp:213` — the submenu gains ONE entry, `Show Reports...`, in the action
  group after the status line (the status line stays `actions().at(1)`).
- `src/gui/CrashReportMenu.cpp:222-223` — it declares `crash.list_reports` in `data()` (the command
  it reads, SPEC A15) and carries a tooltip.
- `src/gui/CrashReportMenu.cpp:237-244` — triggering it opens `createCrashReportList(...)`
  non-modally, parented to the menu's **own window**, with `WA_DeleteOnClose` and `WA_QuitOnClose`
  off: a popup closes on the very click that opened it and must not take the report with it.
- `src/gui/CrashReportMenu.cpp:169-205` + `include/CrashReportMenu.h:53-58` — the dialog: intro, a
  three-column table (`Report`, `Size`, `Last written`), an empty-state label, a Close button box.
  Columns 1 and 2 are `ResizeToContents` (`:190-191`) because the size and the date are what the
  user came to read and neither may elide.
- `src/gui/CrashReportMenu.cpp:123-143` — `fillReportList()`: one row per entry of the reply's
  `reports` array (file name, tooltip = full path, `QLocale::formattedDataSize(bytes)`,
  `modified_unix` in the reader's short date format); with no entry the table is hidden and the
  label says "No crash report is saved. ..."; a failed read shows the command's own message.

No control command was added or changed (the dialog reads the command that already existed), so
`commands_snapshot.json` is untouched and `ControlCommandsSnapshot` passes. Nothing is uploaded,
acknowledged or deleted from the list; `Delete the Report...` remains the only writer.

## GUI evidence: the interaction and the list, as rendered

Round 2 answers the reviewer's point ("the screenshot shows only the main window"): the three images
below are renders of the very widgets the regression test drives, taken in the same run — the
submenu a user opens, then the dialog it leads to, empty and with the report in it.

| Image | What it shows | sha256 |
|---|---|---|
| `logs/gui-test/1-crash-reports-submenu.png` | the Crash Reports submenu popped up: `Report Crashes`, the disabled line "Not armed, no report", then **Show Reports...**, Show Report Folder, Stop Offering the Report, Delete the Report... | `bff7104fe3c8c07e957da344af9e517f0769ded59dbb61502552a67b71f1ef59` |
| `logs/gui-test/2-crash-report-list-empty.png` | after triggering **Show Reports...** with nothing saved: the dialog "Crash Reports" with "No crash report is saved. The reporter writes one file when the program crashes while Report Crashes is armed." and Close | `99b8fe3f1e430384f382037a5c3b9609bc3dc7dfe74890e4d0e2ba1fa5589651` |
| `logs/gui-test/3-crash-report-list-one-report.png` | the same dialog with a planted report: row `zene-crash-report.txt` · `25 bytes` · `03/03/2021 21:06` (the injected timestamp) | `60adad692885ea1340d14d6adb08d4adaebd27c1f52bede52dfa80a9684ccd86` |

How they are produced: the test writes them through one seam,
`saveShot()` (`tests/src/gui/CrashReportMenuTest.cpp:138-146`), which does nothing unless
`ZENE_UITEST_SHOTS` names a directory — so an ordinary run is unaffected and the verdicts stay the
assertions'. Called from `theSubmenuOpensTheReportList()` (`:245`, the submenu at `:257`) and
`theReportListShowsTheReportItHolds()` (`:269`, the empty list at `:286`, the filled one at `:307`),
in the order a user meets them. I opened all three files in this session and confirmed their content
against the table above.

The socket cannot open a menu, so the dialog cannot be reached from `window.screenshot`: the registry
has no command that opens a menu or triggers an action (`"id": "menu.` / `"input.` / `"action.` and
`control.invoke` return no rows in `commands_snapshot.json`), and adding one is forbidden for a bug
fix because it moves the `ControlCommandsSnapshot` canary. The socket side is therefore the live
surface reflection, and the same run still renders the window through `window.screenshot`:

- `logs/gui-harness-1.log`, **EXIT 0**: `control.surface_report` walks the live main window (398
  actions) and returns
  `{"text": "Show Reports...", "container_path": "Help/Crash Reports", "command": "crash.list_reports", "surface": "menu", "declared_unknown": false}`;
  `window.screenshot` then wrote `logs/gui/help-crash-reports-main.png` (1600x1000, sha256
  `20fe2205e77066f6e0e8c4345acfb477ed3f06c7a63883bba021743566f8f298`). That image is the window, not
  the dialog, and is not offered as proof of the list.

## Regression test

`tests/src/gui/CrashReportMenuTest.cpp` (the existing file for this area):

- `theSubmenuOpensTheReportList()` (`:245-266`) — the finding's own path: the submenu must carry
  `Show Reports...`, it must be enabled, its `data()` must be `crash.list_reports`, and triggering it
  must produce a visible dialog titled "Crash Reports" with the table and the empty-state label.
- `theReportListShowsTheReportItHolds()` (`:269-311`) — opens the list the way a user does
  (`openReportList`, `:86-93`: build the menu, trigger the entry, take the dialog from the host
  widget). First with nothing saved: 0 rows, table hidden, the label says "No crash report". Then it
  writes a report where the reporter would write one (`writeReportFile`, `:121-133`), at an
  **injected** mtime (`kReportWrittenAt`, 2021-03-03T21:06:07Z), and requires one row naming that
  file, its size and its time (`checkReportRow`, `:106-118`), plus a hard-coded comparison of the
  time cell against the injected instant so a dialog showing "now" cannot pass.

Determinism: no sleep, no timer, no thread, no `processEvents`. The state is a file written at the
path `crash.list_reports` itself names, with its mtime injected (`QFile::setFileTime`, asserted in the
helper) and the dialog driven synchronously by `QAction::trigger()`. Qt buffers the write, so the
order in `writeReportFile` is load-bearing: flush first, then `setFileTime` — a flush afterwards
re-stamps the mtime to now, which is exactly what an earlier run in round 1 showed.

On a build with no reporter (Windows is a documented no-op, `include/CrashReporter.h`) the command
names no `report_path`, so only the empty half runs there; the test branches on that rather than
skipping, and makes no claim it cannot measure.

## Commands and exit codes (round 2, this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-view-crash-reports-from-the-help-34b5e30a245f.r2/logs`)

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Build the test with the capture seam | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-1.log |
| Test + capture (seam on) | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-1-shots.log; three PNGs written |
| Header columns readable | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-2.log |
| Test + capture again | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-2-shots.log; the date is no longer elided |
| 4b capture | `git diff 34b5e30a24 -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > <logs>/fix.patch` | 0 | fix.patch, 190 lines (whole product change) |
| 4b reverse | `git apply -R <logs>/fix.patch` | 0 | `git status` then shows the header and the cpp reverted |
| 4b RED build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-5-red-4b.log |
| 4b RED test | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-5-red-4b.log: `theSubmenuOpensTheReportList` — "Help > Crash Reports has no entry that opens the report list"; `theReportListShowsTheReportItHolds` — "the entry did not open a report-list dialog" |
| 4b restore | `git apply <logs>/fix.patch` | 0 | |
| 4b GREEN build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-6-green-4b.log |
| 4b GREEN test (whole Crash family, capture on) | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R 'Crash' --output-on-failure` | **0** | test-6-green-4b.log, 8/8 Passed; the three PNGs regenerated from the final sources |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 <r2>/tmp/gui-harness-driver.py build/zene <logs>/gui` | **0** | gui-harness-1.log (surface entry + socket screenshot) |
| Seam inert in an ordinary run | `env -u ZENE_UITEST_SHOTS ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-7-plain.log, 1/1 Passed: with no directory named, `saveShot` writes nothing |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gate-1.log — all eight rows PASS |

### What went wrong in round 1, and why this run's 4b is different

Round 1's `fix.patch` was `git diff -- <product files>` with no revision, so it held only what was
then *uncommitted*. Round 1 committed the fix, so at the start of this round that command yields only
the new column-sizing hunk: reversing it leaves the whole fix in `HEAD`. A first attempt this round
did exactly that and the "red" run passed (`EXIT 0`) — a false green that proves nothing. The patch
above is therefore taken against the branch's base (`34b5e30a24`), so reversing it removes the entry
point and the dialog entirely; the RED run then fails at `entry != nullptr`, and the restored tree
passes.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git diff 34b5e30a24 -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > …/fix.patch`
  (EXIT 0, 190 lines) + `git apply -R …/fix.patch` (EXIT 0) + rebuild (EXIT 0) + `ctest -R
  '^CrashReportMenuTest$'` → **EXIT 8**, both new cases failing with the finding's own symptom
  (test-5-red-4b.log). Restored with `git apply …/fix.patch` (EXIT 0), rebuilt (EXIT 0), then
  `ctest -R 'Crash'` → **EXIT 0**, 8/8 (test-6-green-4b.log). Round 1's independent RED, before the
  fix existed at all, is also EXIT 8.
- **The test is deterministic.** No timer, sleep, thread or event loop. Seams and injected values:
  the submenu's own `QAction::trigger()`; a report file written at the path `crash.list_reports`
  names; its mtime injected with `QFile::setFileTime` and asserted immediately; the row compared
  against the reply's own `bytes`/`modified_unix` *and* against the injected instant. The capture
  seam (`saveShot`) is gated on `ZENE_UITEST_SHOTS` and cannot change a verdict.
- **The fix is at the cause and complete.** The cause was the missing list, and the list is built
  from the reply the submenu already reads. `addCrashReportMenu` has one caller
  (`src/gui/MainWindow.cpp:550`) and got the entry; `showState` (`:85-100`) and
  `crashReportStatusText` (`:150-167`) are untouched, so arm/folder/acknowledge/delete behave
  exactly as before; the status line is still `actions().at(1)` (the existing case asserts it). No
  other code formats a report count; the round-1 plural-wording fix is intact. Declaration and
  definition of `createCrashReportList` ship together and every target that includes the header was
  rebuilt (`zene`, `CrashReportMenuTest`).
- **No collateral damage.** No project/save format, limit, check or validation is touched; the
  change adds a read-only window over an existing read command. Evidence: Crash family 8/8
  (test-6-green-4b.log), the Help/menu/accessibility neighbours plus `ControlCommandsSnapshot` 4/4
  (round 1, `test-10-collateral.log`; unchanged files since), and the gates (gate-1.log).
- **The GUI proof shows the interaction and its result.** Three renders of the real widgets, opened
  and inspected this session: the submenu with `Show Reports...` (`bff7104f…`), the empty list
  (`99b8fe3f…`) and the list with the report, its size and its injected time (`60adad69…`). The
  socket's `window.screenshot` shows the main window only because no command can open a menu or
  trigger an action (`menu.`/`input.`/`action.`/`control.invoke` do not exist in
  `commands_snapshot.json`) and adding one is forbidden here.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED and the pre-fix
  builder is quoted above (`src/gui/CrashReportMenu.cpp:122-130` at base `34b5e30a2`).
- **Realtime, undo, commands.** GUI-thread menu/dialog code only: nothing was added to any process,
  render, play-handle or mixer path (no file under `src/core/`, no `AudioEngine`, no
  `NotePlayHandle`). Undo: no state, no command, no journal entry — a read-only dialog is not
  undoable state, and the menu's existing actions keep theirs. No control command added or changed;
  `ControlCommandsSnapshot` passes.
- **Supported platforms.** No Qt-6-only API: `QDialog`, `QVBoxLayout`, `QTableWidget`,
  `QDialogButtonBox`, `QHeaderView::ResizeToContents`, `QLocale::formattedDataSize` (Qt 5.10+),
  `QLocale::toString(QDateTime, QLocale::ShortFormat)`, `qEnvironmentVariable` (Qt 5.10+), and JSON
  numbers read with `QJsonValue::toDouble` (not Qt-6-only `toInteger`); `QJsonArray::size()` is cast
  to `int` so Qt 5's `int` and Qt 6's `qsizetype` both compile. No `<windows.h>` names, no
  `std::filesystem`, no POSIX-only path in the test.

## Other findings

- **The 4b patch scope is a trap on a branch that already carries the fix** (above): `git diff --`
  without a revision yields only the uncommitted remainder and turns the RED step into a false
  green. Worth fixing in the brief's wording.
- The worktree had no `Testing/` directory when this round started (`git status --porcelain` was
  empty); it was a ctest artifact of the review session and is gone.
- `control.surface_report` reports `unregistered_count=6` on the live window — pre-existing entries
  grandfathered in `tests/agent-surface-baseline.txt`, untouched here; the new item declares
  `crash.list_reports` and is not one of them.
- The crash reporter writes exactly one report file (`src/core/ControlCommandsCrash.cpp:226-227`), so
  the list shows at most one row today. The dialog iterates the reply's array, so a reporter holding
  several would show them all; the test can only exercise 0 and 1 because that is all the reporter
  can produce.

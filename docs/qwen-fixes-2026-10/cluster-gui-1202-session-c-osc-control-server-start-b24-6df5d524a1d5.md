FIXED

# Cluster gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5: OSC State keeps its answer

Worktree `kads-gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5`, branch
`bugs/qwen-gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5`, base `4a2f1a27c`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5.r1/logs/`.
Evidence the finding rests on: `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-59/chunk-10`
(`final.md` line 22-23, `shot-60.png`/`shot-61.png`).

## Verdict: REAL

Customise > OSC Control Server > State is a read whose whole point is its answer, and that answer had no surface
that outlives the notice:

1. `src/gui/shell/ShellCommandMenusCustomise.cpp:97` (before this change, line 63) is
   `add(osc, "State", "osc.get_state", {}, false, {}, true)` - run at once, `showResult = true`.
2. `menuparts::add` (`src/gui/shell/ShellMenuParts.cpp:41-48`) builds the `CommandCall`, `addCommandAction` runs it
   through `runCommand` (`src/gui/CommandRun.cpp:139-150`), and `announce` floats the reply as a `TextFloat`
   (`src/gui/CommandRun.cpp:114-127`), 8000 ms for a success.
3. `TextFloat::displayMessage` sets `WA_DeleteOnClose` and closes the notice on its timer
   (`src/gui/widgets/TextFloat.cpp:164-168`), so eight seconds after the click the reply - and the window - are gone.
4. The sweep measured exactly that state: `shot-60.png` is the submenu open (`Start... / State / Stop`), `shot-61.png`
   is the same screen immediately after clicking State, with the menu closed and no output left anywhere:
   "The submenu closed to the main workspace with no visible state output or result window in the subsequent
   screenshots" (`chunk-10/final.md:23`).

The same defect on the same code path was accepted as real in this train for Help > Accessibility Check
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-menu-help-accessibility-check-b2-34b5e30a245f.md:1-20`, "the entry's
only surface was the notice, so once the notice closed there was nothing to read"), and its fix introduced the report
window this change reuses. Measured RED below: with the product change reverted the new slot finds no report at all
(`test-2-red.log`, `test-6-red.log`).

## The fix, at the cause

A State query now leaves its answer in a window that stays until it is closed, and keeps the notice it always had:

- `src/gui/shell/ShellCommandMenusCustomise.cpp:56-70` - `stateReport(menu, label, id, title)`: it runs the command
  through `runCommand` with the same `CommandCall` shape `add()` used (`ask = false`, `showResult = true`, so the
  notice is unchanged), and on success shows the same reply
  (`resultSummary(result.result, 60)`) in the report window, titled for the query.
- `include/AccessibilityReportWindow.h:58-65` and `src/gui/AccessibilityReportWindow.cpp:77-98` -
  `showAccessibilityReport` gained a report name (default `"accessibilityReport"`, so the audit's own window and its
  callers are untouched) and reuses one window per name. The State entries pass `"commandReport"`, so asking a State
  entry never replaces the audit's report and two State entries do not stack windows.
- Call sites, `src/gui/shell/ShellCommandMenusCustomise.cpp`: `:97` `osc.get_state` (the finding), and the two
  siblings of the same kind in the same menu - `:86` `surface.mcu_state`, `:91` `controller.script_state`.

| Entry | Before | After | Why |
| --- | --- | --- | --- |
| `osc.get_state` (State) | notice only | notice + report window | the finding: a read whose answer vanished after 8 s |
| `surface.mcu_state` (State) | notice only | notice + report window | same defect, same menu family: the surface's state is read back the same way |
| `controller.script_state` (Script State) | notice only | notice + report window | same defect: a script's state is read back the same way |
| `osc.stop`, `surface.mcu_disconnect`, `surface.mcu_connect`, `surface.mcu_ports`, `controller.script_start`, `controller.script_stop` | notice only | unchanged | a confirmation, not an answer to read: nothing to keep |
| Help > Accessibility Check (`src/gui/WorkspaceMenus.cpp:72-84`) | report window | unchanged | still passes the default name, so its report is the one it had |
| the agent/socket path (`osc.get_state` through `ControlRegistry::invoke`) | reply only | unchanged | `runCommand`'s and the registry's paths are not touched; an agent's call still opens no window |

Realtime: nothing here is audio-path code; the change is a menu-entry lambda on the UI thread and a `QJsonObject`
reply. Undo: `osc.get_state`, `surface.mcu_state` and `controller.script_state` stay `not_mutating`
(`src/core/ControlReversibilityTableOsc.cpp:51`, `src/core/ControlReversibilityTableCustomisation.cpp:141`), no project
write and no new command, so the ControlCommandsSnapshot canary and the undo history do not move.

## Regression test - `tests/src/gui/OscServerMenuTest.cpp` (the existing file for this area)

- `theStateReportKeepsTheRunningServerAndItsPort` (`:270`): the reviewer's point, and the answer a person came for.
  It drives the real `OSC Control Server > Start...` entry, sets the form's port to `0` (the kernel picks a free port,
  so nothing collides), clicks the form's `Run` button, reads the bound port back from `osc::OscServer::state()`,
  closes the form, triggers the real `State` entry, requires the notice to say `Running: yes`, then does what the
  notice's eight-second timer does - `close()` on the float plus the deferred delete `WA_DeleteOnClose` posts
  (`:295`) - and *after that close* requires the report window still visible with **`Running: yes` and
  `Port: <the bound port>`** in it. Only then does it capture (`:300`), so the screenshot is the state left once the
  notice is gone, not the notice. It renders to `gui-1202-running-report.png` when `ZENE_EVIDENCE_PNG` names a path,
  the evidence hook `GrooveMenuTest` uses.
- `theStoppedServerIsStillInTheReportAfterItsNoticeCloses` (`:306`): the stopped half of the same contract - with
  nothing listening, the report still says `Running: no` after the notice is closed.
- `theStateEntryReusesItsOneReport` (`:325`): the window is titled `OSC Control Server State` and a second State click
  updates that one window instead of stacking another (the rule `showAccessibilityReport` documents).
- The two existing slots still hold the notice contract: `theStateEntryReportsTheRunningServerOnItsPort` (gui-1129,
  `:230`) and `theStateEntryReportsAStoppedServer` (`:254`) pass in every run below.

Test matrix behind the assertions: normal path (Start on port 0 then State, asserted after the notice closes, with
the bound port), stopped path (`Running: no` kept in the report), failure path (`osc.start` refusing a bad
address/scope is untouched, covered by `ControlOscServerTest`), exhaustion (no cap: the reply is eleven fixed fields;
the window shows 60 lines where the notice showed 8), reconfiguration (the report is built from the reply in hand, so
`osc.start` replacing a running server makes the next State report the new port - `ControlOscServerTest` owns that
path), audio thread (not involved), platform (no Qt-6-only API; the default argument is a `QString`, and the window is
the same `QDialog` the audit already ships on Qt 5 and MSVC).

## Commands and exit codes - round 2 (this round: the running server, the notice closed)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5.r2/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| GREEN build (test with the running-server slot) | `cmake --build build --target OscServerMenuTest -j4` | 0 | `build-1-green.log` |
| GREEN | `cd build/tests && ctest -R '^OscServerMenuTest$' --output-on-failure` | 0 - `1/1 ... Passed` | `test-1-green.log` |
| evidence, captured after the notice is closed | `ZENE_EVIDENCE_PNG=<r2>/gui-1202-running-report.png QT_QPA_PLATFORM=offscreen ./OscServerMenuTest theStateReportKeepsTheRunningServerAndItsPort` (in `build/tests`) | 0 - `Totals: 3 passed, 0 failed`; PNG sha256 `e68d459ac13a55c2041dc5a0a35a2759c8c01cde25917657618fb390b4199e2a` | `test-2-evidence.log` |
| 4b, snapshot the committed product change (round 1's commit is HEAD, so the patch is its own diff) | `git diff HEAD~1 HEAD -- include/AccessibilityReportWindow.h src/gui/AccessibilityReportWindow.cpp src/gui/shell/ShellCommandMenusCustomise.cpp > <r2>/logs/fix.patch` | 0 - 139 patch lines | `git-4b.log` |
| 4b, revert it | `git apply -R <r2>/logs/fix.patch` | 0 | `git-4b.log` |
| 4b, rebuild the reverted tree | `cmake --build build --target zene OscServerMenuTest -j4` | 0 | `build-2-reverted.log` |
| 4b, RED | `cd build/tests && ctest -R '^OscServerMenuTest$' --output-on-failure` | 8 - `FAIL! ... theStateReportKeepsTheRunningServerAndItsPort() 'report != nullptr' returned FALSE. (the running server's State left no report to read)`; `Totals: 5 passed, 3 failed` | `test-3-red.log` |
| 4b, restore it | `git apply <r2>/logs/fix.patch` | 0 | `git-4b.log` |
| 4b, rebuild the fixed tree | `cmake --build build --target zene OscServerMenuTest -j4` | 0 | `build-3-reapplied.log` |
| 4b, GREEN again | `cd build/tests && ctest -R '^OscServerMenuTest$' --output-on-failure` | 0 - `1/1 ... Passed` | `test-4-green.log` |
| family build (every target that includes the changed header) | `cmake --build build --target zene OscServerMenuTest ControlOscServerTest GrooveMenuTest -j4` | 0 | `build-4-family.log` |
| family | `cd build/tests && ctest -R '^(OscServerMenuTest\|ControlOscServerTest\|GrooveMenuTest)$' --output-on-failure` | 0 - `100% tests passed out of 3` | `test-5-family.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - all 8 rows PASS (`complexity`/`file-length`: "no new item in your files") | `gates-1.log` |

Round 1's logs are in `...r1/logs/`; the numbers in the section that used to sit here described the stopped-server
slot, which round 2 replaced with the running-server one above.

## Self-check

- **The reviewer's point (test-proves-nothing): the persistent *running-server* report is now what is measured and
  captured.** `theStateReportKeepsTheRunningServerAndItsPort` (`tests/src/gui/OscServerMenuTest.cpp:270`) drives the
  real `Start...` form on port `0`, reads the bound port from `osc::OscServer::state()`, triggers the real `State`
  entry, and only *after* `closeNotices()` (`:295`) asserts the report window is still visible with `Running: yes` and
  `Port: <that port>`; the capture is taken at `:300`, after that close. The PNG is
  `gui-1202-running-report.png`, sha256 `e68d459ac13a55c2041dc5a0a35a2759c8c01cde25917657618fb390b4199e2a`
  (`test-2-evidence.log`), and it reads `Running: yes / Address: 127.0.0.1 / ... / Port: 49344 / ...` - a bound port,
  not the `Port: 0` the form was given. The stopped case is a separate slot (`:306`), not the proof of the running one.
- **The regression test FAILS with the product change reverted and PASSES with it.** Round 2, with the running-server
  slot: EXIT 8 without the product hunks (`test-3-red.log`, failing on
  `theStateReportKeepsTheRunningServerAndItsPort` and the two other report slots; the gui-1129 notice slot
  `theStateEntryReportsTheRunningServerOnItsPort` still passes there, so the server *was* running and only the report
  was missing), EXIT 0 with them (`test-4-green.log`, `test-5-family.log`). Round 1 measured the same cycle on the
  stopped slot (`...r1/logs/test-2-red.log`, `test-6-red.log`). Revert and restore are `git apply -R` / `git apply`
  with EXIT 0 each (`git-4b.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** The two places that could read a clock do not: the notice
  is closed by calling `TextFloat::close()`, the very slot `QTimer::singleShot(timeout, tf, SLOT(close()))`
  (`src/gui/widgets/TextFloat.cpp:167`) invokes, plus the deferred delete `WA_DeleteOnClose` posts
  (`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`); and the port is not a fixed number but the
  one `osc::OscServer::state()` reports after `Start` bound it, so two runs do not collide. No `QTest::qWait`, no
  `sleep`, no wall-clock read. The only wait is `QTRY_VERIFY_WITH_TIMEOUT` on the server's real bound/unbound
  transition, the same bounded, event-driven pattern this file already used (never a fixed sleep).
- **The fix is at the cause and complete; every caller and sibling checked.** The cause is that the State entry's
  answer had no surface but the notice, so the entry now shows the reply in the window gui-1129 introduced for the same
  defect. Callers of the changed function: `src/gui/WorkspaceMenus.cpp:81` (unchanged, default report name - its
  `GrooveMenuTest` slots pass in `test-5-family.log`) and the new `stateReport` at
  `src/gui/shell/ShellCommandMenusCustomise.cpp:68`. Siblings: the other two State reads in the same menu use the same
  helper (`:86`, `:91`); the submenu's confirmation entries are deliberately unchanged (table above). The notice's text
  and title are unchanged - the entry still runs the same `CommandCall` shape, which is why the gui-1129 notice slots
  still pass.
- **No collateral damage.** No project, song, config or undo data is read or written; no limit or check was added. The
  report window keeps only a reply string, and each report keeps its own window: the accessibility audit's report is
  still `"accessibilityReport"` (the default argument), so the OSC report can neither replace it nor be replaced by it.
  `ControlOscServerTest` (the `osc.*` family) and `GrooveMenuTest` (the report window's own family) pass unchanged
  (`test-5-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is FIXED; the pre-fix behaviour is measured in
  `test-3-red.log` (round 2) and `...r1/logs/test-2-red.log`, `test-6-red.log` (round 1).
- **The proof directory.** Round 1's `r1/logs` was read-only during review. This round writes to
  `gui-1202-session-c-osc-control-server-start-b24-6df5d524a1d5.r2/logs`; a write test there returned 0, and every
  artifact named in `proof.json` (the PNG, the logs, `fix.patch`) lives in it.

## Other findings

- The sweep's own instance (`--control-socket` under `Xvnc`, `src/gui/CommandRun.cpp:114` gates on
  `isDisplayAvailable()`) showed no notice at all in `shot-61.png`/`shot-65.png`, including for `osc.stop`, which
  `TextFloat` renders fine elsewhere in the same run (`chunk-07`: "the lower-left toast said Script finished"). That is
  a property of the sweep's window-manager-less X server, not of this entry, and it is why the finding's screenshots
  could not see an 8 s notice even before this fix; not changed here, and not verifiable on this box (no Xvfb).
- `data/manual/index.html:1065-1066` describes State as "shows where it listens and how many requests it received, ran
  and refused" - still true with the window added, so the manual is unchanged.

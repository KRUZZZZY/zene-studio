FIXED

# cluster new-p23-73 — Crash Reports cleared the armed state on a failed refresh

## Verdict: REAL

`showState` took Report Crashes from the command's reply **without asking whether the read
succeeded**: `crash.list_reports` answers a failure with an empty `result`, and an empty
`QJsonObject` reads `armed` as `false`. On this branch that was true:

- `src/gui/CrashReportMenu.cpp:84-95` (the finding's `:83`, the branch's base `8e48d6bd35`) was
  `items.arm->setEnabled(state.ok)` at `:91` and `items.arm->setChecked(r.value("armed").toBool());`
  at `:92` — the tick came from `r` even when `state.ok` was false.
- The same function already treated a failed read as *no answer* for the line beside it
  (`state.ok ? crashReportStatusText(r) : state.errorMessage`, now `:100-101`) and `fillReportList`
  does the same for the dialog (`:141-143`). The tick contradicted the file's own contract: it
  presented an unknown state as a known one.
- The failure is reachable on an ordinary launch, not only in theory: `crash.list_reports` does not
  set `requiresEngine = false` (`src/core/ControlCommandsCrash.cpp:476-509`; the field defaults to
  `true`, `include/ControlRegistry.h:104`), so the command answers the typed refusal
  `the engine is not addressable yet [engine_starting] ...` (`src/core/ControlRegistry.cpp:261-268`)
  until `ControlRegistry::setReady(true)` (`src/core/main.cpp:1943`) — which runs **after** the
  window is built (`src/gui/MainWindow.cpp:577` calls `addCrashReportMenu`, whose own
  `showState(items)` runs at `CrashReportMenu.cpp:258`). The reporter is armed from `install()`
  before that: the live instance this session answered
  `"armed": true, "installed": true` in `logs/gui-harness-1.log`. So on every start the submenu
  read a refusal while the reporter was armed, and the tick was cleared — and any later failed read
  (a handler exception, an engine that never became addressable) cleared it again.

Not one of the brief's "By design" items, and no control command is involved.

## Fix (at the cause)

- `src/gui/CrashReportMenu.cpp:92-94` — the tick is set only from a reply that answered:
  `if (state.ok) { items.arm->setChecked(r.value("armed").toBool()); }`. A failed read keeps the
  last state the reporter itself reported.
- `items.arm->setEnabled(state.ok)` is unchanged, so during a failed read the item shows the last
  known tick, is disabled (you cannot act on a state the engine will not confirm), and the line
  below names the failure. Nothing else in the function changed: the folder / acknowledge / discard
  items, `crashReportStatusText`, `createCrashReportList` and `fillReportList` are untouched, and
  every caller of `showState` (arm toggled, acknowledge, discard, `aboutToShow`, the initial call)
  goes through the same guard.

Header and definition stay in step by not changing the declaration; the two targets that include
`include/CrashReportMenu.h` (`zene`, `CrashReportMenuTest`) were rebuilt.

## Regression test

`tests/src/gui/CrashReportMenuTest.cpp` (the existing file for this area):

- `refreshWhileTheReadFails()` (`:133-147`) — the seam: the registry's own readiness flag
  (`ControlRegistry::setReady(false)`) makes `crash.list_reports` answer the typed Busy refusal, the
  submenu is refreshed through its own `aboutToShow` signal (the path the popup uses), and the
  failure the refresh saw is returned so the line can be compared with its own message.
- `aFailedRefreshKeepsTheArmedState()` (`:329-360`) — arms the reporter over a throwaway directory,
  builds the submenu and records the last good tick, fails the read, then requires: the refresh did
  fail; `arm->isChecked() == wasArmed` (the finding's symptom); the line is that failure's message
  and not the stale status line; and after a second failed refresh (the popup, which renders
  `4-crash-reports-armed-after-failed-refresh.png`) the tick is still there.

Determinism: no sleep, timer, thread, `processEvents` or clock read. The state is the registry's
readiness flag (a product hook, not a test invention), the assertion compares the failure message
that the same call returns, and the menu is driven synchronously. On a build with no reporter
(Windows is a documented no-op, `include/CrashReporter.h`) the arm command refuses and the first
check is skipped by a condition, **not** by a skip: the item is then not ticked before the failure
either, so nothing is claimed that cannot be measured there.

## GUI evidence

| Image | What it shows | sha256 |
|---|---|---|
| `logs/gui-test/4-crash-reports-armed-after-failed-refresh.png` | Help ▸ Crash Reports re-opened after a failed refresh, rendered by the test from the real widgets: **Report Crashes ticked** (greyed, because the read failed) and the line "the engine is not addressable yet [engine_starting]: the engine is still starting up; poll control.ping …", then Show Reports..., Show Report Folder, Stop Offering the Report, Delete the Report... | `ccd96f5768bb1741fda7bcaa0656739bd9750d353a9dcf31fb505c2248c10964` |
| `logs/gui/help-crash-reports-main.png` | the live instance's `window.screenshot` (1600x1000), taken by the socket driver from the same binary | `07b5876c734855e9a7a2837c90c77c6e025c4921c2dad2239fa0b81d63d5bba8` |

I opened the first image in this session and read it against the finding: it is the submenu in the
state the finding describes (an armed reporter, a failed read) and it shows the tick the fix keeps.
Before the fix the same run renders an unticked box — that run is the RED log below (the assertion
fails before the capture line is reached).

The socket cannot open a menu or trigger an action (there is no `menu.*` / `action.*` /
`control.invoke` command, and adding one for a bug fix is forbidden), so the entry point is recorded
on the live surface instead: `control.surface_report` (396 actions) names all five submenu items
under `Help/Crash Reports`, each with the command it declares, and `crash.list_reports` answered
`armed: true` — the precondition the finding names, on the real window
(`logs/gui-harness-1.log`, EXIT 0).

## Commands and exit codes (this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-73.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---:|---|
| RED build (test only, product unfixed) | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-1-red.log |
| RED run | `cd build/tests && ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-1-red.log — `aFailedRefreshKeepsTheArmedState` FAIL!, `CrashReportMenuTest.cpp(349)`: "a failed crash.list_reports changed Report Crashes: the last good read was lost"; 6 passed, 1 failed |
| GREEN build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-2-green.log |
| GREEN run | `cd build/tests && ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-2-green.log |
| Family run, first attempt | `cd build/tests && ctest -R 'Crash' --output-on-failure` | **8** | test-3-family.log — 6 of 10 "Not Run: executable not found" and CrashReporterAppleSignalCheck failed for a missing `*.moc`: those targets had never been built in this build tree, not a regression (see below) |
| Build the unbuilt family targets | `cmake --build build --target CrashReporterArmTest CrashReporterTest CrashReporterFramesTest CrashReporterModulesTest RecordingCrashLossTest ControlCrashAcknowledgeTest -j4` | 0 | build-3-family-targets.log |
| Family run | `cd build/tests && ctest -R 'Crash' --output-on-failure` | **0** | test-4-family.log — 10/10 passed |
| Capture (seam on) | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-5-shots.log, four PNGs |
| 4b capture the product change | `git diff -- src/gui/CrashReportMenu.cpp > <logs>/fix.patch` | 0 | fix.patch, 15 lines |
| 4b reverse | `git apply -R <logs>/fix.patch` | 0 | `git status` then showed only the test modified |
| 4b RED build | `cmake --build build --target zene CrashReportMenuTest -j4` | BUILD_EXIT=0 | build-4-red-4b.log |
| 4b RED run | `cd build/tests && ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** (TEST_EXIT=8) | test-6-red-4b.log — same FAIL! at `:349` |
| 4b restore | `git apply <logs>/fix.patch` | 0 | |
| 4b GREEN build | `cmake --build build --target zene CrashReportMenuTest -j4` | BUILD_EXIT=0 | build-5-green-4b.log |
| 4b GREEN run (whole Crash family) | `cd build/tests && ctest -R 'Crash' --output-on-failure` | **0** (TEST_EXIT=0) | test-7-green-4b.log — 10/10 |
| Capture from the final sources | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-8-shots-final.log; the shot is byte-identical (`ccd96f57…`) |
| Seam inert in an ordinary run | `env -u ZENE_UITEST_SHOTS ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-9-plain.log |
| GUI harness (socket) | `QT_QPA_PLATFORM=offscreen python3 <r1>/tmp/gui-harness-driver.py build/zene <logs>/gui/help-crash-reports-main.png <worktree>/tests` | **0** | gui-harness-1.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gate-1.log — RESULT: PASS, 8/8 rows PASS |

The first family run is recorded because it failed and the report does not hide it: those seven
rows could not run at all (their executables were absent from `build/tests`, and the Apple
signal check failed compiling an unbuilt target's sources for a missing generated `.moc`). After
building exactly those targets the family is 10/10 with the fix, and 4b shows the one changed
assertion is the only thing that moves.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted with `git apply -R …/fix.patch` (EXIT 0), rebuilt (BUILD_EXIT=0,
  build-4-red-4b.log), ran `ctest -R '^CrashReportMenuTest$'` → **TEST_EXIT=8** with
  `FAIL! : CrashReportMenuTest::aFailedRefreshKeepsTheArmedState() 'arm->isChecked() == wasArmed'
  returned FALSE. (a failed crash.list_reports changed Report Crashes: the last good read was lost)`
  (test-6-red-4b.log). Restored with `git apply …/fix.patch` (EXIT 0), rebuilt (BUILD_EXIT=0), ran
  `ctest -R 'Crash'` → **TEST_EXIT=0**, 10/10 (test-7-green-4b.log). An independent RED before the
  fix existed at all is also EXIT 8 (test-1-red.log).
- **The test is deterministic.** No wall-clock timing, sleep, timer, thread or `processEvents`. The
  seam is the product's own readiness flag (`ControlRegistry::setReady`, `include/ControlRegistry.h:189`)
  put in the not-ready state the app really starts in; the failure message is compared against a
  second `crash.list_reports` taken in the same window; the menu is refreshed synchronously through
  its own `aboutToShow` signal and triggered/popped up by `QAction::trigger()` / `QMenu::popup`.
  The capture seam (`saveShot`) is gated on `ZENE_UITEST_SHOTS` and cannot change a verdict
  (test-9-plain.log: same pass with the variable unset).
- **The fix is at the cause and complete.** One guard where the wrong value was taken. All five
  `showState` call sites (arm toggled `:235`, acknowledge `:250`, discard `:255`, `aboutToShow`
  `:257`, initial `:258`) go through it; the other items it sets are unchanged and were already
  ok-aware for the dialog path (`fillReportList` `:125-145`, whose empty/label branch tests
  `state.ok` at `:141`). `addCrashReportMenu` has one caller
  (`src/gui/MainWindow.cpp:577`) and its signature is untouched, so `include/CrashReportMenu.h`
  needed no change; both targets that include it were rebuilt (`zene`, `CrashReportMenuTest`).
  `crashReportStatusText` and the command registration are unchanged, so the control surface and
  `ControlCommandsSnapshot` are not moved.
- **No collateral damage.** No project, save, journal or command format is touched; no limit or
  check is added, so no other caller can be newly rejected. The good-read path is byte-for-byte the
  old one, and every existing case in the file still passes (10/10 Crash family, test-4/test-7),
  including the arm / acknowledge / discard / folder flow over a real directory.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED and the
  pre-fix line is quoted above from the patch this session reversed
  (`- items.arm->setChecked(r.value(QStringLiteral("armed")).toBool());`, `logs/fix.patch`).
- **Realtime, undo, commands.** `src/gui/CrashReportMenu.cpp` only: a menu refresh on the GUI
  thread, never on a process/render path (no file under `src/core/`, no play handle, mixer channel
  or `AudioEngine`). Nothing was added to the audio thread; the read is the same socket-side command
  the menu already used, and this function is not on any realtime path. Undo: no state, no command,
  no journal entry. No control command added or changed.
- **Supported platforms.** The change is one `if` on `state.ok` already in scope; the test uses
  `QMetaObject::invokeMethod` (Qt 4+), `QMenu::popup`/`hide` and the existing helpers — no
  Qt-6-only API, no POSIX-only call, and no `QSKIP`/`QEXPECT_FAIL` anywhere in the new code. On
  Windows, where the reporter is a documented no-op, the arm command refuses and the test's first
  check tolerates it instead of skipping.

## Other findings

- `src/gui/MidiClockMenu.cpp:129-160` (`showState`) has the same defect shape: `send`, `follow` and
  `followTempo` are `setChecked(...)` from `state.result` even when `!state.ok`, so a failed
  `clock.get_state` clears ticks that the engine may still hold. Different command family and
  cluster; not changed here.
- `src/gui/MpeInputAction.cpp:40-45` writes the same class of answer explicitly
  (`setChecked(state.ok && ...)`), i.e. it clears the tick on failure rather than keeping it.
  Also out of scope here.
- The build tree was "configured and `zene` built", but six of the ten `Crash`-matching ctest
  targets had no executable there, and a seventh (`CrashReporterAppleSignalCheck`) failed for a
  generated `.moc` belonging to one of them; the first family run reported exactly that. Building
  those targets is what turned the family green (build-3-family-targets.log), and the brief's
  assumption that a built `zene` implies runnable tests is worth restating.

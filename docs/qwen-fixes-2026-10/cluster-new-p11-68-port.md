FIXED

# Cluster new-p11-68-port: Port: Failed report-folder launch is invisible

## Verdict: REAL (ported from bugs/qwen-new-p11-68 commit 04330434a9)

The finding says `QDesktopServices::openUrl()`'s answer is discarded on the
report-folder launch. On this branch that was true, and the seam could not
have observed it either:

- `src/gui/CrashReportMenu.cpp:64-68` (pre-fix, this branch) — `void openFolder(const QString&)`: the
  default path called `QDesktopServices::openUrl(QUrl::fromLocalFile(directory))` (`:67`) and dropped
  its `bool`; the injected path was `std::function<void(const QString&)>` (`:54`, declared in
  `include/CrashReportMenu.h:66`), so no test could see a failure even in principle.
- `src/gui/CrashReportMenu.cpp:246-248` (pre-fix) — the `Show Report Folder` handler called
  `openFolder(...)` with `crash.list_reports`' `report_directory` and returned: no message, no line, no
  result. On a system with no program that opens folders the click did nothing and said nothing.
- Contract: the submenu exists to answer "there is no way to see ... a report from the interface"
  (`include/CrashReportMenu.h:42-51`), and it lists "Show Report Folder opens its directory" as one of
  its answers. It claimed to open a folder and never reported that it could not. Not one of the brief's
  "By design" items.

This is a port: the original fix is commit `04330434a9` on `bugs/qwen-new-p11-68`
("fix(crash-menu): show a failed \"Show Report Folder\" instead of nothing (cluster new-p11-68)"),
cut from `8e48d6bd35`. This branch (`bugs/qwen-new-p11-68-port-port`, base `c0482f9ec`, train-79) is a
later line that never received it — `git merge-base` is `8e48d6bd35` and neither
`src/gui/CrashReportMenu.cpp` nor `include/CrashReportMenu.h` on this branch carries the change. The
ported diff is adapted only for line drift (the `Show Reports...`/`aFailedRefreshKeepsTheArmedState`
cases landed meanwhile) and the screenshot name (`5-...` here, since `4-...` is taken on this line).

## Fix (at the cause, minimal; the original fix verbatim, drifted lines only)

- `include/CrashReportMenu.h:65-70` — the folder-opener seam now answers `bool`, the way `openUrl`
  does: `std::function<bool(const QString&)>`. `setCrashReportDeleteConfirm` was already `bool`, so the
  pair of seams is consistent again.
- `src/gui/CrashReportMenu.cpp:64-69` — `openFolder` returns the seam's answer, or `openUrl`'s own.
- `src/gui/CrashReportMenu.cpp:268-273` — the handler checks the answer: an empty `report_directory`
  (a build with no reporter; the item is disabled then) attempts nothing, a folder that opened returns
  quietly as before, and a folder that did not open shows the notice.
- `src/gui/CrashReportMenu.cpp:71-90` — `showFolderFailure`: a non-modal `QMessageBox`
  (`objectName crashReportFolderFailure`, plain text, `WA_DeleteOnClose`, window-modal) naming the
  directory. A notice and not the status line because a popup closes on the click that asked for the
  folder, and the submenu's line is re-read by `aboutToShow` — a line written at click time would be
  seen by nobody. This is the same reason `Show Reports...` opens its own window.

No control command was added or changed, so `commands_snapshot.json` is untouched.

## Test matrix (before editing)

| Path | Exercise | Where |
|---|---|---|
| normal | opener answers `true` → no notice is created, the line is the command's state line | `theFolderFailureIsShown` (second half), existing `theReportIsKeptOrDeletedFromTheMenu` (opener receives the reply's directory) |
| failure | opener answers `false` → one notice, naming the directory, starting "Could not open" | `theFolderFailureIsShown` (first half) |
| exhaustion | nothing is pooled, queued or reference-counted; every click creates at most one notice and the parent owns it (`WA_DeleteOnClose`) | `theFolderFailureIsShown` counts notices (== 1 after two clicks) |
| reconfiguration | `report_directory` empty (no reporter installed / Windows no-op) → the item is disabled and no open is attempted | `src/gui/CrashReportMenu.cpp:271`; test returns before asserting when the reply names no directory |
| audio thread | the code is GUI-thread menu code; no process, render, mixer or play-handle path is touched | no file under `src/core/` changed |
| platforms | `QDesktopServices::openUrl` (Qt 4.2+), `QMessageBox::setTextFormat` (Qt 5.2+), `setWindowModality`, `findChildren` — no Qt-6-only API, no `windows.h` names, no `std::filesystem`, no POSIX-only path | build + test on this Qt 6.12 box; Windows branch is a plain early return, not a skip |

## GUI evidence

The test renders the changed state from the very dialog it asserts on (`saveShot`/`captureWindowScreenshot`
seams in `tests/src/gui/CrashReportMenuTest.cpp`, gated on `ZENE_UITEST_SHOTS`; they cannot change a
verdict). I opened the PNGs in this session and read them: warning icon, the text
"Could not open the report folder /home/.../CrashReportMenuTest-.../crash-reports: this system has no
program that opens a folder.", an OK button.

| Image | What it shows | sha256 |
|---|---|---|
| `logs/gui-test/5-crash-report-folder-failure.png` (13126 bytes) | the notice a failed **Show Report Folder** leaves, naming the directory; before the fix this click left nothing at all (`grab()` of the notice) | `974d1c65063b58762d179f8088c13ca1a1cd98f74059074a4e7c8aae1adc4da4` |
| `logs/gui-test/6-crash-report-folder-failure-window-screenshot.png` | the same notice captured through the product's own `window.screenshot` (`window=active`) in the widget test; offscreen keeps no active-window bookkeeping, so it fell back to `grab()` and is pixel-identical (same sha256) | `974d1c65063b58762d179f8088c13ca1a1cd98f74059074a4e7c8aae1adc4da4` |

A live control-socket drive was also attempted (`logs/gui-harness-2.log`, EXIT=0): the instance refuses
`window.screenshot` with "'window.screenshot' requires an interface: this instance has no main window",
because `--control-socket` under `QT_QPA_PLATFORM=offscreen` is an unattended/headless run
(`src/core/UnattendedRun.cpp:47-60`, `src/gui/ControlGuiSupport.cpp:51-55`) — the same refusal every
gui-* harness on this box records. The socket cannot open a menu or trigger an action either (the
registry has no such command, and adding one is forbidden for a bug fix: it moves the
`ControlCommandsSnapshot` canary), so the harness proves the refusal honestly and the widget test — which
drives the real `Show Report Folder` `QAction` (`tests/src/gui/CrashReportMenuTest.cpp:403`
`folder->trigger()`) — is what renders the result. The harness driver is
`<run>/tmp/gui-harness-driver.py` (scratch, outside the repo).

## Commands and exit codes (this session; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-68-port.r2/logs`)

Built from the worktree root with `cmake --build build ... -j4`; ctest run from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Baseline build (before any edit) | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-1-baseline.log |
| Baseline test (before any edit) | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | 0 | test-0-baseline.log, 1/1 |
| RED build: new test, PRE-FIX product | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-2-red.log |
| RED run: new test, PRE-FIX product | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-1-red.log: `theFolderFailureIsShown` FAILED `'notices.size() == 1' returned FALSE. (a folder that did not open was reported by nothing at all)` at `tests/src/gui/CrashReportMenuTest.cpp:387` |
| GREEN build (fix in) | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-3-green.log |
| GREEN run + capture | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-2-green.log, 1/1; 5 PNGs |
| 4b capture (product files only) | `git diff -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > <logs>/fix.patch` | 0 | fix.patch, 100 lines, sha256 `eba9174aca2904963f4dad64604552c47c8471c99e898af72dfc820a509ee102` |
| 4b reverse | `git apply -R <logs>/fix.patch` | 0 | `git status` then shows only the test file modified |
| 4b RED build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-4-red4b.log |
| 4b RED run | `ctest -R '^CrashReportMenuTest$' --output-on-failure` | **8** | test-3-red4b.log: same assertion, `Total: 7 passed, 1 failed`; every other case in the class passes |
| 4b restore | `git apply <logs>/fix.patch` | 0 | `git status` shows the three modified files again |
| 4b GREEN build | `cmake --build build --target zene CrashReportMenuTest -j4` | 0 | build-5-green4b.log |
| 4b GREEN run + capture | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-4-green4b.log, 1/1; the PNG above regenerated from the final sources |
| Crash family (first run) | `ctest -R 'Crash' --output-on-failure` | **8** | test-5-crash-family.log: 10/11 passed, `CrashReporterContextTest` Not Run (executable not built in this tree) |
| Build the family's unbuilt executable | `cmake --build build --target CrashReporterContextTest -j4` | 0 | build-7-context.log |
| Crash family (final tree) | `ctest -R 'Crash' --output-on-failure` | **0** | test-6-crash-family-final.log, 11/11 |
| window.screenshot twin build | `cmake --build build --target CrashReportMenuTest -j4` | 0 | build-8-window-shot.log |
| window.screenshot twin run + capture | `ZENE_UITEST_SHOTS=<logs>/gui-test ctest -R '^CrashReportMenuTest$' --output-on-failure` | **0** | test-7-window-shot.log, 1/1; `6-...png` regenerated |
| GUI harness (live socket; `window.screenshot` refused headless) | `QT_QPA_PLATFORM=offscreen python3 <run>/tmp/gui-harness-driver.py build/zene <logs>/gui` | **0** | gui-harness-2.log: `requires an interface: this instance has no main window`, instance quit cleanly |
| Gates (final tree) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gate-2.log: 8/8 PASS (`complexity`/`file-length`: "no new item in your files") |

The RED/GREEN cycle was run against the pre-fix product exactly as the brief's step 4b prescribes
(capture product patch, reverse-apply, rebuild, fail; restore, rebuild, pass). The test compiles in
*both* states on purpose: a lambda returning `bool` converts to `std::function<void(...)>` (pre-fix) as
well as to `std::function<bool(...)>` (post-fix), so the RED is an assertion failure, not a build error.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git diff -- src/gui/CrashReportMenu.cpp include/CrashReportMenu.h > logs/fix.patch` → EXIT 0 (100
  lines); `git apply -R logs/fix.patch` → EXIT 0; `cmake --build build --target zene
  CrashReportMenuTest -j4` → EXIT 0 (build-4-red4b.log); `ctest -R '^CrashReportMenuTest$'
  --output-on-failure` → **EXIT 8** (test-3-red4b.log), `theFolderFailureIsShown`:
  `'notices.size() == 1' returned FALSE. (a folder that did not open was reported by nothing at all)`.
  Restored with `git apply logs/fix.patch` → EXIT 0, rebuilt → EXIT 0 (build-5-green4b.log), same
  ctest → **EXIT 0** (test-4-green4b.log). The same RED was also seen before the fix was written at all
  (test-1-red.log, EXIT=8) and the baseline without the new test passes (test-0-baseline.log, EXIT=0).
- **The test is deterministic.** No sleep, timer, thread or `processEvents`-waiting for a condition. The
  opener is injected (`setCrashReportFolderOpener`, returning `false` then `true`), the directory comes
  from the command's own reply (`crash.list_reports`' `report_directory`), the interaction is
  `QAction::trigger()` on the real `Show Report Folder` item, and the notice is found by `objectName`
  through the host window's `findChildren`. Whether this machine has a folder handler is never consulted.
  The screenshot seams are gated on `ZENE_UITEST_SHOTS` and write nothing on an ordinary run.
- **The fix is at the cause and complete.** The cause is the seam's signature plus the discarded result:
  `openFolder` (`src/gui/CrashReportMenu.cpp:64-69`) now returns `QDesktopServices::openUrl`'s own `bool`,
  and its ONE product caller (`:268-273`) acts on it; the seam's only other caller is the test, whose
  existing lambda was updated to answer `true` (`tests/src/gui/CrashReportMenuTest.cpp:251`) and whose new
  case answers `false` then `true`. The pair of seams is consistent (`bool`/`bool`,
  `include/CrashReportMenu.h:68-69`). The declaration and the definition ship together and every target
  that includes the header was rebuilt (`zene`, `CrashReportMenuTest`). `Show Reports...`, the status
  line, `createCrashReportList` and the two writers are untouched; `addCrashReportMenu` still has one
  caller (`src/gui/MainWindow.cpp`). No other product code reads `report_directory` for an open. The
  sibling `src/core/main.cpp:486` (`offerPendingCrashReport`'s "Open folder" button) discards the same
  answer, but it is a modal crash-box button on the pre-exec startup path — a different finding, left
  alone here per "change only the buggy behaviour".
- **No collateral damage.** No save format, project load, limit, validation or command is touched: the
  change is a GUI branch on an existing read command's reply. The Crash family passes 11/11
  (test-6-crash-family-final.log), including the socket tests `ControlCrashReporter` and
  `ControlCrashReportResolution`, and all eight gates pass (gate-2.log). No caller can be rejected by
  anything added here — the only new refusal is "show nothing when the reply names no directory", which
  is the case the item is disabled in.
- **Realtime, undo, commands.** GUI-thread menu code only: nothing added to any process, render,
  play-handle, mixer or engine path (no file under `src/core/` changed), so nothing allocates, locks,
  waits or logs on the audio thread. Undo: a notice is not undoable state and no transaction, journal
  entry or reversibility row was added. No control command added or changed; `ControlCommandsSnapshot`
  passes inside the gate run.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict is REAL and ported: the pre-fix
  code is quoted above (`src/gui/CrashReportMenu.cpp:64-68` and `:246-248` on this branch) and the source
  fix is commit `04330434a9` on `bugs/qwen-new-p11-68` (kept verbatim in `logs/source-fix-orig.log`).
- **Registration.** The three changed files are fork-added and already registered
  (`src/gui/CrashReportMenu.cpp` in `tests/fork-sources.txt:2462`, `tests/src/gui/CrashReportMenuTest.cpp`
  in `tests/CMakeLists.txt`; `fork-sources`/`all-sources-reproduce` PASS in gate-2.log). No new file, no
  upstream-inherited file changed.

## Other findings

- `src/gui/FileRevealer.cpp:161` also discards `QDesktopServices::openUrl`'s answer, for the
  reveal-in-file-manager action (`FileRevealer::reveal`, used by `src/gui/FileBrowser.cpp:696`, and
  `openDir` at `:110` discards `QProcess::startDetached`'s answer). Same class, different finding; left
  alone here per "change only the buggy behaviour".
- `src/core/main.cpp:486` discards `QDesktopServices::openUrl`'s answer for the crash box's "Open folder"
  button. It is the startup path before `app->exec()` (a modal box for a human); a failure there would
  need its own notice-after-exec design. Not changed here.
- The submenu's refusal line for arm/acknowledge/delete is written at click time and re-read by
  `aboutToShow` (`src/gui/CrashReportMenu.cpp`), so those failure texts are likewise unreadable after the
  popup closes. Pre-existing, not the reported bug, not changed.
- This build tree had `CrashReporterContextTest` unbuilt, and the first Crash-family run failed with it
  "Not Run" (test-5-crash-family.log, EXIT=8). After building it the family is 11/11. Build-tree state,
  not a repository defect.

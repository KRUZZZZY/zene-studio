FIXED

# Cluster new-p17-1: `crash.enable` refused a path that names the remembered directory

## Verdict: REAL, and fixed at the cause

`crash.enable` refuses to MOVE the crash reporter (the recorded inverse takes no
directory, so an arm somewhere else could never be undone). That refusal compared the
caller's `directory` with the directory the reporter remembers after **cleaning** both
strings, but cleaning does not make a relative path absolute. `QDir::cleanPath(".")` is
still `"."` (Qt 6 docs, `qdir.html`, `cleanPath`: "`.`s and `..`s resolved (as far as
possible)"; the remembered side is absolute, since `main()` installs
`ConfigManager::inst()->workingDir()`), so a caller standing in the remembered report
root and naming it `"."` was refused as a move that is not one.

The finding's line numbers were historical; on this branch the comparison is at
`src/core/ControlCommandsCrashControl.cpp:248` (was `:216`).

| File:line | Evidence |
|---|---|
| `src/core/ControlCommandsCrashControl.cpp:102-106` (before) | `clean()` = `QDir::cleanPath(...)`: separators and `.`/`..` resolved, NO absolutisation. |
| `src/core/ControlCommandsCrashControl.cpp:119-126` (before) | `armDirectory()` ran the caller's `directory` through `clean()` only, so `"."` stayed `"."` while the remembered path was absolute. |
| `src/core/ControlCommandsCrashControl.cpp:216` (before) | `if (!remembered.empty() && clean(remembered) != directory)` - the comparison the finding names: one side absolute, the other a caller's spelling. |
| `src/core/CrashReporter.cpp:268` | `setReportDirectory()` stores the string it is handed verbatim (`s_dir = workingDirectory`), and `install()` calls it. So an arm accepted as `"."` would be REMEMBERED as `"."`, and the recorded inverse (`crash.enable`, no directory) would re-arm wherever a later call happened to stand. This is why the fix normalises the directory before it is used, not only inside the comparison. |
| `src/core/main.cpp:1395` | `crashreporter::install(ConfigManager::inst()->workingDir().toStdString())` - the remembered directory is absolute (with a trailing slash), which is what the old `clean()` comment already accounted for. |

Reproduced before changing anything: `test-1-red.log` shows the command refusing with
"the crash reporter is pointed at /.../ControlCrashAcknowledgeTest-zkQaAf, and
crash.enable cannot move it" for a call that passed `directory: "."` while the process
stood in that exact directory.

## The fix

| File:line | Change |
|---|---|
| `src/core/ControlCommandsCrashControl.cpp:108-131` | New `absoluteClean()`: `clean()` plus absolutisation against `QDir::currentPath()` - the directory `open()` would have resolved the caller's path in. Symlinks are kept (as `cleanPath()` keeps them), so the reporter's directory is never renamed to its target. Empty stays empty. It lives in the file's anonymous namespace: internal linkage, no header change, no new declaration to rebuild for. |
| `src/core/ControlCommandsCrashControl.cpp:148-155` | `armDirectory()` returns every branch in `absoluteClean()` form: the caller's explicit `directory`, the remembered directory, and the `ConfigManager::workingDir()` fallback. One form for the move check, for what `install()` remembers, for the recorded inverse and for the published `report_directory`. |
| `src/core/ControlCommandsCrashControl.cpp:242-248` | The move check compares `absoluteClean(remembered)` with the already-absolute `directory`. Comment updated to say why cleaning alone was not enough. |

No command, argument schema, result schema or description changed, so the
`ControlCommandsSnapshot` canary is untouched (and passes, `test-3-family.log` /
`test-4-family.log`). Nothing was added to the audio path: the handler runs on the UI
thread through `ControlRegistry::runOnUiThread` (`src/core/ControlRegistry.cpp:219-225`)
and the new function only allocates a `QString` on that thread.

## The regression test

The area's existing crash control-command test binary is
`tests/src/core/ControlCrashAcknowledgeTest.cpp` (engine up, `crash.*` driven through
`ControlRegistry::invoke`). Its `cleanup()` slot already tears the engine down after
every case. Three cases were added there, all POSIX-only like the file's other cases,
with the file's existing Windows slot left in place:

| Test | What it proves |
|---|---|
| `enable_accepts_relative_directory_naming_the_remembered_root` (`:247`) | **THE REGRESSION.** The reporter is installed over a throwaway directory, disarmed (`uninstall()`, the state `crash.disable` leaves), the process stands in it (`InDirectory`, `:73`, which restores the previous directory before the throwaway is removed), and `crash.enable {"directory": "."}` is invoked. It asserts the call succeeds, `handlersArmed()` is true, the reporter REMEMBERS the absolute directory, and `report_directory` is the absolute `<root>/crash-reports`. |
| `enable_still_refuses_a_different_relative_directory` (`:281`) | The negative control: a relative `second-report-dir` naming a DIFFERENT directory is still a `Refused` move, the refusal names the remembered root, the reporter stays disarmed and uninstalled, and the remembered directory is unchanged. Without it, "accept any directory" would pass. |
| `enable_without_arguments_arms_the_remembered_directory` (`:319`) | The normal path: after a disarm, `crash.enable` with no arguments still arms the remembered directory. |

Test matrix: **normal path** = case 3; **failure/edge** = case 1 (the bug) and case 2
(a genuine move); **exhaustion** = not applicable - the handler consumes no bounded
resource (one directory fd, opened by `install()`, and no queue or count exists in this
path); **reconfiguration** = the disarm -> re-arm cycle in cases 1 and 3, including the
requirement that the REMEMBERED directory survives and stays absolute; **audio thread**
= nothing on it (see above); **platforms** = POSIX cases, with the file's Windows slot
asserting the documented no-op, and only Qt 5.15-era API (`QDir::cleanPath`,
`QDir::isAbsolutePath`, `QDir::currentPath`, `QTemporaryDir`) used in the product and the
test.

## Commands and exit codes

All output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-1.r1/logs`.

| Command | Exit | Log |
|---|---|---|
| `cmake --build build --target ControlCrashArmDirectoryTest -j4` (a new target, before any registration) | 2 - `No rule to make target` | `build-1-red.log` |
| `cmake -S . -B build` (to register that target) | 97 - `bunny-guard: configuring is the parent's job` | `build-2-configure.log` |
| `cmake --build build --target ControlCrashAcknowledgeTest -j4` (the existing crash-command binary, RED) | 0 | `build-4-red.log` |
| `cd build/tests && ctest -R '^ControlCrashAcknowledgeTest$' --output-on-failure` (RED) | 8 | `test-1-red.log` |
| `cmake --build build --target ControlCrashAcknowledgeTest -j4` (GREEN) | 0 (`TEST_TARGET_EXIT=0`) | `build-5-green.log` |
| `cmake --build build --target zene -j4` | 0 (`ZENE_EXIT=0`) | `build-6-zene.log` |
| `cd build/tests && ctest -R '^ControlCrashAcknowledgeTest$' --output-on-failure` (GREEN) | 0 | `test-2-green.log` |
| `ctest -R 'Crash\|ControlCommandsSnapshot' --output-on-failure` (first family attempt) | 8 - five binaries `Not Run` (never built in this lean tree) and the Apple probe missing `CrashReporterArmTest.moc` | `test-3-family.log` |
| `cmake --build build --target CrashReporterArmTest CrashReporterTest RecordingCrashLossTest CrashReportMenuTest CrashReporterFramesTest -j4` | 0 | `build-7-family-targets.log` |
| `cd build/tests && ctest -R '^Crash\|^ControlCrash\|^ControlCommandsSnapshot\|^RecordingCrashLossTest' --output-on-failure` | 0 - **9/9 passed** | `test-4-family.log` |
| `git diff -- src/core/ControlCommandsCrashControl.cpp > .../logs/fix.patch` | 0 (`DIFF_EXIT=0`) | `proof-reverse.log` |
| `git apply -R .../logs/fix.patch` | 0 (`REVERSE_APPLY_EXIT=0`) | `proof-reverse.log` |
| `cmake --build build --target ControlCrashAcknowledgeTest -j4` (reverted) | 0 (`BUILD_EXIT=0`) | `build-8-reverted.log` |
| `cd build/tests && ctest -R '^ControlCrashAcknowledgeTest$' --output-on-failure` (reverted) | **8** (`TEST_EXIT=8`) - `FAIL! ... 'result.ok' returned FALSE. (crash.enable: ... cannot move it ...)`, `test-5-red-proof.log` | `proof-reverse-run.log` |
| `git apply .../logs/fix.patch` | 0 (`RESTORE_APPLY_EXIT=0`) | `proof-restore-run.log` |
| `cmake --build build --target ControlCrashAcknowledgeTest -j4` (restored) | 0 (`BUILD_EXIT=0`) | `build-9-restored.log` |
| `cd build/tests && ctest -R '^ControlCrashAcknowledgeTest$' --output-on-failure` (restored) | 0 (`TEST_EXIT=0`) | `test-6-green-proof.log` |
| `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`GATES_EXIT=0`) - every gate PASS, complexity and file-length "no new item in your files" | `gates-1.log` |

`ctest` was run from `build/tests` every time; zero tests run never happened (1/1 and
9/9). No test was skipped, no assertion weakened, no gate limit or baseline touched.

## Self-check

Answering every ASK item from `submit_check.py` with the evidence above.

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Reverted: `REVERSE_APPLY_EXIT=0`, `BUILD_EXIT=0`, **`TEST_EXIT=8`**
  (`test-5-red-proof.log`: `enable_accepts_relative_directory_naming_the_remembered_root`
  fails on `result.ok`). Restored: `RESTORE_APPLY_EXIT=0`, `BUILD_EXIT=0`,
  **`TEST_EXIT=0`** (`test-6-green-proof.log`). The same case was also RED before the fix
  was written at all (`test-1-red.log`, `EXIT=8`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No timers, no
  sleeps, no threads: the test drives the registered command synchronously and the seam
  is explicit - `QDir::setCurrent()` into the throwaway directory (restored by
  `InDirectory`'s destructor before the directory is removed), an explicit
  `QTemporaryDir` per case, and an explicit `{"directory": "."}`. The reporter's state is
  read back through `reportDirectory()` / `handlersArmed()` rather than assumed. Engine
  lifetime is per case (`Engine::init(true)` ... `cleanup()`).
- **The fix is at the cause and complete: every caller and sibling checked.** The one
  form (`absoluteClean`) is used for all three sources of the directory in
  `armDirectory()`, for the remembered side of the move check, and therefore for
  `install()` (what the reporter remembers), the recorded inverse, the refusal text's
  subject and the published `report_directory`. Callers of `crashreporter::install()`
  are `main.cpp:1395`, `main.cpp:1670` (both absolute `workingDir`) and this command.
  `crash.disable` records the inverse `crash.enable` with `clean(directory)`, which is
  the same absolute string now that `install()` only ever gets an absolute path.
  Siblings in the group - `crash.disable`, `crash.list_reports`,
  `crash.acknowledge_report`, `crash.discard_report`, `crash.upload_report` - were not
  modified; none of them takes or publishes a caller-supplied directory other than the
  reporter's remembered one, and the whole `crash` surface is covered by
  `ControlCrashReporter` (socket transcript: enable/disable/list/acknowledge/discard and
  the undo re-arm, 9/9 passed in `test-4-family.log`), `ControlCrashAcknowledgeTest`,
  `CrashReporterArmTest`, `CrashReporterTest`, `CrashReportMenuTest`,
  `CrashReporterFramesTest` and `ControlCommandsSnapshot` - all passed after the fix.
- **Sibling commands in `crash` (the ASK list), each confirmed consistent:**
  - `crash.enable` - the fixed command: `armDirectory()` now returns one absolute,
    cleaned directory and the move check compares in that form.
  - `crash.disable` - takes no argument and writes no directory of its own; its recorded
    inverse (`crash.enable` plus the directory it captured before the write) is
    `clean(directory)`, which is the same absolute string now that `install()` is only
    ever handed one. Unchanged code; covered by `ControlCrashReporter`.
  - `crash.list_reports` - publishes `report_directory`/`report_path` from the reporter's
    remembered directory (`src/core/ControlCommandsCrash.cpp:239` via `crashPaths()`), so
    it inherits the absolute form the arm writes. Unchanged code; covered by
    `ControlCrashReporter` and `ControlCrashAcknowledgeTest`.
  - `crash.acknowledge_report` / `crash.discard_report` - operate on the report and
    `offered` files under that remembered directory; they never compare or accept a
    directory argument. Unchanged code; both covered by `ControlCrashReporter` and the
    two existing cases in `ControlCrashAcknowledgeTest`.
  - `crash.upload_report` - takes no directory and does not touch the remembered one.
    Unchanged code; covered by `ControlCrashReporter`.
  - `submit_check.py` on this branch: **PASS, exit 0** (`submit-2.log`), with only this
    sibling ASK outstanding, answered above.

- **No collateral damage: old projects and saved data still load as before; no limit
  rejects legitimate callers.** No project, save, load, XML or undo-journal format was
  touched: the crash reporter is process state, not project state (the command's own
  transaction says so), and both changed files are outside `src/core/Song*`,
  `Record*`, `Undo*`, `Transport*`, `Take*` and `AudioEngine*`. The move refusal still
  rejects a genuinely different directory, absolute or relative (case 2, and
  `ControlCrashReporter`'s `check_arm_cannot_move` with an absolute second directory,
  which passed). The only behaviour that changed is the one in the finding: a directory
  that IS the remembered one is accepted whatever spelling names it, and is then
  remembered and published in absolute form.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed: the verdict is FIXED and the
  pre-fix behaviour is reproduced in `test-1-red.log`.

## Other findings

- `CrashReporterAppleSignalCheck` failed in the first family run only because its
  standalone compile of `tests/src/core/CrashReporterArmTest.cpp` needs
  `CrashReporterArmTest.moc`, which no target had generated in this lean tree. After
  building that target (`build-7-family-targets.log`) it passes
  (`test-4-family.log`). Not a product defect.
- `cmake -S . -B build` is refused by this lane's guard (exit 97, "configuring is the
  parent's job"), so a NEW ctest target cannot be registered from a lane. The regression
  therefore lives in the area's existing crash control-command binary
  (`ControlCrashAcknowledgeTest`, ctest #750, three-digit so the negative control's
  discovery sees it). Both changed files were already registered in
  `tests/fork-sources.txt`/`tests/all-sources.txt`, so no manifest or ledger change was
  needed - and the fork-sources, all-sources-reproduce and no-upstream-regression gates
  pass.
- The refusal message still names the remembered directory exactly as the reporter
  stored it (with main()'s trailing slash), while the accepted and published paths are
  cleaned. Cosmetic, outside this finding, left alone.

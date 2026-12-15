FIXED

# Port: crash.disable trusts the install flag when the kernel says it is disarmed

## Verdict evidence

**REAL.** `src/core/ControlCommandsCrashControl.cpp` `handleDisable()` gated the disarm on the module's install flag alone:

```cpp
if (!crashreporter::isInstalled())   // flag only
```

while the same file's result reports `armed` from `crashreporter::handlersArmed()` — the kernel's own dispositions — and the file's stated doctrine (:33-38) is "THE HONEST PREDICATE IS THE KERNEL'S, NOT A FLAG". When the flag and the kernel disagree (something replaced our handler: `isInstalled()=true`, `handlersArmed()=false`), old `handleDisable()` ran `uninstall()`, cleared the flag, recorded a `crash.enable` inverse and reported a successful disarm of a reporter that was never armed — the recorded inverse re-arms a reporter the before-state said was disarmed. `handleEnable()` already refuses "already armed" on `handlersArmed() && isInstalled()` (:258); the disable side had no kernel gate at all.

The sibling writers had the same flag-only gate: `src/core/ControlCommandsCrash.cpp` `handleAcknowledgeReport()` / `handleDiscardReport()` both `if (!crashreporter::isInstalled())`, so they too believed the flag where the kernel said disarmed. `handleListReports()` reads both facts and stays answerable (documented, unchanged behaviour); `crash.upload_report` already refuses unconditionally.

## Fix

- `src/core/ControlCommandsCrashControl.cpp` `handleDisable()`: gate on `!crashreporter::handlersArmed()` (the kernel predicate, same as `handleEnable`'s "already armed" refusal), refusal text names the flag state. A refused disable changes nothing and records no inverse.
- `src/core/ControlCommandsCrash.cpp` `handleAcknowledgeReport()` / `handleDiscardReport()`: same `handlersArmed()` gate via the existing `noReporter()` refusal.

No signature, header, project-data or control-command changes. On Windows `handlersArmed()` is false and `isInstalled()` is false, so every refusal behaves exactly as before.

## Regression test

`tests/src/core/ControlCrashAcknowledgeTest.cpp` — new case `disable_refuses_when_kernel_says_disarmed_despite_flag()` (POSIX; the Windows build keeps its documented no-op case). It arms the reporter over a temp dir, installs a dummy SIGSEGV handler over ours (the disagreement state: flag set, kernel disarmed — verified via `sigaction()` and `handlersArmed()`), then asserts `crash.disable` refuses (`Refused`, "not armed", no `__transaction`), the flag is untouched, the dummy disposition is untouched, and the sibling writers refuse the same way. `cleanup()` restores `SIG_DFL` for SIGSEGV so no later case inherits the dummy. Deterministic: no sleeps, no wall clock — the disagreement is a synchronously installed handler.

## Commands and EXIT codes

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build -j4 --target ControlCrashAcknowledgeTest` | 0 | build-1-red.log |
| RED run | `ctest -R ControlCrashAcknowledgeTest --output-on-failure` (from `build/tests`) | 8 | test-1-red.log — new case FAILs: `'!result.ok' returned FALSE` (disable reported success while kernel disarmed); 7 passed, 1 failed |
| GREEN build | `cmake --build build -j4 --target zene ControlCrashAcknowledgeTest CrashReporterArmTest CrashReporterTest` | 0 | build-2-green.log |
| GREEN run | `ctest -R ControlCrashAcknowledgeTest --output-on-failure` | 0 | test-2-green.log |
| Family (first) | `ctest -R Crash --output-on-failure` | 8 | test-3-family.log — 5 "Not Run: executable not found" (binaries never built in this tree), 6 passed |
| Family targets build | `cmake --build build -j4 --target RecordingCrashLossTest CrashReportMenuTest CrashReporterFramesTest CrashReporterModulesTest CrashReporterContextTest` | 0 | build-3-family.log |
| Family (second) | `ctest -R Crash --output-on-failure` | 0 | test-4-family.log — 11/11 passed |
| 4b revert | `git diff -- src/core/ControlCommandsCrashControl.cpp src/core/ControlCommandsCrash.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch (68 lines) |
| 4b RED rebuild+run | `cmake --build build -j4 --target ControlCrashAcknowledgeTest`; `ctest -R ControlCrashAcknowledgeTest --output-on-failure` | build 0, test 8 | build-4b-red.log, test-4b-red.log |
| 4b restore | `git apply .../logs/fix.patch`; `cmake --build build -j4 --target ControlCrashAcknowledgeTest zene`; `ctest -R ControlCrashAcknowledgeTest --output-on-failure` | apply 0, build 0, test 0 | build-4b-green.log, test-4b-green.log |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | feature-check-1.log — RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| Submit check (pre-report) | `python3 .../submit_check.py <worktree> new-p10-31-port` | 1 | submit-check-1.log — FAILs were only the not-yet-written report/commit; gates PASS |

## Self-check

- **Regression test FAILS with the fix reverted and PASSES with it.** RED (test-1-red.log, EXIT 8) and the independent 4b revert/reapply cycle (test-4b-red.log EXIT 8 without the product change, test-4b-green.log EXIT 0 with it). Both runs are the same new case failing on `'!result.ok'`.
- **Deterministic.** The kernel/flag disagreement is created by synchronously installing a dummy `sigaction` handler for SIGSEGV and read back with `sigaction(SIGSEGV, nullptr, &current)`; no sleeps, no wall-clock, no threads. `cleanup()` restores `SIG_DFL` synchronously.
- **Fix at the cause, siblings checked.** The cause is the flag-only gate in `handleDisable()`; fixed to the kernel predicate `handlersArmed()` — the predicate `handleEnable()` and the result's own `armed` already use. Siblings with the identical flag-only gate (`handleAcknowledgeReport`, `handleDiscardReport` in `ControlCommandsCrash.cpp`) fixed the same way. `handleListReports()` deliberately unchanged (it reports both facts with `agree`). `crash.upload_report` already refuses unconditionally; `armState`/`armBeforeState` already read `handlersArmed()`. Windows stubs (`CrashReporterWindows.cpp`): both predicates false, behaviour identical.
- **No collateral damage.** No project/save format, header or command-surface change; refusal text only. Normal paths unchanged: armed → disable succeeds and records its inverse (covered by `CrashReporterArmTest`, `CrashReportMenuTest`, `ControlCrashReporter` — all PASS in test-4-family.log); never-installed → still refused (Windows and POSIX agree). No new limit or check rejects a legitimate caller: `handlersArmed()` is true exactly when our handlers name the six claimed signals, which is the state a real disable requires.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict is FIXED (real defect, proven by the RED run).
- **Sibling commands in the changed files.** `crash.disable` — fixed (kernel gate). `crash.acknowledge_report` / `crash.discard_report` — fixed the same way (kernel gate). `crash.enable` — already kernel-consistent (`handlersArmed() && isInstalled()` refuses "already armed"; result read back via `handlersArmed()`), untouched. `crash.list_reports` — read-only, reports both facts with `agree`, untouched. `crash.upload_report` — refuses unconditionally by design, untouched.
- **Submit check (final).** `python3 .../submit_check.py <worktree> new-p10-31-port` → EXIT 0, `RESULT: PASS - submit` (submit-check-2.log); `feature_check.py` re-run post-commit → EXIT 0, `RESULT: PASS` (feature-check-2.log).

## Other findings

None.

FIXED

# Cluster new-p9-397: SafeStart reports a clean previous run when it is not installed

**Verdict: FIXED** (branch `bugs/qwen-new-p9-397`, CachyOS toolchain). The defect is present on this branch's HEAD, so this is not ALREADY-FIXED.

## Decision: REAL

The finding is real on this branch, and it is a contract violation, not a matter of taste.

- The contract is explicit: `include/SafeStart.h:180-183` — "Returns false when the directory does not exist, in which case nothing is installed and **every predicate below is false**". `previousRunExitedCleanly()` is declared below `install()` (`include/SafeStart.h:223`).
- The code contradicted it. Before this fix `src/core/SafeStart.cpp:451-462` was:

  ```cpp
  const State& s = state();
  if (!s.sessionBegun) { return !markerExists(); }
  return !s.previousRunMarkerFound;
  ```

  Not installed means `s.installed == false`, so `fileInDirectory()` (`src/core/SafeStart.cpp:119-124`) returns `""`, `markerPath()` is empty, `pathExists("")` is `false` (`src/core/SafeStart.cpp:126-130`) and `markerExists()` is `false`. The predicate therefore returned **true**: "the previous run exited cleanly" with no marker location to check. That is exactly the finding's `when`.
- The module's own failure rule says the same thing independently: `src/core/SafeStart.cpp:20-24` — "a missing, unreadable, corrupt or partly-malformed marker must degrade to 'the previous run did not exit cleanly' - which is the SAFE reading". A module with no working directory is the extreme case of a marker it cannot read.
- Reproduced before the fix: `SafeStartTest::uninstalledModuleDoesNotReportThePreviousRunClean()` failed with `'!previousRunExitedCleanly()' returned FALSE` (`logs/test-red-1.log`, line 1018).

The same question was asked in an earlier accepted cluster (4398), which pinned the opposite answer in one assertion of `failedInstallLeavesNoStaleSessionSnapshot()`: it asserted `previousRunExitedCleanly()` **true** after a failed install ("the stale snapshot must not answer"). That assertion encoded the defect rather than the contract. It is **not deleted or weakened**: the stale-snapshot proof now runs through a fresh successful install into an untouched directory (whose disk, and not the crashed session's latch, must answer), which still fails without cluster 4398's `sessionBegun` reset — see "Regression tests" below.

## Fix (smallest correct change, at the cause)

`src/core/SafeStart.cpp:451-472` — the predicate itself, so every caller (engine and wire) gets the contract value from one place:

```cpp
const State& s = state();
if (!s.installed)
{
    // No working directory, so no marker location: there is no file whose
    // absence could mean "the previous run exited cleanly". ...
    return false;
}
if (!s.sessionBegun) { return !markerExists(); }
return !s.previousRunMarkerFound;
```

`include/SafeStart.h:218-223` — the predicate's own doc comment now says it is false when `install()` has not succeeded, next to the `install()` sentence it implements.

Nothing else changed: no control command, no schema property (it stays `boolean`), no `commands_snapshot.json` change, no undo step (none of this is project state), no load-path change (`shouldSkipPluginInstance()` untouched).

## Test matrix (confirmed present before editing)

| Path | Case | Where it is proven |
|---|---|---|
| normal | installed, no marker → `true` (clean predecessor, disk answer) | `SafeStartTest::previousRunStatusSurvivesThisSessionsMarker` (green) |
| failure | failed install, nonexistent directory → `false` | new `SafeStartTest::uninstalledModuleDoesNotReportThePreviousRunClean` |
| failure | failed install, empty directory name (the other route into `install()`) → `false` | same new test |
| reconfiguration | crashed session, failed reinstall, then a fresh install into a clean directory → that directory's disk answers (`true`), the old latch does not | `SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot` (updated) |
| exhaustion | none: the predicate reads no bounded buffer; the marker's `kMaxMarkerBytes`/`kMaxProjectPathBytes` caps are untouched | unchanged code, `boundsTheMarkerCannotExceedItsCap` green |
| audio thread | unreachable: the predicate has no audio-path caller (calls: `src/core/ControlCommandsSafeStart.cpp:217` and the display key `src/gui/CommandLists.cpp:192`); the fix adds one bool test, no allocation, lock or I/O | header, `include/SafeStart.h:57-58`: GUI thread only |
| platforms | pure C++/Qt, no POSIX in the new test; it is outside every `#ifndef Q_OS_WIN` block, so it runs on Windows too | `tests/src/core/SafeStartTest.cpp:1007-1027` |

No prerequisite was missing.

## Regression tests (`tests/src/core/SafeStartTest.cpp`)

- **New** `uninstalledModuleDoesNotReportThePreviousRunClean()` (`:1007`): fails install into a nonexistent directory, asserts `!isInstalled()`, `markerPath().empty()`, `!markerExists()` and `!previousRunExitedCleanly()`; repeats the assertion after `install("")`.
- **Updated** `failedInstallLeavesNoStaleSessionSnapshot()` (`:964`, assertions at `:989-997`): now asserts the contract (`!previousRunExitedCleanly()` while uninstalled) **and** keeps cluster 4398's proof by installing into a fresh `QTemporaryDir` and asserting `previousRunExitedCleanly()` there. With the old assertion removed and nothing else, the 4398 fix would still be caught by the fresh-install assertion: without the `sessionBegun` reset, the crashed session's latch would answer `false` there.

Determinism: `QTemporaryDir` paths only, no clock read, no sleep, no thread, no fork; the value asserted is a latched bool in the module's own state. The file's pre-existing POSIX crash-child slots are untouched.

## Commands and EXIT codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-397.r1/logs`)

| Step | Command (from the worktree root unless noted) | EXIT |
|---|---|---:|
| RED build | `cmake --build build --target SafeStartTest -j2 > logs/build-red-1.log 2>&1` | 0 |
| **RED, unfixed code** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-red-1.log 2>&1` | **8** |
| GREEN build (header changed, all includers) | `cmake --build build --target zene SafeStartTest SafeStartLoadPathTest SafeStartPromptTest PluginQuarantineMenuTest ControlSuccessPathsTest -j2 > logs/build-green-1.log 2>&1` | 0 |
| **GREEN** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-green-1.log 2>&1` | **0** (1/1) |
| New test alone | `cd build/tests && ./SafeStartTest uninstalledModuleDoesNotReportThePreviousRunClean > logs/test-green-2-newslot.log 2>&1` | 0 (`PASS`) |
| Updated 4398 test alone | `cd build/tests && ./SafeStartTest failedInstallLeavesNoStaleSessionSnapshot >> logs/test-green-2-newslot.log 2>&1` | 0 (`PASS`) |
| Family | `cd build/tests && ctest -R '^(SafeStartTest\|SafeStartLoadPathTest\|SafeStartPromptTest\|PluginQuarantineMenuTest\|ControlSuccessPathsTest)$' --output-on-failure > logs/test-green-3-family.log 2>&1` | 8 (4/5; see below) |
| Wire path, real app | `cd build/tests && ctest -R '^ControlSafeStartPrompt$' --output-on-failure > logs/test-green-4-wire.log 2>&1` | 0 |
| 4b save patch | `git diff -- src/core/SafeStart.cpp include/SafeStart.h > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild reverted | `cmake --build build --target zene SafeStartTest ControlSuccessPathsTest -j2 > logs/build-revert-1.log 2>&1` | 0 |
| **4b RED, reverted code** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-revert-red-1.log 2>&1` | **8** |
| 4b environment control, reverted code | `cd build/tests && ctest -R '^ControlSuccessPathsTest$' --output-on-failure > logs/test-revert-csp-1.log 2>&1` | 8 |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b rebuild re-applied | `cmake --build build --target zene SafeStartTest ControlSuccessPathsTest -j2 > logs/build-reapply-1.log 2>&1` | 0 |
| **4b GREEN, re-applied** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-reapply-green-1.log 2>&1` | **0** |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1` | **0** |

The step-4b exit codes are also in `logs/patch-reversal-summary.log` (`PATCH_SAVE_EXIT=0`, `PATCH_REVERT_EXIT=0`, `BUILD_REVERT_EXIT=0`, `TEST_REVERT_RED_EXIT=8`, `TEST_REVERT_CSP_EXIT=8`, `PATCH_REAPPLY_EXIT=0`, `BUILD_REAPPLY_EXIT=0`, `TEST_REAPPLY_GREEN_EXIT=0`).

RED output (`logs/test-red-1.log`):

```
FAIL!  : SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot() '!previousRunExitedCleanly()' returned FALSE. (with no working directory there is no marker to read, so the previous run is not reported clean)
   Loc: [../../tests/src/core/SafeStartTest.cpp(989)]
FAIL!  : SafeStartTest::uninstalledModuleDoesNotReportThePreviousRunClean() '!previousRunExitedCleanly()' returned FALSE. (an empty marker path is not a clean previous run: the answer must be the safe reading)
   Loc: [../../tests/src/core/SafeStartTest.cpp(1018)]
Totals: 20 passed, 2 failed, 0 skipped, 0 blacklisted
```

GREEN output (`logs/test-green-1.log`): `1/1 Test #131: SafeStartTest ... Passed`, `100% tests passed out of 1`, and the direct slot runs in `logs/test-green-2-newslot.log` show `PASS : SafeStartTest::uninstalledModuleDoesNotReportThePreviousRunClean()` and `PASS : SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot()`.

## The one family failure is this sandbox, not the fix

`ControlSuccessPathsTest` fails in this environment on three slots that write under `~/Documents/Zene Studio` (`controllerFeedbackTakeoverAndTemplates`, `failedBuiltInDocumentKeepsCurrentSession`, `failedBuiltInDocumentSaveKeepsCurrentSession`). Proof it is not caused by this change:

- With the fix: `Totals: 15 passed, 3 failed` (`logs/test-green-3-family.log`).
- With the product fix reverted: `Totals: 15 passed, 3 failed`, the same three slots (`logs/test-revert-csp-1.log`).
- Root cause of the environment: `/home/kruzzzzy/Documents` is read-only in this session and `"Zene Studio"` does not exist there (`DOCS_READONLY`).

`SafeStartTest`, `SafeStartLoadPathTest`, `SafeStartPromptTest`, `PluginQuarantineMenuTest` and the wire test `ControlSafeStartPrompt` all pass.

## Gates: all PASS

```
feature-check kads-new-p9-397 (base 8e48d6bd3, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
FEATURE_CHECK_EXIT=0
```

Registration: no file was added and no inherited product file was changed. `src/core/SafeStart.cpp` is already in `tests/fork-sources.txt:2275`, and the fork-sources gate above passes. Both list files are untouched.

## Callers and siblings checked (definition of done item 3)

- `src/core/ControlCommandsSafeStart.cpp:217` — the only engine caller; it reports the module's own predicate, so the wire now says `false` with `installed: false`. The property stays `boolean` in the declared schema (`:269`), so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged (the canary does not move).
- `src/gui/CommandLists.cpp:192` — a display summary key only, no logic; its value is now the contract value when the module is not installed.
- `markerExists()` / `acknowledged()` (`src/core/SafeStart.cpp:447-449`) — already `false` when uninstalled, because the path they read is empty. `safeStartActive()` is `false` and `safeStartRunCount()` is `0` (cleared by `install()`'s `resetInstall` lambda, `src/core/SafeStart.cpp:304-307`). `skipEnabled()` returns the stored switch, not a fact about the disk, and the load-time predicate itself is gated on `installed`, so it is unaffected.
- Crash-reporter sibling with the same wire property name: `src/core/ControlCommandsCrash.cpp:257-259` derives it from `crashreporter::sessionMarkerExists()` (`src/core/CrashReporter.cpp:440-443`). That is a different module, not named by this finding, and it is left exactly as it was — see Other findings.
- Tests for the predicate: `previousRunStatusSurvivesThisSessionsMarker`, `clearingSafeStartDoesNotRewritePreviousRunHistory`, `failedInstallLeavesNoStaleSessionSnapshot` — all green, and their assertions are unchanged except the one defect-encoding line described above.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R logs/fix.patch` → `PATCH_REVERT_EXIT=0`; rebuild → `BUILD_REVERT_EXIT=0`; `ctest -R '^SafeStartTest$'` → `TEST_REVERT_RED_EXIT=8` with both assertions failing (`logs/test-revert-red-1.log`). `git apply logs/fix.patch` → `PATCH_REAPPLY_EXIT=0`; rebuild → `BUILD_REAPPLY_EXIT=0`; same command → `TEST_REAPPLY_GREEN_EXIT=0` (`logs/test-reapply-green-1.log`). Before the fix at all: `TEST_RED_EXIT=8` (`logs/test-red-1.log`).
- **The test is deterministic.** No wall clock (no `::time`, no `QDateTime`), no sleep, no thread, no fork in the new test; it drives `install()` with `QTemporaryDir` paths it owns and reads a latched bool. The seam it relies on is the module's own `install()` failure path; nothing is injected from outside.
- **The fix is at the cause and complete.** One guard inside `previousRunExitedCleanly()`, the function the contract names, so both the engine API and `safestart.get_state` get it; the declaration's doc comment was updated with it; every caller and sibling above was read and stays consistent; no schema or snapshot change.
- **No collateral damage.** The module is files outside the project and one session switch; nothing here is project state, so old projects and saved data are untouched (no `ProjectJournal` row, no save/load code changed). `shouldSkipPluginInstance()` — the load path — is unchanged, and `SafeStartLoadPathTest` is green. No limit or check was added. The one existing assertion that changed now asserts the documented contract instead of the defect, and it keeps cluster 4398's proof through a fresh install whose failure mode was verified by reasoning about the `sessionBegun` reset (the assertion would read `false` there without it).
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict, so this item does not apply; the code evidence for REAL is cited above.

## Other findings (not fixed here)

- `crash.get_state` reports `previous_run_exited_cleanly: true` when the crash reporter is not installed, because `sessionMarkerExists()` is `!s_dir.empty() && ...` (`src/core/CrashReporter.cpp:440-443`) and `src/core/ControlCommandsCrash.cpp:259` negates it. Same shape as this finding, different module and command family, and its header was not read for a matching contract; out of scope.
- `ControlSuccessPathsTest` cannot run in this sandbox (writes under `~/Documents/Zene Studio`); see above. It is environment-limited, not red on the branch.
- After a failed install, `crashSuspect()` still answers from the pre-install latch (`src/core/SafeStart.cpp:540`), because `resetInstall()` deliberately keeps the previous-run record. That is documented history ("the previous-run record (lastSession) is history and stays"), but whether the *offer* should be made while uninstalled is a separate design question, not part of this finding.

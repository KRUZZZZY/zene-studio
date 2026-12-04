FIXED

# Cluster new-p9-397: SafeStart reports a clean previous run when it is not installed

**Verdict: FIXED** (branch `bugs/qwen-new-p9-397`, CachyOS toolchain; round 2, after the round-1 send-back).

Round 2 restores the failed-install session-reset coverage that round 1 broke, and corrects the round-1 report's claim about it. The product fix for the finding itself is unchanged from round 1 and is re-proven here.

## Decision: REAL

- Contract: `include/SafeStart.h:180-183` — "Returns false when the directory does not exist, in which case nothing is installed and **every predicate below is false**". `previousRunExitedCleanly()` is declared at `include/SafeStart.h:223`.
- Before the fix, `src/core/SafeStart.cpp:451-462` answered `!markerExists()` before `beginSession()`. Not installed means `fileInDirectory()` (`src/core/SafeStart.cpp:119-124`) returns `""`, `markerPath()` is empty, `pathExists("")` is `false` (`src/core/SafeStart.cpp:126-130`), so the predicate returned **true**: a clean previous run with no marker location to check. Reproduced in round 1 (`runs/new-p9-397.r1/logs/test-red-1.log`) and re-proven in round 2 by reversing the product patch: `TEST_REVERT_RED_EXIT=8` with `'!previousRunExitedCleanly()' returned FALSE`.
- The module's own failure rule says the same: `src/core/SafeStart.cpp:23-25` — a marker it cannot read degrades to "the previous run did not exit cleanly".

## Fix (unchanged): one guard at the cause

`src/core/SafeStart.cpp:451-472`:

```cpp
const State& s = state();
if (!s.installed)
{
    // No working directory, so no marker location: ...
    return false;
}
if (!s.sessionBegun) { return !markerExists(); }
return !s.previousRunMarkerFound;
```

`include/SafeStart.h:218-223` documents the uninstalled answer on the declaration. No control command, no schema or snapshot change, no undo step, no load-path change.

## Round-2 correction: the round-1 claim was wrong, and the coverage is now real

Round 1 replaced the defect-encoding assertion in `SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot` and claimed that cluster 4398's failed-install `sessionBegun` reset was still caught by a follow-up successful install. **The reviewer's mutation check showed that claim is false**: `install()` calls `resetInstall()` on its success path too, so the successful reinstall reset the flag before the assertion, and the assertion could not distinguish "the failed install reset it" from "the success did not need to". I reproduced that mutation in this session (`TEST_MUTATION_EXIT=8` only after the round-2 change; see below).

Why no public predicate can show the reset: `State::sessionBegun` has exactly one reader, `previousRunExitedCleanly()`, and while the module is not installed that predicate is `false` for the `install()` contract whatever the flag says. Every path that sets `installed` back to `true` also resets the flag. So the flag itself is exposed through the module's existing test-seam pattern (`setActivePluginObserverForTests`):

- `include/SafeStart.h:256-265` — `bool sessionBegunForTests();`, documented as a test seam that reports the session-lifecycle flag.
- `src/core/SafeStart.cpp:540` — `bool sessionBegunForTests() { return state().sessionBegun; }` (a pure getter; no behaviour, no allocation, no lock, GUI thread only like the rest of the module).
- `tests/src/core/SafeStartTest.cpp:977` and `:993` — the coverage: `sessionBegunForTests()` is **true** after `beginSession()` over the crashed marker (precondition) and **false** after the failed install.

## Coverage proof for the failed-install reset (the reviewer's ask)

Mutation = the historical defect: `s.sessionBegun = false;` removed from `resetInstall()` and re-added on the success path only (`install()` sets it only after `s.installed = true;`). Recorded in `logs/mutation-session-reset.patch`. Results:

| Step | Command | EXIT |
|---|---|---:|
| Mutation saved | `git diff -- src/core/SafeStart.cpp > logs/mutation-session-reset.patch` | 0 |
| Build mutated | `cmake --build build --target zene SafeStartTest -j2 > logs/build-mutation-1.log 2>&1` | 0 |
| **Mutated run (must fail)** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-mutation-1.log 2>&1` | **8** |
| Restore reset | `cp logs/SafeStart.cpp.pre-mutation src/core/SafeStart.cpp` (sha256 compared before/after) | 0 |
| Build restored | `cmake --build build --target zene SafeStartTest -j2 > logs/build-2.log 2>&1` | 0 |
| **Restored run (must pass)** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-green-2.log 2>&1` | **0** |

The mutated run fails on exactly the new assertion and nothing else:

```
FAIL!  : SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot() '!sessionBegunForTests()' returned FALSE. (a failed install must drop the previous session's context, or the session that no longer exists answers)
   Loc: [../../tests/src/core/SafeStartTest.cpp(993)]
Totals: 21 passed, 1 failed, 0 skipped, 0 blacklisted
```

The restore was verified byte-identical: `pre-mutation.sha` and `post-restore.sha` both hold `fc47fb1b419e77baaa3e4649246e434aa1d6a220b17bfa976c99002da5d6ce51  src/core/SafeStart.cpp`. `git diff` after the restore contains only the intended round-2 hunks (seam + test).

## Bug-fix red/green, repeated (step 4b)

`fix.patch` is the round-1 product diff — the guard and its declaration comment — because reversing the seam as well would delete the test seam and the test would not compile. Everything else is untouched:

| Step | Command (from the worktree root unless noted) | EXIT |
|---|---|---:|
| Save patch | `git diff 8e48d6bd35..0064425107 -- src/core/SafeStart.cpp include/SafeStart.h > logs/fix.patch` | 0 |
| Revert | `git apply -R logs/fix.patch` | 0 |
| Rebuild reverted | `cmake --build build --target zene SafeStartTest -j2 > logs/build-revert-1.log 2>&1` | 0 |
| **RED, reverted code** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-revert-red-1.log 2>&1` | **8** |
| Re-apply | `git apply logs/fix.patch` | 0 |
| Rebuild re-applied | `cmake --build build --target zene SafeStartTest -j2 > logs/build-reapply-1.log 2>&1` | 0 |
| **GREEN, re-applied** | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-reapply-green-1.log 2>&1` | **0** |
| Tree restored | `sha256sum -c logs/pre-reversal.sha` (`src/core/SafeStart.cpp: OK`, `include/SafeStart.h: OK`) | 0 |

RED output (`logs/test-revert-red-1.log`):

```
FAIL!  : SafeStartTest::failedInstallLeavesNoStaleSessionSnapshot() '!previousRunExitedCleanly()' returned FALSE. (with no working directory there is no marker to read, so the previous run is not reported clean)
FAIL!  : SafeStartTest::uninstalledModuleDoesNotReportThePreviousRunClean() '!previousRunExitedCleanly()' returned FALSE. (an empty marker path is not a clean previous run: the answer must be the safe reading)
Totals: 20 passed, 2 failed
```

## Regression tests (`tests/src/core/SafeStartTest.cpp`)

- **New (round 1, unchanged)** `uninstalledModuleDoesNotReportThePreviousRunClean()` (`:1017`): fails `install()` into a nonexistent directory and with `install("")`, then asserts `!isInstalled()`, `markerPath().empty()`, `!markerExists()` and `!previousRunExitedCleanly()`.
- **Updated (round 2)** `failedInstallLeavesNoStaleSessionSnapshot()` (`:964`): crashed marker, `beginSession()`, failed `install()`, then (a) `sessionBegunForTests()` false — the failed-install reset, the assertion that fails under the mutation; (b) `!previousRunExitedCleanly()` — the uninstalled contract; (c) a fresh `install()` into a clean `QTemporaryDir` answers `previousRunExitedCleanly()` true, which now only pins the fresh-install disk answer (its message was corrected; it is not claimed as the 4398 proof).

Determinism: `QTemporaryDir` paths only, no clock, no sleep, no thread, no fork; the assertions read the module's own latched flags. No test in this change calls skip.

## Other runs (round 2)

| Step | Command | EXIT |
|---|---|---:|
| Build | `cmake --build build --target zene SafeStartTest -j2 > logs/build-1.log 2>&1` | 0 |
| GREEN | `cd build/tests && ctest -R '^SafeStartTest$' --output-on-failure > logs/test-green-1.log 2>&1` | 0 |
| Single slot | `cd build/tests && ./SafeStartTest failedInstallLeavesNoStaleSessionSnapshot > logs/test-green-1-slot.log 2>&1` | 0 |
| Family build | `cmake --build build --target zene SafeStartTest SafeStartLoadPathTest SafeStartPromptTest PluginQuarantineMenuTest ControlSuccessPathsTest -j2 > logs/build-3-family.log 2>&1` | 0 |
| Family | `cd build/tests && ctest -R '^(SafeStartTest\|SafeStartLoadPathTest\|SafeStartPromptTest\|PluginQuarantineMenuTest\|ControlSuccessPathsTest)$' --output-on-failure > logs/test-green-3-family.log 2>&1` | 8 (4/5) |
| Wire path, real app | `cd build/tests && ctest -R '^ControlSafeStartPrompt$' --output-on-failure > logs/test-green-4-wire.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1` | **0** |

The single family failure is the sandbox, not this change: `ControlSuccessPathsTest` fails the same three slots (`controllerFeedbackTakeoverAndTemplates`, `failedBuiltInDocumentKeepsCurrentSession`, `failedBuiltInDocumentSaveKeepsCurrentSession`) on writes under `~/Documents/Zene Studio`, which is read-only here and does not exist; round 1 recorded the identical 15 passed / 3 failed with the product fix reverted (`runs/new-p9-397.r1/logs/test-revert-csp-1.log`).

Gate table (`logs/gate-1-feature-check.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length — all PASS, `FEATURE_CHECK_EXIT=0`. No file was added, `src/core/SafeStart.cpp` is already in `tests/fork-sources.txt`, no inherited file changed, both registration lists untouched.

## Callers and siblings checked

- `src/core/ControlCommandsSafeStart.cpp:217` — the only engine caller of the predicate; reports the module's own value, so the wire says `false` with `installed: false`. The property stays `boolean` (`:269`), so `commands_snapshot.json` does not move.
- `src/gui/CommandLists.cpp:192` — display summary key only.
- `markerExists()`/`acknowledged()` — already false when uninstalled (empty path); `safeStartActive()`/`safeStartRunCount()` are cleared by `install()`'s reset; `skipEnabled()` is a stored switch, and `shouldSkipPluginInstance()` is gated on `installed`.
- `sessionBegunForTests()` — new, read-only, used by one test; it adds no state and cannot change a product path (the complexity and no-tautology gates pass with it).
- Crash sibling with the same wire property name (`src/core/ControlCommandsCrash.cpp:257-259` via `crashreporter::sessionMarkerExists()`, `src/core/CrashReporter.cpp:440-443`): different module, not named by this finding, left untouched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `fix.patch` saved/reverted/re-applied with exits 0; reverted `ctest` `TEST_REVERT_RED_EXIT=8` (the two contract assertions); restored `ctest` `TEST_REAPPLY_GREEN_EXIT=0`; working tree verified back byte-identical (`sha256sum -c` exit 0).
- **The test is deterministic.** No wall clock, sleep, thread or fork; `QTemporaryDir` paths it owns; the values are the module's latched flags, including the test seam `sessionBegunForTests()`.
- **The fix is at the cause and complete.** One guard in `previousRunExitedCleanly()`, the declaration comment beside it, every caller and sibling listed above, no schema/snapshot change.
- **No collateral damage.** The module is files outside the project, no project state, no save/load code touched; the load-time predicate is unchanged (`SafeStartLoadPathTest` green); no limit or check added. The round-1 test change was corrected rather than left as a weakened check: the failed-install reset is now detected (mutation run exit 8) instead of silently unobserved.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict.
- **Restore deterministic coverage for the failed-install session reset:** `failedInstallLeavesNoStaleSessionSnapshot` asserts `!sessionBegunForTests()` at `tests/src/core/SafeStartTest.cpp:993`. With failed installs retaining the flag (mutation, success-path-only reset) `TEST_MUTATION_EXIT=8` and the failing assertion is that one; with the reset restored `TEST_GREEN_2_EXIT=0`. The new uninstalled-state contract is retained and still proven by `uninstalledModuleDoesNotReportThePreviousRunClean` and the reverted-code RED above.
- **Round-1 claim:** withdrawn and corrected above; the fresh-install assertion is no longer claimed as the 4398 proof, and the proof now runs through the seam.
- **Untracked `Testing/Temporary` files:** they were ctest scratch (`CTestCostData.txt`, `LastTest.log`) written at the worktree root by an earlier `ctest` run there, not tracked and not part of this change. `git status --porcelain -uall` was empty when this round started (so they were ignored or already gone) and the directory is absent now; nothing was committed, and the worktree is clean.

## Other findings (not fixed here)

- `crash.get_state` reports `previous_run_exited_cleanly: true` when the crash reporter is not installed, because `sessionMarkerExists()` is `!s_dir.empty() && ...` and `src/core/ControlCommandsCrash.cpp:259` negates it. Same shape as this finding, different module and command family; out of scope.
- `ControlSuccessPathsTest` cannot run its three `~/Documents/Zene Studio` slots in this sandbox; environment-limited, identical with and without the product fix.
- After a failed install, `crashSuspect()` still answers from the pre-install latch (`src/core/SafeStart.cpp:542`), because `resetInstall()` deliberately keeps the previous-run record. Documented history, but whether the quarantine offer should be made while uninstalled is a separate design question.

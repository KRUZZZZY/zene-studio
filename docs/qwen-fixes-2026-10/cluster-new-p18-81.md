FIXED

# cluster new-p18-81 — Project version comparison can overflow on a negative version component

## Verdict and code evidence

The subtraction the finding names (historical `src/core/ProjectVersion.cpp:93`) is the prerelease
label comparison, `return numA - numB;`. Two facts decide the verdict.

1. The MAJOR/MINOR/PATCH comparison no longer subtracts. `src/core/ProjectVersion.cpp:142-144`
   calls `compareIdentifiers()`, defined at `:69-74` as `return (a > b) - (a < b);`. That helper
   came in with commit `cb727a5ec9` ("fix(version): report malformed MAJOR/MINOR/PATCH instead of
   reading them as 0 (cluster new-p10-308, round 2)"), which is an ancestor of this branch:
   `git merge-base --is-ancestor cb727a5ec9 HEAD` -> EXIT 0.
2. The finding's example input cannot reach those fields, before or after that commit. The
   constructor cuts the obligatory segment at the first `-` (`:88-89`), so `-2147483648.0.0` is
   `0.0.0` plus three prerelease labels, not a negative MAJOR. Probe output
   (`LOGS/probe-3-parse.log`, built from the tree before the change):

   ```
   '-2147483648.0.0': major=0 minor=0 patch=0 labels=3 valid=1
     vs 1.0.0: compare=-1
   ```

The same defect was still live one screen below, in the same function. Prerelease labels are
everything after the first `-` (`:89`) and keep leading whitespace; `QString::toInt` skips leading
whitespace and accepts a sign, so `" -2147483648"` is `INT_MIN`
(`LOGS/probe-1-toint.log`: `[ -2147483648] ok=1 v=-2147483648`). The semver guard at `:168-169`
tests `labelA.startsWith("-")` on the untrimmed label, so that label counts as numeric, and `:172-175`
subtracted it from `INT_MAX`. Signed overflow is undefined behaviour
(https://en.cppreference.com/w/cpp/language/operator_arithmetic#Overflows); the build here returned
the wrapped difference, so the smaller version sorted above the bigger one. Probe from the tree
before the change (`LOGS/probe-2-compare.log`):

```
low.labels=2
compare(low,high)=1
low<high=0 low>high=1
```

So the finding's mechanism is real ("the comparison subtracts parsed `int` values", reachable with a
negative component), its example and line are stale: the component subtraction was already handled
by `new-p10-308`, and the live instance was the label comparison. The fix is at that cause:
`src/core/ProjectVersion.cpp:175` now returns `compareIdentifiers(numA, numB)`, the same helper the
components use. For values that fit in an `int` the returned sign is identical; the magnitude was
never part of the contract (every caller goes through the operators in
`include/ProjectVersion.h:78-83`, which compare the result with 0).

## Regression test

`tests/src/core/ProjectVersionTest.cpp:171-190`, slot
`ProjectVersionTest::negativeComponentComparisonDoesNotOverflow`. Deterministic: four comparisons of
literal version strings, no clock, no threads, no sleeps. It fails on the unfixed code at the first
assertion (`'lowest < highest' returned FALSE`, the wrapped `+1`), and passes with the fix.

## Test matrix

| path | case | result |
|---|---|---|
| normal | existing prerelease ordering (`beta.2 < beta.11`, `alpha.-1 > alpha.1`, `1.2.2.42` upgrades) | `ProjectVersionTest`, all pass |
| failure (the fix) | `INT_MIN` label vs `INT_MAX` label, both directions | new slot, RED 8 / GREEN 0 |
| boundary | the two extreme `int` values themselves; `-2147483648.0.0` (reported input, parsed as labels) | new slot, pass |
| reconfiguration | `CompareType::Release` (limit 3, labels not compared) still equals `1.0.0`; default `All` compares labels | new slot, pass |
| exhaustion | no resource path: parsing is bounded by the version string; label counts are the string's own sections | n/a |
| audio thread | `ProjectVersion` is used only on the file-load path (`DataFile.cpp:3041-3046`), theme/config (`ConfigManager.cpp:190-193`) and `UpdateCheck.cpp:81`; nothing in a process/render function | n/a |
| platforms | no new API: `QString::toInt`, `std::numeric_limits`; no Qt-6-only call, no `std::filesystem`, no Windows macros | builds with the same code paths |

## Commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-81.r1/logs`
`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p18-81`

| # | command | exit | log |
|---|---|---|---|
| 1 | `cd WT && cmake --build build --target ProjectVersionTest -j4 > LOGS/build-1.log 2>&1` | `BUILD_EXIT=0` | build-1.log |
| 2 | `cd WT/build/tests && ctest -R ProjectVersionTest --output-on-failure > LOGS/test-2-red.log 2>&1` | `TEST_EXIT=8` | test-2-red.log (`FAIL! ... 'lowest < highest' returned FALSE`) |
| 3 | `cd WT && cmake --build build --target ProjectVersionTest zene -j4 > LOGS/build-2.log 2>&1` | `BUILD_EXIT=0` | build-2.log |
| 4 | `cd WT && cmake --build build --target DataFileFormatTest DataFileSaveIntegrityTest UpdateCheckTest -j4 > LOGS/build-3-family.log 2>&1` | `BUILD_EXIT=0` | build-3-family.log |
| 5 | `cd WT/build/tests && ctest -R "ProjectVersionTest|DataFileFormatTest|DataFileSaveIntegrityTest|UpdateCheckTest" --output-on-failure > LOGS/test-4-green-family.log 2>&1` | `TEST_EXIT=0` (4/4) | test-4-green-family.log |
| 6 | `cd WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gates-1.log 2>&1` | `GATES_EXIT=0`, `RESULT: PASS` | gates-1.log |

Step 4b, all of it in `LOGS/step4b.log` (one line per exit code):

```
git diff -- src/core/ProjectVersion.cpp > LOGS/fix.patch                     DIFF_EXIT=0
git apply -R LOGS/fix.patch                                                  REVERT_EXIT=0
cmake --build build --target ProjectVersionTest -j4                          BUILD_REVERTED_EXIT=0
cd build/tests && ctest -R ProjectVersionTest --output-on-failure            TEST_REVERTED_EXIT=8
git apply LOGS/fix.patch                                                     RESTORE_EXIT=0
cmake --build build --target ProjectVersionTest zene -j4                     BUILD_RESTORED_EXIT=0
cd build/tests && ctest -R ProjectVersionTest --output-on-failure            TEST_RESTORED_EXIT=0
```

The reversed run's failure is in `LOGS/test-7-reverted.log`:
`FAIL! : ProjectVersionTest::negativeComponentComparisonDoesNotOverflow() 'lowest < highest' returned FALSE.`
The restored run (`LOGS/test-8-restored.log`) is `1/1 Test #222: ProjectVersionTest ... Passed`,
`100% tests passed out of 1`.

## Collateral checks

- The returned magnitude of `ProjectVersion::compare` is not used: the only callers are the inline
  operators (`include/ProjectVersion.h:78-83`), `DataFile::legacyFileVersion()`
  (`src/core/DataFile.cpp:3046`, `std::upper_bound` over `operator<`) and
  `ConfigManager.cpp:190-193` (`!=`). All consume the sign.
- Labels whose values fit in an `int` compare exactly as before (`(a > b) - (a < b)` has the same
  sign as `a - b`); only the overflowing pairs change, and those had no defined result.
- Old projects: `DataFileFormatTest` and `DataFileSaveIntegrityTest` pass (row 5), as does the whole
  `ProjectVersionTest` file, including the existing upgrade-order, malformed and oversized cases.
- The `startsWith("-")` guard is unchanged, so no label changes classification; a
  whitespace-prefixed negative label is still "numeric" and now orders correctly instead of
  overflowing.

## Registration

`src/core/ProjectVersion.cpp` and `tests/src/core/ProjectVersionTest.cpp` are inherited files. Both
were already listed in `tests/upstream-modifications.txt`; the entry for the product file gains a
`cluster new-p18-81` sentence naming the label comparison and the regression, in the same commit as
the fix. No new file is added, so `tests/fork-sources.txt` is unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `TEST_REVERTED_EXIT=8` (`LOGS/test-7-reverted.log`, `FAIL! ... 'lowest < highest' returned FALSE`).
  Restored: `TEST_RESTORED_EXIT=0` (`LOGS/test-8-restored.log`, `1/1 Passed`). Both after a rebuild
  (`BUILD_REVERTED_EXIT=0`, `BUILD_RESTORED_EXIT=0`); `LOGS/step4b.log` holds all seven exit codes.
- **The test is deterministic.** It parses four literal version strings and compares them; no
  wall-clock, no sleeps, no threads, no fixture files, no injected timestamps are needed because the
  function is a pure string-to-order mapping. The values `-2147483648` / `2147483647` are the
  extremes of the parsed type, chosen as inputs, not measured.
- **The fix is at the cause and complete.** The cause is "two parsed `int`s compared by
  subtraction". Siblings checked: the MAJOR/MINOR/PATCH comparisons (`:142-144`) already use
  `compareIdentifiers`; the label loop (`:172-175`) is the instance fixed here; the other two
  subtractions in the function (`:155`, `:181`) are `QStringList` sizes, not parsed integers, and
  cannot leave the `int` range for a version string. Callers of `compare` were checked (list above)
  and all use the sign only.
- **No collateral damage.** The change alters only the result of two numeric labels whose difference
  does not fit in an `int` (previously UB); in-range pairs keep their sign, the label classification
  is untouched, and the family run `ProjectVersionTest|DataFileFormatTest|DataFileSaveIntegrityTest|UpdateCheckTest`
  passes 4/4 (`TEST_EXIT=0`). No limit or rejection was added, so no other caller can be refused.
- **Verdict evidence.** This is FIXED, not ALREADY-FIXED or FALSE-POSITIVE: the reported component
  subtraction is already safe (`:142-144`, commit `cb727a5ec9`, ancestor check EXIT 0) and the
  reported input is not a negative MAJOR (`LOGS/probe-3-parse.log`), while the same defect was live
  at `:175` and is reproduced in `LOGS/probe-2-compare.log` (`compare(low,high)=1`) and by the
  regression test's RED run.

## Other findings

- The `startsWith("-")` guard at `:168-169` tests the raw label, while `parseIdentifier` trims, so
  `" -2147483648"` is "numeric" and `"-2147483648"` is not. The ordering is now correct in both
  cases, but the classification asymmetry is a separate (non-overflow) inconsistency; left alone to
  keep this fix to the reported defect.
- `const int commonLabels = std::min(aLabels.size(), bLabels.size());` (`:152`) narrows Qt 6's
  `qsizetype` to `int`. It cannot overflow for a version string that fits in memory; noted only
  because it is the same kind of implicit narrowing.

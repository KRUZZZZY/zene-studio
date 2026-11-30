FIXED

# Cluster new-p17-162 - A partial script-file read can be executed as a successful run

**Verdict: FIXED** (the finding is REAL, and the fix is in `include/ScriptEngine.h`).

The finding's line number moved: `runFile()` no longer reads the file itself (cluster
new-p14-292 replaced the `readAll()` with the bounded reader), so the read now lives in
`include/ScriptEngine.h` and `runFile()` is at `src/core/ScriptEngine.cpp:333`.

## Evidence that the bug was real

- `src/core/ScriptEngine.cpp:333-339`: `runFile()` returns `RunResult::ScriptError` only
  when `readScriptSource(path, MaxScriptSourceBytes, source, error)` returns false; any
  other outcome is treated as a complete script and is handed to the worker to run.
- Before this change, `include/ScriptEngine.h:118-141` read the file in 64 KiB chunks and
  ended the loop on `chunk.isEmpty()`. That is also what a FAILED read returns: nothing
  looked at `QFile::error()`, and nothing compared the bytes read with the file's size. A
  read that errors mid-file therefore handed `runFile()` a syntactically complete PREFIX,
  which ran and could report `Ok`, silently skipping the rest of the script exactly as the
  finding says.
- Two of the finding's premises are confirmed by running the unfixed code (logs
  `test-1-red-seam.log`, `test-5-red-guard-disabled.log`): the reader returned `true` for a
  device that stopped 37 bytes into a 73-byte script (`partial script read accepted: true`),
  and `runFile("/proc/self/mem")` - a file whose reads fail with EIO - was reported as
  `VersionError` ("has no '--! zene-api <major>.<minor>' header") instead of a read error.

## The fix (at the cause, one code path)

`include/ScriptEngine.h`:

- `readScriptSource(QFile&, path, limit, source, error)` (`:126`) is the reader, split out
  of the path version so the same code runs for a real `QFile` and for a test device; the
  path version (`:175`) opens the file, keeps its size-before-read refusal verbatim, and
  delegates at `:195`. There is one read loop, not two.
- After the loop, `:152` refuses the read unless it reached the end of the file:
  `scriptSourceReadIncomplete()` (`:92`) is
  `file.error() != QFileDevice::NoError || (size > 0 && bytes.size() < size)`.
  The two arms cover the two shapes of the defect: a device that reports the error, and a
  device that stops short of the size it announced (which is what a filesystem or network
  share with a stale/unreported error state looks like).
- `incompleteScriptSourceMessage()` (`:101`) says which: `cannot read script '%1': %2` for a
  reported error, `script '%1' is incomplete: %2 of %3 bytes read` for a short read.
- `source` is NOT assigned on refusal, so no prefix can reach Lua.
- Unchanged on purpose: the "cannot open script" and both "too large" messages, the
  size-before-read refusal, the bounded read, and `runFile()`'s own logic.

Callers (checked, all already treat a non-`Ok` result as a failure, none reads `source`):

- `src/core/ControlCommandsScript.cpp:224` (`script.run`) and its failure branch at
  `:339-352`: the refusal arrives as a `ControlResult::failure` carrying the message, and
  the pre-error edits stay one undo step.
- `src/core/main.cpp:1645-1656`: the headless `--script` path prints `lua: <error>` and sets
  `EXIT_FAILURE`; a partial script no longer exits successfully.

## Test matrix

| Path | Case | Test | Result |
|---|---|---|---|
| normal | a whole script file still runs (`small.lua`, 2 MiB comment script) | `ScriptEngineTest::testScriptFileAboveTheSourceLimitIsRefused` | PASS (`test-9-final-family.log`) |
| failure | a read that stops at 37 of 73 bytes is refused, no source handed over | `ScriptEngineTest::testScriptFileWithPartialReadIsRefused` | RED then PASS |
| failure | a read that reports an error and cannot report a size is refused as a read error | `ScriptEngineTest::testScriptFileWithReadErrorIsNotRun` | RED then PASS |
| exhaustion | file above the source limit still refused before reading; over-limit stream still cut off | `ScriptEngineTest::testScriptFileAboveTheSourceLimitIsRefused` | PASS |
| reconfiguration | no setting feeds the reader (`runFile()` passes the fixed `MaxScriptSourceBytes`) | - | n/a |
| audio thread | the reader runs on the calling `runFile()` thread, never in a render/process path; no allocation, lock, wait or logging added anywhere on the audio path | - | n/a |
| platforms | Qt 5/6 APIs only (`QFile::read`, `QFileDevice::error()/errorString()`, `qBound`, `qMin`); the `/proc/self/mem` case is guarded by `QFileInfo::exists` so it compiles and passes where the device is absent | - | - |

The two deterministic seams: a `QFile` subclass (`PartialReadScriptFile`,
`tests/src/core/ScriptEngineTest.cpp:88-118`) that serves a prefix and then fails its read,
and the real `/proc/self/mem` device (size 0, every read EIO). No sleeps, no wall clock, no
threads, no real failing filesystem.

## Verification record

Log folder `R=/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-162.r1/logs`;
worktree `W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-162`.

| Check | Exact command | Exit |
|---|---|---:|
| RED, seam only (reader split out, no guard) | `cmake --build build --target ScriptEngineTest -j4 > $R/build-1-red-seam.log 2>&1` then, from `$W/build/tests`, `ctest -R ScriptEngineTest --output-on-failure > $R/test-1-red-seam.log 2>&1` | build 0, test 8 |
| RED baseline cleaned (the same run also had one unrelated failure: no plugin module was built in this tree) | `cmake --build build --target tripleoscillator -j4 > $R/build-2-plugin-tripleoscillator.log 2>&1` then the same ctest | 0, test 8 - `Totals: 30 passed, 2 failed`, the two failures being exactly `testScriptFileWithPartialReadIsRefused` (`partial script read accepted: true`) and `testScriptFileWithReadErrorIsNotRun` (result 2, expected 1) - `$R/test-2-red-seam-with-plugin.log` |
| GREEN | `cmake --build build --target ScriptEngineTest zene -j4 > $R/build-3-green.log 2>&1` | 0 |
| GREEN test run | from `$W/build/tests`: `ctest -R ScriptEngineTest --output-on-failure > $R/test-3-green.log 2>&1` | 0 - 1/1 passed |
| GREEN, the two tests verbosely | from `$W/build/tests`: `./ScriptEngineTest testScriptFileWithPartialReadIsRefused testScriptFileWithReadErrorIsNotRun > $R/test-4-green-newtests.log 2>&1` | 0 - `Totals: 4 passed, 0 failed`; messages `...is incomplete: 37 of 73 bytes read` and `cannot read script '/proc/self/mem': Input/output error` |
| RED, guard reverted (behaviour only, seam kept) | the guard line set to `if (false && scriptSourceReadIncomplete(...))`, `cmake --build build --target ScriptEngineTest -j4 > $R/build-4-red-guard-disabled.log 2>&1`, then `./ScriptEngineTest testScriptFileWithPartialReadIsRefused testScriptFileWithReadErrorIsNotRun > $R/test-5-red-guard-disabled.log 2>&1` | build 0, test 2 - `Totals: 2 passed, 2 failed`, `'!read' returned FALSE` |
| RED, reproducible command (the manifest's `red_command`) | `sed -i 's/^\\tif (scriptSourceReadIncomplete(file, size, bytes))$/\\tif (false \\&\\& scriptSourceReadIncomplete(file, size, bytes))/' include/ScriptEngine.h` (1 file changed, 1 insertion, 1 deletion), `cmake --build build --target ScriptEngineTest -j4`, then from `$W/build/tests` `./ScriptEngineTest testScriptFileWithPartialReadIsRefused testScriptFileWithReadErrorIsNotRun > $R/10-red-sed.log 2>&1` | build 0, test 2 - `Totals: 2 passed, 2 failed` |
| GREEN, reproducible command (the manifest's `green_command`) | `sed -i 's/^\\tif (false \\&\\& scriptSourceReadIncomplete(file, size, bytes))$/\\tif (scriptSourceReadIncomplete(file, size, bytes))/' include/ScriptEngine.h`, `cmake --build build --target ScriptEngineTest -j4`, then the same two-test run > `$R/11-green-sed.log 2>&1` | build 0, test 0 - `Totals: 4 passed, 0 failed`; `git status --porcelain` empty afterwards |
| 4b, product patch reverted | `git diff -- include/ScriptEngine.h > $R/fix.patch` then `git apply -R $R/fix.patch` (`$R/4b-revert.log`) | 0, 0 |
| 4b, rebuild without the product change | `cmake --build build --target ScriptEngineTest -j4 > $R/build-5-red-reverted.log 2>&1` | 2 - the test cannot compile without the reader seam (`no matching function ... readScriptSource`) |
| 4b, run without the product change | `./ScriptEngineTest testScriptFileWithPartialReadIsRefused testScriptFileWithReadErrorIsNotRun > $R/test-6-red-reverted.log 2>&1` (same no-guard binary as the row above; the rebuilt one does not exist) | 2 - `Totals: 2 passed, 2 failed` |
| 4b, fix restored | `git apply $R/fix.patch` (`$R/4b-reapply.log`) then `cmake --build build --target ScriptEngineTest -j4 > $R/build-6-green-restored.log 2>&1` | 0, 0 |
| 4b, run with the fix restored | same two-test run > `$R/test-7-green-restored.log` | 0 - `Totals: 4 passed, 0 failed` |
| header rebuild (every target that includes the changed header) | `for t in zene ScriptEngineTest ScriptBindingsTest ScriptCommandBridgeTest ScriptDawBindingTest ControlAutomationScriptTest ScriptDawModelRegistrationTest ScriptDawEffectsTest ScriptMemoryBudgetTest ScriptImportTest ScriptDawPairReservationTest; do cmake --build build --target "$t" -j4; done > $R/build-8-targets-including-header.log 2>&1` | 0 for all eleven (`$R/build-8-targets-including-header.log`); these are every target present in this build tree that includes the header |
| family | from `$W/build/tests`: `ctest -R ScriptEngineTest --output-on-failure > $R/test-9-final-family.log 2>&1` | 0 - 1/1 passed |
| wider sweep | from `$W/build/tests`: `ctest -R "Script" -j2 --output-on-failure > $R/test-8-family-script.log 2>&1` | 8 - 10 of 17 passed; the 7 red are six `Not Run` (binaries never built in this tree) and `ScriptMemoryBudgetTest`, proven pre-existing below |
| `ScriptMemoryBudgetTest` without the product change | `git apply -R $R/fix.patch` (0), `cmake --build build --target ScriptMemoryBudgetTest -j4` (0), `./ScriptMemoryBudgetTest > $R/9b-budget-test-without-fix.log 2>&1` | 1 - the same `aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` assertion, so it is not mine (memory overcommit on this box) |
| `ScriptMemoryBudgetTest` restored | `git apply $R/fix.patch` (0), `cmake --build build --target ScriptMemoryBudgetTest ScriptEngineTest zene -j4` (0) - `$R/9c-reapply.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W > $R/gates-1.log 2>&1` | 0 - `RESULT: PASS`, all eight rows PASS (`$R/gates-1.log`) |

Notes on the sequence: a full `cmake --build build` is refused by the build guard
(`bunny-guard: build a named target`, exit 97, `$R/build-7-all-targets.log`), so the eleven
targets that include the header were named individually. After the prescribed `git apply -R`
the test target does not compile, so the run recorded as "without the product change" is the
last binary built without the guard; the unambiguous runtime RED is the guard-only row
(`test-5-red-guard-disabled.log`, exit 2) with the exact final test text.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** FAIL: guard reverted, build 0 then `./ScriptEngineTest
  testScriptFileWithPartialReadIsRefused testScriptFileWithReadErrorIsNotRun` exit **2**
  (`Totals: 2 passed, 2 failed`, `partial script read accepted: true`,
  `$R/10-red-sed.log` and `$R/test-5-red-guard-disabled.log`); with the whole product patch
  reverted the target does not even compile (build exit **2**,
  `$R/build-5-red-reverted.log`) and the same run exits **2**
  (`$R/test-6-red-reverted.log`). PASS: exit **0**, `Totals: 4 passed, 0 failed`
  (`$R/11-green-sed.log`, `$R/test-7-green-restored.log`, `$R/test-4-green-newtests.log`),
  and the family `ctest -R ScriptEngineTest` exit **0** (`$R/test-9-final-family.log`).
- **The test is deterministic.** Two seams, no timing: `PartialReadScriptFile` (a `QFile`
  subclass overriding `readData`, serving a fixed prefix and then a failed read) and the real
  `/proc/self/mem` device whose reads always fail with EIO. No sleeps, no wall clock, no
  threads, no race; the only "environment" is the static existence check for that device.
- **Complete at the cause; callers and siblings checked.** One read loop, used by the one
  caller (`runFile`, `src/core/ScriptEngine.cpp:336`); its two callers
  (`ControlCommandsScript.cpp:224`, `main.cpp:1645`) already turn a non-`Ok` result into a
  failure and never read `source`. The sibling reader that feeds Lua `require`
  (`ScriptImport::readModule`, `src/core/ScriptImport.cpp:365-391`) has the same shape - see
  Other findings - and is deliberately not patched here (different subsystem, outside this
  finding, and it has no seam for a deterministic test).
- **No collateral damage.** The complete-file path is bit-for-bit the old path (same loop,
  same messages, same limits); the whole `ScriptEngineTest` file passes, including the
  oversized-file refusal, the 2 MiB comment script under a 1 MiB Lua budget and every script
  file in `data/scripts`, plus `ScriptBindingsTest`, `ScriptCommandBridgeTest`,
  `ScriptImportTest`, `ScriptDawBindingTest`, `ScriptDawModelRegistrationTest`,
  `ScriptDawPairReservationTest`, `ControlAutomationScriptTest` and the Qt5 integer-port
  check (`$R/test-8-family-script.log`). Nothing here touches saved data: no XML, no
  serialized field, no undo step, no control command (the `ControlCommandsSnapshot` canary
  is untouched). The extra check cannot reject a legitimate caller: a complete regular-file
  read has `error() == NoError` and `bytes.size() == size`, and the two other refusals
  (open, size) are unchanged.
- **The verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.** The unfixed reader is quoted
  above (`include/ScriptEngine.h:118-141` before the change) and was executed red.

## Other findings

- `src/core/ScriptImport.cpp:365-391` (`ScriptImport::readModule`, the Lua `require` path)
  has the SAME defect: `*source = file.read(MaxModuleBytes + 1)` with no `error()` and no
  completeness check, so a partial module read is loaded as a successful module. Not fixed
  here: it is a different subsystem from the finding, and it has no seam, so a fix there
  would ship without the regression test this job requires. Worth its own cluster.
- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails on
  this machine with or without this change (an "impossible" allocation succeeds - memory
  overcommit): `$R/9b-budget-test-without-fix.log`, exit 1.
- Six tests matching `-R Script` are `Not Run` because their binaries are not built in this
  build tree: `ControllerScriptTest`, `ScriptDawRemovalUndoTest`, `ScriptDawQueueFullTest`,
  `ScriptClockTest`, `ScriptStabilisationTest`, `ScriptBudgetActionTest`
  (`$R/test-8-family-script.log`). Also, no plugin module was built in this tree at the
  start, which made `ScriptEngineTest::testInstrumentParameterReadWrite` fail until
  `tripleoscillator` was built (`$R/build-2-plugin-tripleoscillator.log`).

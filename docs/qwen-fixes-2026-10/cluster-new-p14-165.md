FIXED

# Cluster new-p14-165 (BUG 9: a successful mastering report write leaves a stale error)

## Finding (historical `src/core/MasteringReport.cpp:166-191`, now `:182-201`)

`writeMasteringReport(job, path, error)` fills `*error` in its three failure branches and never cleared it on the path that returns `true`, so a caller that reuses one `QString` reads an earlier failure beside a successful return. The CLI's `master` action does reuse one sink: `src/core/main.cpp:1566` runs `job.run(&error)` and `src/core/main.cpp:1576` then calls `writeMasteringReport(job, masteringReportPath, &error)` with the same variable.

## Decision: REAL

- The pre-fix body (the product half of `logs/fix.patch`, which is `git diff -- src/core/MasteringReport.cpp include/MasteringReport.h`) resolves the sink, opens the file, and assigns `*error` only inside `if (!file.open(...))`, `if (file.write(...) != bytes.size())` and `if (!file.commit())`. The success path is a bare `return true;` - there is no assignment to `*error` anywhere that can clear a previous message.
- The intended contract is in `include/MasteringReport.h:93-97`: "False (with \p error filled) when the file cannot be written or is short. \p error may be nullptr." The sink is the failure channel, so a message that survives a `true` return describes a call that did not fail.
- Red run of the new test against the unfixed writer, after `git apply -R .../logs/fix.patch` and a rebuild (`logs/test-6-red-reversed.log`): `FAIL!  : MasteringSourceMixTest::aSuccessfulReportWriteClearsTheEarlierFailure() 'error.isEmpty()' returned FALSE. (a successful write left the earlier failure "cannot write the mastering report to .../no-such-directory/run.json" in the error sink)`, exit 1.
- Callers checked: `src/core/main.cpp:1576` (the only production caller; it prints the sink only when the call returns false) and `tests/src/core/MasteringTest.cpp:478` and `:499`. None pre-fills a sink on purpose, so clearing at entry changes no existing answer - each caller now reads its own call's outcome.
- Siblings checked: the rest of `MasteringReport.cpp` (`masteringMetricsJson`, `masteringCandidateJson`, `masteringCandidateReportJson`, `masteringRunReportJson`, `printMasteringReport`) takes no error sink, so there is nothing else in this family to keep consistent. `MasteringJob::run` carries the same fill-on-failure shape (`src/core/MasteringJob.cpp:462-500`); it is a different function outside this finding, so it is listed under Other findings rather than changed here.

## Fix

- `src/core/MasteringReport.cpp:189-193`: `error->clear();` at entry, after the `nullptr` sink has been substituted, so a caller's sink and the internal sink obey one rule. The three failure branches are untouched: a failure still fills the sink.
- `include/MasteringReport.h:93-97`: the comment states the contract the code now keeps (a non-null sink is cleared on entry). The declaration is unchanged.

No header declaration changed, so no caller signature moved; every target that includes the header was rebuilt (`src/core/main.cpp.o`, `src/core/ControlCommandsMastering.cpp.o`, `tests/src/core/MasteringTest.cpp.o`, `tests/src/core/MasteringTestSourceMix.cpp.o`, and `src/core/MasteringReport.cpp.o`, all newer than the edit).

## Regression test

`tests/src/core/MasteringTestSourceMix.cpp:392` - `MasteringSourceMixTest::aSuccessfulReportWriteClearsTheEarlierFailure`, in the existing registered target `MasteringTestSourceMix` (`tests/fork-sources.txt:2967`). No new file, so no registration change.

It uses the real writer and a real `MasteringJob`; no render, no Engine and no timing, because the bug is in the sink handling and not in the measurements.

Matrix:

| Path | Case in the test | Expected |
| --- | --- | --- |
| failure | write into `QTemporaryDir/no-such-directory/run.json`, asserted not to exist first | `false`, sink non-empty |
| normal | the same sink, write into the temp directory | `true`, sink empty, file parses as a JSON object with `format: "wav"` |
| reconfiguration | a second successful write | `true`, sink still empty |
| failure after success | write back to the missing directory | `false`, sink filled again |
| null sink | `writeMasteringReport(job, path, nullptr)` | `true`, no crash |
| exhaustion | no buffer, count or limit is involved; the job has not run, so the document also covers the zero-candidate shape | `true`, sink empty |
| audio thread | `writeMasteringReport` is called only from `src/core/main.cpp:1576` and tests; the fix adds one `QString::clear()` on the caller's own thread | nothing new on the audio callback |
| platforms | plain `QString::clear()`, no Qt-6-only API, C++20, header comment only | builds on Qt 5/Qt 6 and MSVC |

The test lives in `MasteringTestSourceMix.cpp` rather than `MasteringTest.cpp` because `tests/src/core/MasteringTest.cpp` is at exactly 500 code lines - the file-length ratchet's limit (`tests/file-length-gate.sh`, LIMIT 500), measured with the gate's own counter:

```
$ awk -f .../logs/scratch/code_lines.awk tests/src/core/MasteringTest.cpp
500
```

One more code line there is a new file-length regression. `MasteringTestSourceMix.cpp` is the registered companion the train already created for exactly this reason, and this test needs no Engine fixture, so it fits that file's dependencies.

## Evidence

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-165.r1/logs/`. Commands were run from the worktree or from `build/tests` as noted.

RED (test first, product unfixed):

```
$ cmake --build build --target MasteringTestSourceMix -j4 > logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./MasteringTestSourceMix aSuccessfulReportWriteClearsTheEarlierFailure > logs/test-1-red.log 2>&1; echo EXIT=$?
EXIT=1
```

`logs/test-1-red.log`:

```
PASS   : MasteringSourceMixTest::initTestCase()
FAIL!  : MasteringSourceMixTest::aSuccessfulReportWriteClearsTheEarlierFailure() 'error.isEmpty()' returned FALSE. (a successful write left the earlier failure "cannot write the mastering report to .../no-such-directory/run.json" in the error sink)
   Loc: [../../tests/src/core/MasteringTestSourceMix.cpp(414)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 2ms
```

GREEN (fix applied):

```
$ cmake --build build --target zene MasteringTestSourceMix MasteringTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./MasteringTestSourceMix aSuccessfulReportWriteClearsTheEarlierFailure > logs/test-2-green.log 2>&1; echo EXIT=$?
EXIT=0
```

`logs/test-2-green.log`: `PASS   : MasteringSourceMixTest::aSuccessfulReportWriteClearsTheEarlierFailure()` / `Totals: 3 passed, 0 failed, 0 skipped`.

Step 4b (the test catches the bug):

```
$ git diff -- src/core/MasteringReport.cpp include/MasteringReport.h > logs/fix.patch; echo DIFF_EXIT=$?
DIFF_EXIT=0
$ git apply -R logs/fix.patch; echo REVERSE_APPLY_EXIT=$?
REVERSE_APPLY_EXIT=0
$ cmake --build build --target MasteringTestSourceMix -j4 > logs/build-4-reversed.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./MasteringTestSourceMix aSuccessfulReportWriteClearsTheEarlierFailure > logs/test-6-red-reversed.log 2>&1; echo EXIT=$?
EXIT=1
$ git apply logs/fix.patch; echo APPLY_EXIT=$?
APPLY_EXIT=0
$ cmake --build build --target zene MasteringTestSourceMix -j4 > logs/build-5-reapplied.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./MasteringTestSourceMix aSuccessfulReportWriteClearsTheEarlierFailure > logs/test-7-green-reapplied.log 2>&1; echo EXIT=$?
EXIT=0
```

`logs/test-6-red-reversed.log` has the same `FAIL!` line as the RED run above; `logs/test-7-green-reapplied.log` has `Totals: 3 passed, 0 failed`. Logs `fix-1-diff.log`, `fix-2-reverse-apply.log`, `fix-3-reapply.log` hold the four exit codes quoted.

`ctest -R Mastering` family (run from `build/tests`):

```
$ ctest -R Mastering --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$?
EXIT=8
```

`logs/test-4-family.log`: 10 of 11 passed (`MasteringTest`, `MasteringTestSourceMix`, `MasteringUndoFailureTest`, `MasteringReleaseGuiTest`, `MasteringChoicesGuiTest`, `ControlMasteringCommands`, `ControlMasteringChoices`, `ControlMasteringRunBound`, `ControlMasteringQuit`, `ControlMasteringSequence`). The single failure is `MasteringSequenceTest`, and it is the sandbox's read-only `~/.cache`, not the product:

```
FAIL!  : MasteringSequenceTest::aNewMasteringDocumentStartsAnEmptyRelease() 'made.ok' returned FALSE. (the mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt)
$ mkdir -p /home/kruzzzzy/.cache/MasteringSequenceTest/test
mkdir: cannot create directory '/home/kruzzzzy/.cache/MasteringSequenceTest': Read-only file system
```

With a writable cache it passes:

```
$ XDG_CACHE_HOME=.../new-p14-165.r1/tmp/cache ctest -R MasteringSequenceTest --output-on-failure > logs/test-5-sequence-xdg.log 2>&1; echo EXIT=$?
EXIT=0
```

The first family run (`logs/test-3-family.log`, exit 8) had four `Not Run` entries because those binaries had never been built in this build tree; they were built (`logs/build-3-family.log`, exit 0) before the run above.

Gates:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?
EXIT=0
```

`logs/gates-1.log`:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `logs/build-4-reversed.log` exit 0, `logs/test-6-red-reversed.log` exit 1 (`FAIL! ... 'error.isEmpty()' returned FALSE`). Re-applied: `logs/build-5-reapplied.log` exit 0, `logs/test-7-green-reapplied.log` exit 0 (`Totals: 3 passed, 0 failed`). The first RED run, before any fix existed, is `logs/test-1-red.log`, exit 1.
- **The test is deterministic.** No sleep, clock or thread. The failure case is a path under a fresh `QTemporaryDir` whose parent directory does not exist, and the test asserts `!QFileInfo::exists()` on it first, so the writer's `QSaveFile::open` must fail; the success case writes into the same temporary directory. The `MasteringJob` is constructed and never run, so there is no render and no injected timestamp is needed.
- **The fix is at the cause and complete.** `src/core/MasteringReport.cpp:193` clears the resolved sink before anything can fail; all three failure branches still assign their own message (proved by the test's failure-after-success case). Callers `src/core/main.cpp:1576`, `tests/src/core/MasteringTest.cpp:478,499` pass their own sink and are unaffected. The only sibling that takes an error sink in this family is `MasteringJob::run`, which is a different function and is reported under Other findings.
- **No collateral damage.** Three files changed: the writer, its contract comment and the test. No project, song, undo or command code is touched, so saved documents load as before; the return values and the written bytes are unchanged (the clear touches the caller's `QString`, not the document), which `MasteringTest::theReportDocumentIsTheRunItself` keeps asserting in the same family run (`logs/test-4-family.log`). No new limit or check was added, so no other caller can be rejected by one.
- **ALREADY-FIXED / FALSE-POSITIVE do not apply.** The verdict is FIXED; the pre-fix body is quoted above and the red run demonstrates it.

## Other findings

- `MasteringJob::run` (`src/core/MasteringJob.cpp:462-500`) has the same shape: it fills `*error` on failure and never clears it on success. Not changed here - it is outside this finding, and its only production caller (`src/core/main.cpp:1565-1566`) passes a fresh `QString`. It would leave a stale message in a caller that reuses a sink across runs.
- `MasteringSequenceTest` cannot run in this session's sandbox because `~/.cache` is mounted read-only; with `XDG_CACHE_HOME` on a writable directory it passes (commands and exits above). Environment, not the product.

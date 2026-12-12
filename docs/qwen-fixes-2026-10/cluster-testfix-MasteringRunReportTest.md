FIXED

# cluster testfix-MasteringRunReportTest — a run over a redundantly-spelled out_dir reported its rewrites as creations

## Verdict: REAL (product defect in the completion path, exposed by the train's own new test)

Luna's patrol filed only "train: test MasteringRunReportTest fails on the train
branch". That test did not exist on this branch's base (`050/m0-train-68`): it
arrived with cluster new-p10-74 (`44debd6137`, qa-fix `c0a8bab738`, test
`8b3f9b577e`), merged into `050/m0-train-69`, which is 223 commits ahead of
this base. Following the `testfix-MasteringChoicesGuiTest` precedent, the lane
first carries that state verbatim (`c449deab30`: `src/core/ControlMasteringSupport.cpp`
and `tests/src/core/MasteringRunReportTest.cpp` byte-identical to
`050/m0-train-69` — `git diff 050/m0-train-69 -- <both files>` empty, EXIT=0 —
plus only the two `MasteringRunReportTest` registration hunks), reproduces the
red exit there, then fixes the product (`95c075cb70`).

## Reproduction (train-69 content, before the fix)

`ctest -R '^MasteringRunReportTest$'` → EXIT=8 (`test-3-repro.log`):

```
PASS   : MasteringRunReportTest::replacedCountExcludesWavsTheRunNeverWrote()
PASS   : MasteringRunReportTest::replacedCountHoldsEveryPriorFileTheRunRewrote()
PASS   : MasteringRunReportTest::replacedCountNormalizesAbsoluteOutputPaths()
FAIL!  : MasteringRunReportTest::replacedCountNormalizesParentReferenceOutputPaths() Compared values are not the same
   Actual   (intField(run, "created_count")): 2
   Expected (0)                             : 0
   Loc: [../../tests/src/core/MasteringRunReportTest.cpp(304)]
PASS   : MasteringRunReportTest::aRunWithoutAReportPublishesNoReplacedCount()
```

## Cause (file:line, pre-fix numbering in `src/core/ControlMasteringSupport.cpp`)

The qa-fix for new-p10-74 cleaned only `replacedCount`'s side of the
comparison (`filesWrittenBy` applies `QDir::cleanPath` at `:467/:472`), so
`replaced_count` was right (2). The sibling computation was not cleaned:

- `filesCreatedByRun` (pre-fix `:438-452`) compared the report's raw paths —
  built by the child from the accepted out_dir, here spelled
  `<out>/sub/..` — against the capture's keys with `before.contains(path)`.
  The capture keys are the enumeration's clean spelling
  (`masteringWavFiles` → `QDir::absoluteFilePath`), so a file the run rewrote
  was not found in the capture and was counted (and recorded) as *created*.
  `isRunOutputPath` also compared a cleaned `absolutePath()` against an
  uncleaned `directory`.

That is not only a wrong count: `created` is what the recorded undo removes
first (`applyMasteringInverse`, `:249-266`) before writing the captured
revisions back (`:267-289`), so the same physical file sat in both halves of
one inverse under two spellings.

## The fix (`src/core/ControlMasteringSupport.cpp` only, no new command, no header change)

- `filesCreatedByRun` (`:440-466`): `directory` is cleaned (`:443`); the
  capture keys are collected cleaned into `held` (`:450-454`); each reported
  path is cleaned before the ownership test, the held test and the duplicate
  test, and the cleaned path is what is appended/returned (`:458-463`).
  Cleaning is lexical (`QDir::cleanPath`, already the qa-fix's mechanism in
  `filesWrittenBy` and in `isRunOutputPath`); no symlink resolution is added.
- `isRunOutputPath` (`:418-425`): the `directory` argument is cleaned too
  (`:424`), so the helper is correct for any caller, not only this one.
- `replacedCount` (`:500-511`): the capture key is cleaned before the
  `written.contains(...)` test (`:509`), the mirror image of the same defect
  on the side the qa-fix left raw.

Callers and siblings checked: `reportedRunFiles` has the one caller
`filesCreatedByRun`; `isRunOutputPath` likewise. `filesCreatedByRun`'s one
caller is `completeMasteringRun` (`:704`), feeding both
`recordMasteringUndo(created, before)` and `runResultDocument`, whose
`created`/`created_count` (`:558-559`) and `masteringRunInverse` (`:575`)
consume the same list — cleaned spellings are the same files, so the inverse
removes/writes exactly what it did before for ordinary spellings
(`cleanPath` is the identity there). The ACK path
(`ControlCommandsMasteringRun.cpp:390`, `masteringRunInverse(outDir,
QStringList(), before, false)`) carries no created set and is untouched. The
capture itself (`captureMasteringWavDirectory`/`masteringWavFiles`) is
unchanged, so undo still holds every prior wav byte for byte — slot 1 of the
test runs that undo and checks it.

## Test matrix

The regression test is the train's own `tests/src/core/MasteringRunReportTest.cpp`,
carried verbatim; no test line was changed by this fix.

| Path | Slot | Before fix | After fix |
| --- | --- | --- | --- |
| normal: one rewritten, one fresh, one unrelated wav in the directory | `replacedCountExcludesWavsTheRunNeverWrote` (:174) | PASS | PASS (created 1, replaced 1, undo byte-exact) |
| re-run over a first run's own outputs (source + candidates) | `replacedCountHoldsEveryPriorFileTheRunRewrote` (:220) | PASS | PASS (created 0, replaced 3) |
| redundant `/.` in the accepted out_dir | `replacedCountNormalizesAbsoluteOutputPaths` (:251) | PASS | PASS (replaced 2) |
| redundant `/sub/..` in the accepted out_dir | `replacedCountNormalizesParentReferenceOutputPaths` (:279) | **FAIL** created_count 2≠0 (`:304`) | PASS (replaced 2, created 0) |
| failure: child wrote no report | `aRunWithoutAReportPublishesNoReplacedCount` (:310) | PASS | PASS (failed state, no document, directory untouched) |
| exhaustion | capture bound `MasteringCaptureLimitBytes` is checked in `captureMasteringWavDirectory` before the run and is untouched by this change; the socket-level bound is covered by the passing `ControlMasteringRunBound` family member | — | PASS (family) |
| audio thread | `completeMasteringRun` runs on the application thread (`QProcess::finished`); the changed helpers are pure `QString`/`QDir::cleanPath` work over maps already in hand. No allocation, lock, wait or log added to any render/process path | — | PASS |
| platforms | `QDir::cleanPath` is Qt 5/6 portable; no POSIX/Windows-only call; the test builds paths with `QDir::filePath` | — | build EXIT=0 |

## Commands and EXIT codes (logs in the run log folder `testfix-MasteringRunReportTest.r1/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| exploration: MasteringTest alone on the base | build `MasteringTest`; `ctest -R '^MasteringTest$'` | 0 / 0 | `build-1.log`, `test-1.log` |
| exploration: mastering family on the base | build 5 mastering targets; `ctest -R Mastering` | 0 / 8 (only `MasteringSequenceTest`, see Other findings) | `build-2.log`, `test-2-family.log` |
| locate the test's origin | `git log --all --oneline --diff-filter=A -- "*MasteringRunReport*"` | 0 (`44debd6137`) | `gitlog-1.log` |
| build-system refresh for the new target | `cmake --build build --target cmake_check_build_system` (a direct `cmake -S . -B build` is refused by the lane guard, EXIT=97, `configure-1.log`; discarded) | 0 | `configure-2.log` |
| carry verbatim + commit | `git checkout 050/m0-train-69 -- src/core/ControlMasteringSupport.cpp tests/src/core/MasteringRunReportTest.cpp` + registration edits; `git commit` | 0 (`c449deab30`) | `commit-1.log` |
| RED build (train-69 content) | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-4-repro.log` |
| RED test | `ctest -R '^MasteringRunReportTest$' --output-on-failure` | **8** (created_count 2≠0 at `:304`) | `test-3-repro.log` |
| GREEN build | `cmake --build build --target MasteringRunReportTest -j4` | 0 | `build-5-green.log` |
| GREEN test | `ctest -R '^MasteringRunReportTest$' --output-on-failure` | 0 | `test-4-green.log` |
| 4b reverse | `git diff -- src/core/ControlMasteringSupport.cpp > logs/fix.patch` (EXIT=0); `git apply -R logs/fix.patch` (EXIT=0); build (EXIT=0); `ctest -R '^MasteringRunReportTest$'` | **8** (same `:304` failure) | `build-6-4bred.log`, `test-5-4bred.log` |
| 4b forward | `git apply logs/fix.patch` (EXIT=0); build `MasteringRunReportTest zene` (EXIT=0); `ctest -R '^MasteringRunReportTest$'` | 0 | `build-7-4bgreen.log`, `test-6-4bgreen.log` |
| family (zene rebuilt) | build `MasteringTest MasteringTestSourceMix MasteringUndoFailureTest MasteringReleaseGuiTest MasteringChoicesGuiTest` (EXIT=0); `ctest -R Mastering --output-on-failure` | 8 — 11/12 pass; the one failure is `MasteringSequenceTest`, pre-existing on the unmodified base (identical in `test-2-family.log`) | `build-8-family.log`, `test-7-family.log` |
| determinism | `ctest -R '^MasteringRunReportTest$' --repeat until-fail:5` | 0 (5/5) | `test-8-repeat5.log` |
| gates | `python3 …/feature_check.py <worktree>` | 0, RESULT: PASS (all 8 gates; complexity/file-length: no new item) | `feature-check-1.log` |
| submit check (pre-report) | `python3 …/submit_check.py <worktree> testfix-MasteringRunReportTest` | 1 — only the missing report (this file) | `submit-check-1.log` |
| submit check (final, after this report was committed) | same command | 0 — `RESULT: PASS - submit` (the five ASK items are answered in Self-check below) | `submit-check-2.log` |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES
   with it (exit codes).** `logs/fix.patch` is the literal `git diff` of
   `src/core/ControlMasteringSupport.cpp`. Reversed and rebuilt: build
   EXIT=0 (`build-6-4bred.log`), `ctest -R '^MasteringRunReportTest$'`
   EXIT=8 (`test-5-4bred.log`, `created_count` Actual 2, Expected 0 at
   `MasteringRunReportTest.cpp:304`). Re-applied and rebuilt: build EXIT=0
   (`build-7-4bgreen.log`), ctest EXIT=0 (`test-6-4bgreen.log`). The same
   pair held for the first RED/GREEN (`test-3-repro.log` EXIT=8 →
   `test-4-green.log` EXIT=0) on the train-69 content carried verbatim.
2. **Deterministic: no wall-clock timing, sleeps or races.** The test drives
   `completeMasteringRun` synchronously on real files under a
   `QTemporaryDir`, with the child's report laid down as a JSON file the
   test writes itself; the run's `QProcess` is never started (test header
   `:14-16`, `completeRun` `:140-157`). The redundant spellings are literal
   path strings (`<out>/sub/..`, `:284`) — injected values, not timing.
   5/5 repeats PASS (`test-8-repeat5.log`).
3. **At the cause and complete: every caller and sibling checked.** Cause:
   one side of a path comparison was cleaned, the other was not, in the
   "what did this run write" computations. Fixed in all three places that
   compare these paths: `filesCreatedByRun` (created side, the failing
   assertion), `replacedCount` (capture side), and `isRunOutputPath`
   (directory side). Sole callers verified by search: `reportedRunFiles` →
   `filesCreatedByRun` → `completeMasteringRun` (`:704`) →
   `recordMasteringUndo` + `runResultDocument`; the ACK inverse in
   `ControlCommandsMasteringRun.cpp:390` carries no created set. The
   capture/enumeration spelling (`masteringWavFiles`) is unchanged, so the
   undo capture still holds every wav.
4. **No collateral damage.** For an ordinary spelling `QDir::cleanPath` is
   the identity, so `created`, `created_count`, the published document and
   the recorded inverse are byte-identical to before — the family run
   (`test-7-family.log`: `MasteringTest`, `MasteringTestSourceMix`,
   `MasteringUndoFailureTest`, both GUI tests and all five
   `ControlMastering*` socket tests PASS) is the evidence. No project/save
   format is touched; no limit or check was added (the capture bound and
   the `isRunOutputPath` ownership shape are unchanged — a report naming a
   file outside the directory is still refused, now also when the outside
   spelling is redundant). The one behavioural change beyond the count: a
   `created` entry for a redundantly-spelled accepted out_dir is now
   published in its cleaned spelling, which names the same file
   `applyMasteringInverse` removes. Feature gates PASS
   (`feature-check-1.log`, EXIT=0).
5. **Not ALREADY-FIXED / FALSE-POSITIVE.** Reproduced defect: EXIT=8 on the
   train-69 content (`test-3-repro.log`), at the exact assertion the slot
   was written for (`created_count` 2≠0, `MasteringRunReportTest.cpp:304`);
   the qa-fix's contract is stated in that slot's own comment (`:277-278`):
   "if the capture and the report disagree about the spelling, the run's
   own files are reported as new" — which is what happened. The product
   fix is `src/core/ControlMasteringSupport.cpp:443-463` (and `:424`,
   `:509`); local TSan does not run on this box (per brief) and no new
   shared state is introduced — the helpers are pure functions of their
   arguments on the application thread.

## Other findings

- `MasteringSequenceTest` (CTest #416) fails on this host before and after
  this change (`test-2-family.log` on the unmodified base and
  `test-7-family.log` after the fix are identical): its cases report "the
  mastering template could not be written to
  `/home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt`"
  — a read-only `~/.cache` on this host, already recorded in
  `cluster-testfix-FileLengthGate`'s Other findings. Not caused by, and not
  fixed in, this cluster.
- The exploratory `cmake -S . -B build` attempt was refused by the lane
  build guard (EXIT=97, `configure-1.log`); the supported refresh
  (`cmake_check_build_system`) was used instead. No repository effect.

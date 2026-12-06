FIXED

# cluster 5291: Git operations can exceed the stated timeout

5291: FIXED

## The defect is real

`src/core/RevisionTimelineGit.cpp` gave a `git` child **one full bound per wait** on the
base revision `8e48d6bd35`:

* `src/core/RevisionTimelineGit.cpp:74` - `if (!process.waitForStarted(Bounds::GitTimeoutMs))`
* `src/core/RevisionTimelineGit.cpp:80` - `if (!process.waitForFinished(Bounds::GitTimeoutMs))`

`Bounds::GitTimeoutMs` is 2500 ms (`include/RevisionTimeline.h:79`). A child that spends
most of the bound before its `started` notification (exec, loader, a cold page cache) and then
most of the bound running can therefore hold the calling thread - a control handler, on the UI
thread - for almost 2 x 2500 ms, while the report the timeline builds says the command failed
"within 2500 ms" (`noHistoryReason`, same file). The file's own header states the contract that
was broken: "Bounded by RevisionTimelineBounds::GitTimeoutMs, because a control handler runs on
the UI thread and an unbounded child would stall the whole surface."

Every byte of that reading was checked against the tree with `git show HEAD~1:src/core/RevisionTimelineGit.cpp`
this session (see the command table); the finding's `:74-80` are still the two `waitFor*` calls.

## The fix (at the cause, one deadline)

`src/core/RevisionTimelineGit.cpp`:

* `:96` `remainingBudgetMs(deadline)` - what is left of the ONE budget, clamped to
  `[0, GitTimeoutMs]`. `0` is deliberate: Qt reads `0` as "not at all" (only `-1` means
  "never time out", Qt 6 `qprocess.html`, `waitForFinished`/`waitForStarted`), so a child whose
  bound is spent is given up on instead of being waited out again. The clamp is what keeps a
  negative remainder from becoming an infinite wait.
* `:105` `waitWithin(process, deadline, startup)` - one wait, start or finish, spending only
  the remaining budget.
* `:125` the deadline is taken **before** `process.start()`, so fork/exec counts against the
  bound; `:130` and `:136` are the two waits, both against that one deadline.
* `:79` `monotonicNowMs()` - `std::chrono::steady_clock` in shipping builds.
* The kill/reap pair after a timed-out finish (`:139`) is unchanged: it follows a `SIGKILL`,
  so it does not add a second bound.

**Callers and siblings checked (all five `runGit` call sites):** `entries()` (`git log`),
`fillCommitSizes()` (`cat-file --batch-check`) and `bytesOfCommit()` (`cat-file -s`, then
`cat-file blob`) all go through the one helper, so all four commands are bounded the same way;
a `grep` of `waitFor*` in the file shows no other wait on a child. Nothing outside the file uses
`RevisionTimelineBounds::GitTimeoutMs`. The public API is unchanged - the only header addition is
inside `#ifdef LMMS_TESTING`.

**No collateral damage.** No save format, project file, undo step or control command is touched
(the command surface canary `ControlCommandsSnapshot` still passes, table below). The report's
reason text still names 2500 ms and is now true. A git command that legitimately needs the whole
bound still gets it whenever the start returned time to spare.

**The seam** (`src/core/RevisionTimelineGit.h:57-77`, definition `src/core/RevisionTimelineGit.cpp:246`,
witness at `:108`) is `LMMS_TESTING`-only - the same shape as `ExternalProcessStemSeparator::DiscoveryHooks` -
and names the `git` to run, the clock the deadline is measured with and a witness for the budget
each wait is given. An empty member is the product's own behaviour, so a shipping build carries
none of it. It was committed separately from the deadline so the red proof below can isolate the
logic: with the seam present and the old two-full-bounds algorithm, the test records
`start 2500, finish 2500` and fails.

## The regression test

`tests/src/core/RevisionTimelineGitTimeoutTest.cpp` (registered at `tests/CMakeLists.txt:850`,
with the `src/core` include it needs at `tests/CMakeLists.txt:2917`). It needs no repository, no
`git` on the machine and no shell: the stand-in `git` is the test executable itself, dispatched
from its own `main` by an environment flag the parent sets (the shape `BounceInPlaceTest` uses for
its stand-in renderer). The clock is a MODEL - a STARTUP wait advances it by the amount the case
chooses - so "a child that spent most of the bound starting" is an injected timestamp, not waited
for. No sleep, no wall-clock assertion, no timing-dependent outcome; the only real process work
is the QProcess start/write/read the fix is about.

| path | case | assertion |
|---|---|---|
| normal | `theFinishWaitGetsWhatTheStartupLeft` (`:241`) | `git log` + `cat-file --batch-check` over the stand-in: one `git:abc1234` entry, its 123-byte size measured, and the budgets are `2500, 2400, 2500, 2400` - each child's finish wait gets the 100 ms its startup spent off the bound |
| failure | `aFailingChildIsBoundedTheSameWay` (`:260`) | a `git` that answers nothing and exits non-zero reports no history with a reason, and its one child still gets `2500, 2300` - the fix must not lengthen a failing command |
| exhaustion | `aChildThatSpentTheWholeBoundIsNotGivenASecondOne` (`:279`), through the OTHER caller `bytesOfCommit` | a startup that spent the whole bound leaves `0` - not another 2500 ms - for both of its children |
| reconfiguration | `withoutTheSeamTheMachineGitIsUsed` (`:297`) | with the seam cleared the product resolves its own `git` again: none of the stand-in's answers (`git:abc1234`, `sizes_measured`) can reach the report |
| audio thread | - | not reached: this is a control handler on the UI thread, and the change adds integer arithmetic plus a `steady_clock` read - no allocation, free, lock, wait or log on any render path |
| platforms | - | Qt 5 and 6: no Qt-6-only API (`std::chrono`, `std::min<qint64>`, `qEnvironmentVariableIsSet`, `QProcess::waitFor*`, `QTest::qExec`). No shell script, no POSIX-only call in the test, so MSVC/Windows builds and runs it |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5291.r1/logs`.

| step | command | EXIT | log |
|---|---|---|---|
| gates, before changes | `python3 .../feature_check.py <worktree>` | 0 (RESULT: PASS) | gates-0-baseline.log |
| seam build | `cmake --build build -j4 --target zene` | 0 | build-1-seam.log |
| test build, seam only | `cmake --build build -j4 --target RevisionTimelineGitTimeoutTest` | 2, then 2 (missing `src/core` include; then a hex escape), 0 | build-4..7-red-seam-only.log |
| **RED, seam only** | `cd build/tests && ctest -R RevisionTimelineGitTimeout --output-on-failure` | **8** (`FAIL! ... (no wait was made through the seam)`) | test-1-red.log |
| green build | `cmake --build build -j4 --target zene RevisionTimelineGitTimeoutTest RevisionTimelineTest` | 0 | build-8-green.log |
| **GREEN** | `cd build/tests && ctest -R RevisionTimelineGitTimeout --output-on-failure` | **0** | test-2-green.log |
| family | `cd build/tests && ctest -R "RevisionTimeline\|ProjectRevisionRestoreStaging\|RevisionRestoreCreatedFileUndo\|ProjectRestoreMissingTarget" --output-on-failure` | 0 (`100% tests passed, 5 of 5`) | test-4-family.log |
| save the fix | `git diff -- src/core/RevisionTimelineGit.cpp > logs/fix.patch` | 0 | fix.patch |
| revert it | `git apply -R logs/fix.patch` | 0 | |
| red build | `cmake --build build -j4 --target zene RevisionTimelineGitTimeoutTest` | 0 | build-10-red-reverted.log |
| **RED after revert** | `cd build/tests && ctest -R RevisionTimelineGitTimeout --output-on-failure` | **8** | test-5-red-after-revert.log |
| diagnostic: seam wired, old two-full-bounds algorithm | `git diff > logs/diagnostic-doubled-but-wired.patch`, then `cmake --build build -j4 --target zene RevisionTimelineGitTimeoutTest` | 0 | diagnostic-doubled-but-wired.patch, build-11-diagnostic-doubled.log |
| **diagnostic RED (the defect's signature)** | `cd build/tests && ctest -R RevisionTimelineGitTimeout --output-on-failure` | **8**, message `(start 2500, finish 2500, start 2500, finish 2500)` | test-6-diagnostic-doubled.log |
| diagnostic reverted | `git apply -R logs/diagnostic-doubled-but-wired.patch` | 0 | |
| fix re-applied | `git apply logs/fix.patch` | 0 | |
| green build | `cmake --build build -j4 --target zene RevisionTimelineGitTimeoutTest` | 0 | build-12-green-after-reapply.log |
| **GREEN after re-apply** | `cd build/tests && ctest -R RevisionTimeline --output-on-failure` | **0** (`100% tests passed, 2 of 2`) | test-7-green-after-reapply.log |
| command-surface canary | `cd build/tests && ctest -R ControlCommandsSnapshot --output-on-failure` | 0 | test-8-canary.log |
| gates, after the fix | `python3 .../feature_check.py <worktree>` | 0 (RESULT: PASS) | gates-1-after-fix.log |

The `ControlCommandsSnapshot` build target does not exist (`make: No rule to make target`, in
build-13-canary.log); it is a script-driven ctest, and the run above is the script against this
tree.

## Gates (feature_check.py, after the fix)

```
feature-check kads-5291 (base 8e48d6bd3, 6 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Registration

* `tests/src/core/RevisionTimelineGitTimeoutTest.cpp` - new test source, registered in
  `tests/CMakeLists.txt:850` and in `tests/all-sources.txt:3309`.
* `tests/CMakeLists.txt` (inherited) - declared in `tests/upstream-modifications.txt:6415`.
* `src/core/RevisionTimelineGit.{h,cpp}` are already fork-NEW (`tests/fork-sources.txt:2268-2269`).

## Self-check

Filled in after `submit_check.py`; every ASK item is answered with the evidence above.

* The red run's failure is a **behavioural** one, not a compile error: the product never consults
  the clock or the witness (test-5-red-after-revert.log), and with the seam wired but the old
  algorithm it records `start 2500, finish 2500` (test-6-diagnostic-doubled.log) - i.e. the second
  wait got a fresh full bound after the startup spent one. The fixed build records
  `2500, 2400, 2500, 2400` (test-2-green.log, test-7-green-after-reapply.log).
* No test was weakened or skipped: the new file contains no `QSKIP`/`QEXPECT_FAIL`/`GTEST_SKIP`
  (`grep` exit 1, this session), no existing test or gate was edited, and the family run above is
  the unchanged set.
* One violation of the file-length/undo rules: none. No control command was added, no undo step
  was recorded, nothing in `src/gui` changed (so no GUI harness/screenshot applies).

## Other findings

* `src/core/ControlCommandsProjectMmpzGit.cpp:148` has the same shape:
  `proc.waitForStarted(30000) && proc.waitForFinished(timeoutMs)`. The start gets its own 30 s cap
  in addition to the command's own timeout, so it can exceed its advertised bound by up to 30 s.
  A follow-up of the same narrow shape (one deadline, remaining time per wait) is worth a cluster.
* The same "a start cap and a run cap" split appears in `src/core/BounceInPlace.cpp:171`,
  `src/core/MixerBusFreeze.cpp:117`, `src/core/ControlCommandsProject.cpp:417`,
  `src/core/ControlCommandsRenderStems.cpp:194` and `src/core/ControlCommandsMasteringRun.cpp:269`.
  Each advertises one bound and waits for two; each is a separate surface, and I did not touch
  them here. A single shared "bounded child" helper used by all six sites is the durable fix, and
  it is a design change, not a bug fix.
* No repo-wide static rule is proposed: a pattern such as "a `waitForStarted` followed by a
  `waitForFinished` in one function" would fire on legitimate code that has two independent
  bounds, so it would have to be narrowed per file - the per-site follow-ups above are the honest
  version.

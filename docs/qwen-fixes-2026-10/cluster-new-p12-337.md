FALSE-POSITIVE

# cluster new-p12-337 — background scan completion and the task center's owning thread

## Decision

`TaskCenter::finish()` already provides the guarantee the finding asks for, and the finding itself
says "Queue task completion onto the task center's owning thread, **unless `finish()` already
provides that guarantee**". It does: off the main thread `finish()` posts the work to the task
center's thread with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` and touches the task list
only there. The task center also cannot be destroyed under a running scan (it is a singleton that is
never deleted), so the "while the task area ... is being destroyed" half has no dangling call either.
No product or test code was changed.

## Evidence (read this session)

- `src/core/BrowserIndex.cpp:267-270` — the thread-pool lambda that calls `reportScanEnd(taskToken)`.
- `src/core/BrowserIndex.cpp:320-325` — `reportScanEnd()` reads `status()` (mutex-guarded) and calls
  `TaskCenter::instance().finish(...)` at `:324`. This is the call the finding names; it is made on
  the scan worker, which is allowed by the contract below.
- `include/TaskCenter.h:100-104` — the documented contract: "Calls may come from any thread except
  the audio thread: off the main thread a call is posted to it (one posted event ...), and the task
  list itself is only touched on the main thread." Declaration at `:122`.
- `src/core/TaskCenter.cpp:84-92` — `onMainThread()`: same thread runs the work now; any other thread
  is `QMetaObject::invokeMethod(this, std::move(work), Qt::QueuedConnection)` (`:91`). The posting is
  not a later repair: `git log -S onMainThread -- src/core/TaskCenter.cpp include/TaskCenter.h` lists
  only `bcac7c05ce` ("0.5.0 catch-up wave 3: the redesign themes 8-24"), the commit that introduced
  the task center, so it is part of the original contract.
- `src/core/TaskCenter.cpp:182-187` — `finish()` goes through `onMainThread()` and only calls
  `doFinish()` inside that posted lambda, so the list is modified on the main thread.
- `src/core/TaskCenter.cpp:54-66` — `instance()` moves the singleton to the application thread and
  leaks it (`new`, never deleted), so the queued event has a live receiver and a running event loop.
- `src/core/TaskCenter.cpp:159` and `:189` — `doBegin()`/`doFinish()` are private; a search for
  `doFinish(`/`doBegin(` finds callers only inside `TaskCenter.cpp`. No client bypasses the posting
  API.
- `tests/src/core/TaskCenterTest.cpp:241-255` — the existing deterministic regression test
  `aWorkersReportReachesTheMainThread`: it calls `progress()` and `finish()` from a `std::thread`,
  joins, then asserts the main thread still sees `Running` (the worker's call was posted, not
  applied) before `QTRY_COMPARE`-ing to `Failed`.
- `src/gui/TaskIndicator.cpp:135-137`, `:239-243`, `:298-300`, `:341-345` — the task area reads
  `tasks()`/`activeCount()` only in slots connected to `changed()`, and `changed()` is emitted only
  from the main-thread bodies of `doBegin`/`doFinish`/`progress`/`cancel`. The widget never touches
  the list from a worker.
- `QObject::tr("%n file(s)", ...)` at `src/core/BrowserIndex.cpp:324` runs on the worker too; Qt
  documents `QCoreApplication::translate()` (which `tr()` forwards to) as thread-safe:
  https://doc.qt.io/qt-6/qcoreapplication.html#translate — "Note: This function is thread-safe."

## Round 2 note

Round 1 was sent back with: "proof fits the claim: no artifact shows `code-reference-or-test`". The
manifest's `code-reference` artifacts carried `path` and `line` but not `file`, which is the field the
accepted shape uses for the repository file. The manifest now carries `file` and `line` for every
code reference, and a `regression-test` artifact for the existing test with its red and green runs.
No product or test code changed between rounds; every command below was re-run in this run's log
folder, `new-p12-337.r2`.

## Falsification run (temporary, reverted; nothing committed)

To prove the guarantee is load-bearing and that the existing test catches its loss, I temporarily
replaced the posted body of `TaskCenter::finish()` with a direct `doFinish()` call — the exact
hypothetical in the finding — kept it in `logs/experiment.patch`, rebuilt the test target, and ran
the test: it failed. I then reverted the patch, verified `git status --porcelain` printed nothing,
rebuilt, and ran it again: it passed.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-337.r2/logs/`. Each command below
redirected its output into the named log and recorded its exit status there. Builds used `-j4`; ctest
ran from `build/tests`.

| Command | EXIT | Result |
|---|---:|---|
| `git diff -- src/core/TaskCenter.cpp > logs/experiment.patch` (after the temporary direct-`doFinish` edit) | 0 | Patch saved |
| `cmake --build build --target TaskCenterTest -j4 > logs/build-1-red.log 2>&1` | 0 | Built with the posting removed |
| `cd build/tests && ./TaskCenterTest aWorkersReportReachesTheMainThread > logs/test-1-red.log 2>&1` | **1** | `FAIL! ... Compared values are not the same  Actual (taskWithId(id).state): 3  Expected (TaskState::Running) : 1  Loc: [../../tests/src/core/TaskCenterTest.cpp(251)]`; totals 2 passed, 1 failed |
| `git apply -R logs/experiment.patch` | 0 | `src/core/TaskCenter.cpp` restored (`logs/revert.log`) |
| `git status --porcelain` | 0 | no output — 0 changed paths (`logs/revert.log`) |
| `cmake --build build --target TaskCenterTest -j4 > logs/build-2-green.log 2>&1` | 0 | `[100%] Built target TaskCenterTest` |
| `cd build/tests && ./TaskCenterTest aWorkersReportReachesTheMainThread > logs/test-2-green.log 2>&1` | **0** | `PASS : TaskCenterTest::aWorkersReportReachesTheMainThread()`; `Totals: 3 passed, 0 failed, 0 skipped` |
| `cd build/tests && ctest -R TaskCenterTest --output-on-failure > logs/test-3-family.log 2>&1` | **0** | `100% tests passed out of 1` (Test #292 TaskCenterTest, Passed) |
| `git log -S onMainThread --oneline -- src/core/TaskCenter.cpp include/TaskCenter.h > logs/git-log-onMainThread.log 2>&1` | 0 | one commit: `bcac7c05ce 0.5.0 catch-up wave 3: the redesign themes 8-24` (the design commit, not a later repair) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature_check.log 2>&1` | **0** | every gate PASS, `RESULT: PASS` |

## Files changed

`docs/qwen-fixes-2026-10/cluster-new-p12-337.md` only. This is a false-positive closure: no product
or test change, no new command, no registration change.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  There is no product change: the defect is not real. For the finding's own hypothetical I did run
  the existing test with the posting removed: it failed with EXIT=1 (`Actual ...: 3`,
  `Expected (TaskState::Running): 1`, `TaskCenterTest.cpp(251)`, `logs/test-1-red.log`), and passed
  with the shipped code, EXIT=0 (`logs/test-2-green.log`). The temporary edit was reverted
  (`git apply -R`, EXIT 0, `logs/revert.log`) and the tree is clean.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** `aWorkersReportReachesTheMainThread` uses a `std::thread` and `join()` as its
  synchronisation hook: after the join the worker's calls have returned, so the assertion that the
  main thread still sees `Running` is the seam that proves nothing was applied off-thread; the
  delivery is then observed with `QTRY_COMPARE` on the event loop. No sleeps, no wall-clock values.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** Nothing changed. The reported path is complete as it stands: every
  background client (render queue, stem jobs, mastering runs, video extraction, library index) uses
  `begin()`/`progress()`/`finish()`/`forget()`, all of which post through `onMainThread()`; the
  list-mutating helpers `doBegin()`/`doFinish()` are private with no caller outside
  `TaskCenter.cpp` (multi_grep for `doFinish(`/`doBegin(`).
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No code, no limit and no saved
  format changed; only this report was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** `include/TaskCenter.h:100-104` (contract: off-main calls are posted, the
  list is touched only on the main thread), `src/core/TaskCenter.cpp:84-92` and `:182-187` (the
  implementation of that contract), `src/core/TaskCenter.cpp:54-66` (the singleton lives on the
  application thread and is never deleted), and the existing test
  `tests/src/core/TaskCenterTest.cpp:241-255`.

## Other findings

- In round 1 the build tree had no `TaskCenterTest` binary, so `ctest -R TaskCenterTest` reported
  `Not Run` (EXIT=8) before I built the target. This run rebuilt it and ran it directly, so no stale
  binary is involved in any result above.
- The `BrowserIndex` singleton is leaked by design (`BrowserIndex.cpp:231-235`, private constructor),
  so a worker cannot outlive it and call into a destroyed index.
- `BrowserIndexStoreWriteTest` and `TaskIndicatorTest` are registered in this build tree but their
  binaries are not built; I did not build or run them because no product code changed here.

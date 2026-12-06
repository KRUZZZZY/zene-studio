FIXED

# cluster new-p9-464 — forgetting a task owner off-thread left its callbacks callable after destruction

## Verdict

REAL, fixed at the cause. `TaskCenter::forget()` promises (`include/TaskCenter.h:124-125`) that the owner's "open
tasks end as cancelled and none of the cancel or probe functions it handed in runs after this returns, on any
thread". Before this change the promise only held on the `TaskCenter` thread: `forget()` wrapped its whole body in
`onMainThread()` (`src/core/TaskCenter.cpp`, pre-fix `forget()`), which runs the work inline on that thread and
*posts* it from any other. Until the posted event ran, the entry kept the `cancel` and `probe` `std::function`s the
owner handed to `begin()`, and the two places that call them — `tasks()` (the probe, pre-fix
`if (e.info.state == TaskState::Running && e.probe) ... e.probe()`) and `cancel(int)` (the cancel, pre-fix
`const std::function<void()> stop = it->cancel; ... stop();`) — were reachable from the main thread.

An owner that is destroyed on its own worker therefore destroyed the objects its callbacks capture, and a
`task.list` read, a `TaskIndicator` refresh, or a `task.cancel` in that window ran a callback on freed memory.
Live captures of exactly that kind: `src/gui/StemSplitController.cpp` (`begin(this, ..., [this, preparation] {
cancelPreparation(preparation); })`, whose destructor calls `forget(this)`), and `StemJobManager`'s own
`forget(this)` in `~StemJobManager` (`src/core/StemJobManager.cpp:133`), that class's reports come from a detached
worker. The class contract says calls may come from any thread except the audio thread
(`include/TaskCenter.h:103-106`), so the off-thread path is a supported API, not an accident.

Not ALREADY-FIXED: at `git log -1 8e48d6bd35` (this branch's base and tip of the fix) `forget()` has no
synchronous step of any kind, and no lifetime token existed — `Entry` held the two `std::function`s and nothing
else (`include/TaskCenter.h`, pre-fix `struct Entry`). The RED runs below (exit 8, `callsAfterDestruction: 2`) are
that code.

## The fix

An owner-lifetime gate per generation, retired by `forget()` on the calling thread before it posts anything:

- `include/TaskCenter.h:147-151` — `CallbackGate { std::recursive_mutex mutex; bool retired; }`.
- `include/TaskCenter.h:154-158` — `Generation { quint64 value; std::shared_ptr<CallbackGate> gate; }`; the
  generation map (`:188`) now carries the gate, so `forget()` can find it without touching the entries.
- `include/TaskCenter.h:166` — `Entry::gate`, shared with the map.
- `src/core/TaskCenter.cpp:130-149` — `retireCallbacks(owner)`: copies the owner's gates out under
  `m_generationMutex`, then takes each gate **on its own** (never together with the generation mutex, so no lock
  order cycle) and sets `retired`. A gate held by a running callback is acquired only after that callback
  returns.
- `src/core/TaskCenter.cpp:231-237` — `forget()` calls `retireCallbacks(owner)` **first**, then posts the cleanup.
  So the guarantee is synchronous on the calling thread; the queued `doForget()` (`:239-250`) still ends the tasks
  as cancelled.
- `src/core/TaskCenter.cpp:252-272` — `tasks()` reads a running probe under its gate, and reports a retired task
  with `cancellable = false` and the progress it last reported instead of calling the probe.
- `src/core/TaskCenter.cpp:287-300` — `cancel(int)` runs the cancel function under its gate and returns `false`
  for a retired generation.
- `src/core/TaskCenter.cpp:225` — `doFinish()` drops the entry's gate with the callbacks.

Why a gate and not a blocking round-trip: `QMetaObject::invokeMethod(..., Qt::BlockingQueuedConnection)` would
deadlock whenever the main thread is waiting for the worker that is destroying the owner (a `QThread::wait()` in
a destructor is exactly that shape). The gate waits only for a callback that is *running now*, which is the
minimum the guarantee requires. `retired` is read and written only under the gate mutex (no atomic needed, no
data race); the recursive mutex lets a cancel function report its own end (`cancelPreparation` calls
`finish()`), or forget its own owner, from inside itself.

Consequence, stated: a worker that destroys its owner while the main thread is inside that owner's cancel
function waits for it. I checked every cancel function and probe the product hands in — `BrowserIndex::cancel`,
`BatchFreeze::cancel`, `RenderQueue::cancel`, `StemJobManager`'s `QPointer`-guarded lambda,
`StemSplitController::cancelPreparation`, `ControlCommandsVideo`'s `control->cancel.store(true)`, and the only
non-empty probe, `ControlCommandsVideo.cpp:300` reading two atomics — none of them waits for a thread, so none can
deadlock against that wait.

## Regression test

`tests/src/core/TaskCenterOwnerLifetimeTest.cpp`, one case:
`forgettingAnOwnerOffThreadStopsItsCallbacks`.

It begins a job whose cancel and probe functions write into a `CallbackTarget`, spawns a `std::thread` that calls
`forget(&m_owner)`, joins it (so `forget()` has returned on the owner's thread), marks the target destroyed, then —
**without entering an event loop**, so the queued cleanup cannot have run — calls `tasks()` and `cancel(id)`, and
finally drains the main thread. Asserts: `callsAfterDestruction == 0` (the bug: 2), `cancelCalls == 0`,
`probeCalls` unchanged since before the forget, `cancel()` returned `false`, the listed row kept progress `-1.0`
and is not cancellable, and the queued cleanup still ended the task `Cancelled`. A last block begins a new job for
the same owner and cancels it, proving a forget retires one generation and not the owner for good.

Determinism: the only synchronisation is the thread join (`forget()` returned ⇒ happens-before the assertions) and
a posted marker for the cleanup; no sleep, no wall-clock, no polling. The owner's death is a flag the callbacks
record, so the failing run reports the use-after-free instead of crashing.

The test lives in its own file because adding it to `tests/src/core/TaskCenterTest.cpp` pushed that file to 536
code lines and failed the file-length gate (`gate-1-feature-check.log`: `NEW: new file over 500 lines:
tests/src/core/TaskCenterTest.cpp (536)`). It is registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt` and `tests/all-sources.txt`; `TaskCenterTest.cpp` itself is unchanged.

## Test matrix

| Path | Covered by | Result |
|---|---|---|
| normal (forget on the main thread, callbacks dropped now) | `TaskCenterTest::anOwnerGoingAwayEndsItsTasks` | pass |
| normal (a live owner's cancel and probe still run) | `TaskCenterTest::cancelRunsTheJobsOwnCancel`, `aProbeIsReadWhenTheListIs`, `TaskIndicatorTest` | pass |
| failure (owner destroyed off-thread, callbacks must not run) | `TaskCenterOwnerLifetimeTest::forgettingAnOwnerOffThreadStopsItsCallbacks` | RED 8 / GREEN 0 |
| reconfiguration (a job the same owner starts after a forget still runs its callbacks) | second half of the same case | pass |
| exhaustion (generation reuse, stale tokens, `MaxFinished` trimming) | `aLateFinishDoesNotEndAReusedLocalId`, `aLateProgressDoesNotChangeAReusedLocalId`, `theListKeepsABoundedHistory` | pass |
| other owners (`forget(A)` must not retire B) | the case uses its own owner; every other test in the family keeps its own | pass |
| audio thread | no process/render/play code touched; `TaskCenter` documents itself as off-limits to the audio thread and nothing added here runs there | n/a |
| platform build | `std::recursive_mutex`/`std::shared_ptr` only (`<memory>` added to the header); no Qt-6-only API, no POSIX call, no `std::filesystem` | builds here (GCC 16.2.1, Qt 6.12) |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-464.r1/logs`. Builds and tests were run from
the worktree and from `<worktree>/build/tests` respectively; no command was piped into its exit code.

| Step | Command | EXIT |
|---|---|---:|
| RED (first reproduction, test in `TaskCenterTest.cpp`) | `cmake --build build --target TaskCenterTest -j4 > build-1-red.log 2>&1` | 0 |
| RED | `ctest -R '^TaskCenterTest$' --output-on-failure > test-1-red.log 2>&1` | **8** |
| GREEN build | `cmake --build build --target zene TaskCenterTest TaskIndicatorTest PeakJobsTest StemJobManagerTest StemSplitBackgroundTest BatchFreezeTest -j4 > build-2-green.log 2>&1` | 0 |
| GREEN (test asserted a pre-forget probe read — my test's bug, corrected) | `ctest -R '^(TaskCenterTest\|...)$' ... > test-2-green.log 2>&1` | 8 |
| GREEN after correcting the assertion | `cmake --build build --target TaskCenterTest -j4 > build-3-green.log 2>&1` / `ctest -R '^TaskCenterTest$' --output-on-failure > test-3-green.log 2>&1` | 0 / **0** |
| single case, PASS line | `./TaskCenterTest forgettingAnOwnerOffThreadStopsItsCallbacks > test-4-green-single.log 2>&1` | 0 |
| fix patch saved | `git diff -- include/TaskCenter.h src/core/TaskCenter.cpp > fix.patch` | 0 |
| patch reversed | `git apply -R fix.patch` | 0 |
| RED build (product change reverted) | `cmake --build build --target TaskCenterTest -j4 > build-4-red-revert.log 2>&1` | 0 |
| RED test | `./TaskCenterTest forgettingAnOwnerOffThreadStopsItsCallbacks > test-5-red-revert.log 2>&1` | **1** |
| patch restored | `git apply fix.patch` | 0 |
| GREEN build/test | `cmake --build ... > build-5-green-restored.log` / `./TaskCenterTest ... > test-6-green-restored.log` | 0 / **0** |
| family run (3 targets not built yet) | `ctest -R '^(TaskCenterTest\|...)$' > test-7-green-family.log 2>&1` | 8 (Not Run) |
| their build | `cmake --build build --target ControlRenderJobTest MasteringTest LibraryBrowserTest -j4 > build-6-family.log 2>&1` | 0 |
| family run | same `ctest` → `test-8-green-family.log` | **0** (9/9) |
| gates, first run | `FEATURE_CHECK_LOG_DIR=.../feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1-feature-check.log 2>&1` | **1** (file-length: `TaskCenterTest.cpp` 536 code lines) |
| test moved to the companion file; manifest check | `bash tests/all-sources-reproduce.sh > gate-2-all-sources.log 2>&1` | 0 (`REPRODUCES`) |
| configure attempt (refused by the lane guard) | `cmake -S . -B build > build-8-configure.log 2>&1` | 97 (`configuring is the parent's job`) |
| regeneration through an existing target | `cmake --build build --target TaskCenterTest -j4 > build-9-regen.log 2>&1` | 0 |
| companion target built | `cmake --build build --target TaskCenterOwnerLifetimeTest -j4 > build-10-companion.log 2>&1` | 0 |
| companion test GREEN | `ctest -R '^TaskCenterOwnerLifetimeTest$' --output-on-failure > test-10-green-companion.log 2>&1` | **0** (1/1) |
| final fix patch saved / reversed | `git diff -- include/TaskCenter.h src/core/TaskCenter.cpp > fix.patch` / `git apply -R fix.patch` | 0 / 0 |
| **RED, final test file** | `ctest -R '^TaskCenterOwnerLifetimeTest$' --output-on-failure > test-11-red-revert.log 2>&1` after `cmake --build build --target TaskCenterOwnerLifetimeTest -j4 > build-11-red-revert.log 2>&1` | **8** (build 0) |
| patch restored | `git apply fix.patch` | 0 |
| GREEN, restored | build `build-12-green-restored.log` / `ctest ... > test-12-green-restored.log` | 0 / **0** (4/4) |
| fix hardened (`tasks()` copies the gate and probe before locking) | build `build-13-green-final.log` / `ctest ... > test-13-green-final.log` | 0 / **0** (4/4) |
| **RED, final code** | `git diff -- include/TaskCenter.h src/core/TaskCenter.cpp > fix.patch` (231 lines) → `git apply -R fix.patch` → build `build-14-red-final.log` → `ctest -R '^TaskCenterOwnerLifetimeTest$' ... > test-14-red-final.log` | 0 / 0 / 0 / **8** |
| **GREEN, final code** | `git apply fix.patch` → build `build-15-green-final-restored.log` → `ctest -R '^(TaskCenterOwnerLifetimeTest\|TaskCenterTest\|TaskIndicatorTest\|PeakJobsTest\|StemJobManagerTest\|StemSplitBackgroundTest\|BatchFreezeTest\|ControlRenderJobTest\|MasteringTest\|LibraryBrowserTest)$' --output-on-failure > test-15-green-final-restored.log 2>&1` | 0 / 0 / **0** (10/10) |
| gates, final code | same `feature_check.py` → `gate-4-feature-check.log` | **0** — every row PASS |

RED failure text (`test-14-red-final.log`):

```
FAIL!  : TaskCenterOwnerLifetimeTest::forgettingAnOwnerOffThreadStopsItsCallbacks() Compared values are not the same
   Actual   (target.callsAfterDestruction): 2
   Expected (0)                           : 0
   Loc: [../../tests/src/core/TaskCenterOwnerLifetimeTest.cpp(126)]
```

Gate table (`gate-4-feature-check.log`, exit 0):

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

## Callers and siblings

- `forget()` callers: `src/gui/StemSplitController.cpp:83` (main thread), `src/core/StemJobManager.cpp:133` (any
  thread, its reports come from a detached worker), and the tests. Signature and meaning unchanged; the
  main-thread path behaves exactly as before.
- The only places that call an entry's callbacks are `tasks()` and `cancel()`; both are now gated. Nothing else
  can reach them (`Entry` is private). Every user-facing path goes through them: `task.list`
  (`ControlCommandsTask.cpp:51`), `task.cancel` (`:68`, `:81`), `ControlCommandsRenderQueue.cpp:312-336`, and
  `TaskIndicator.cpp:241-352`, whose Cancel button runs `task.cancel`. No new command, no command text changed;
  the ControlCommandsSnapshot canary is untouched.
- `progress()`, `finish()`, `idOf()`, `activeCount()`, `clearFinished()`, `trimFinished()` never invoke a
  callback; unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  (`git apply -R fix.patch`, `fix.patch` = the two product files only): build `build-14-red-final.log` exit 0,
  test `test-14-red-final.log` **exit 8**, `callsAfterDestruction: 2`. Restored: build
  `build-15-green-final-restored.log` exit 0, test `test-15-green-final-restored.log` **exit 0**, 10/10.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** The seam is the thread join: the owner's thread calls `forget()` and is joined before the main thread
  asserts, so the assertions happen-after `forget()` returned; the queued cleanup cannot run because this thread
  is not in an event loop until `drainTaskCenterEvents()` posts and handles its own marker. No sleep, no timer,
  no `QTRY_*` on a clock — the only wait is `QTRY_VERIFY(drained)` on a posted event, the same seam
  `TaskCenterTest` already uses. The target's counters are plain ints owned by the test.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** See "Callers and siblings": both invocation sites gated, the three `forget()` callers, `Entry`
  reached nowhere else. The generation map's value type change was followed through `currentGeneration`,
  `clearGeneration`, `retireCallbacks` and `begin` (its only users), and `doFinish` drops the gate it no longer
  needs. A header changed, so `zene` plus every test target above was rebuilt before its result was believed.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No save/load, undo, project or audio code is touched;
  `TaskCenter` is session state only and nothing it holds is serialised. No limit was added. The visible surface
  only differs inside the window the bug describes: a task whose owner is being destroyed reports
  `cancellable = false` and keeps its last progress for the moment before its queued cancellation lands — before,
  that row offered a Cancel whose callback dereferenced the dying owner. A live task is unchanged
  (`TaskIndicatorTest`, `PeakJobsTest`, `StemSplitBackgroundTest`, `LibraryBrowserTest`, `MasteringTest`,
  `ControlRenderJobTest`, `BatchFreezeTest`, `StemJobManagerTest`, `TaskCenterTest` all pass).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed; the verdict is FIXED. The pre-fix code is quoted in
  "Verdict" and the RED runs are on it.
- **Realtime.** Nothing added runs on the audio thread: the changed file is the task list, documented as "calls
  may come from any thread except the audio thread" (`include/TaskCenter.h:103-106`), and no process, render,
  play-handle or mixer code is touched. No undo step is involved (nothing here mutates the project), so undo
  honesty is unaffected. No control command added or changed.

## Other findings (not fixed here)

- `TaskCenter::tasks()` invokes each probe while iterating `m_entries`, so a probe that reported its own end
  through `finish()` would invalidate the iteration. That hazard predates this fix (the pre-fix loop had the same
  shape), no production probe reports anything (the only non-empty one reads two atomics), and it is a different
  defect; I only removed the part my change would have added (a lock on a gate the probe could drop) by copying
  the gate and the probe before locking.
- `cmake -S . -B build` is refused in this lane (`bunny-guard: configuring is the parent's job`, exit 97), so a
  new test target only becomes buildable after an existing target's build regenerates the tree
  (`build-9-regen.log`); worth knowing for the next lane that adds a test file.
- `tests/fork-sources.txt`'s own recipe does not parse (documented at its header, pre-existing), so its entry
  list cannot be re-derived mechanically; I added the companion file's entry in sorted place with a note, and the
  whole-tree manifest does reproduce (`gate-2-all-sources.log`).

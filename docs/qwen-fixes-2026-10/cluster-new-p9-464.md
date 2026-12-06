FIXED

# cluster new-p9-464 — forgetting a task owner off-thread left its callbacks callable after destruction

## Round 2: what was sent back, and what changed

Round 1 (commit `43e5f49ca4`) put a lifetime gate on each **generation**. The reviewer found two paths where a
callback could still escape it, and both are real:

1. **A superseded generation was lost.** `begin()` for an owner and local id that already had a task overwrote the
   mapped gate, while the old entry stayed listed (and callable) until the main thread ran the queued replacement.
   `forget()` scanned the map, retired only the new gate, and the old entry could still run its callbacks after
   `forget()` returned. Round-1 code: `begin()` replaced `m_generations[owner][localId]`,
   `retireCallbacks()` scanned only mapped gates, and the old entry was removed only by the queued `doBegin()`.
2. **A callback that ended its own task became unfindable.** `doFinish()` cleared the entry's callbacks and removed
   its generation from the map. When the task ended *inside* its own cancel or probe (a job that reports its end as
   it stops), the map no longer held the gate, so a concurrent off-thread `forget()` found nothing to wait on and
   could return while the call was still running against the owner. Round-1 code: `doFinish()` reset `entry->gate`
   and `clearGeneration()` dropped the map's copy, while the callback kept running under that gate.

The fix is now structural: **one `CallbackGate` per owner**, not per generation and not per task. Neither a
superseded local id nor a task that ends inside its own callback can take the gate out of the map — only `forget()`
retires it, and it does so while holding it. Every callback of that owner, of any generation and of any state, is
therefore behind the gate `forget()` finds.

## Evidence, current code

- `include/TaskCenter.h:155-159` — `CallbackGate { std::recursive_mutex mutex; bool retired; }`, one per owner.
- `include/TaskCenter.h:192` — `m_gates`: owner → its one gate, kept from the owner's first `begin()`.
- `src/core/TaskCenter.cpp:153-166` — `begin()` takes the owner's existing gate or installs one; it does **not**
  replace it, so superseding a local id cannot hide an older generation's callbacks.
- `src/core/TaskCenter.cpp:130-151` — `retireCallbacks()` locks the owner's gate and sets `retired` there, and only
  then takes the gate out of the map. Taking the lock is the wait: a callback that is running right now (any
  generation, or one that ended its own task inside itself) finishes first, and no later one starts. Retiring before
  the map slot is dropped also makes a `begin()` that races the `forget()` reuse the retired gate - its callbacks do
  not run, which is the safe direction (the round-2 draft erased first, and a racing `begin()` came out with live
  callbacks).
- `src/core/TaskCenter.cpp:234-239` — `forget()` calls `retireCallbacks(owner)` on the calling thread **before** it
  posts the cleanup; the queued `doForget()` (`:241-252`) still ends the tasks as cancelled.
- `src/core/TaskCenter.cpp:255-276` — `tasks()` reads a running probe under the owner's gate and reports a retired
  owner's tasks as not cancellable, with the progress they last reported, instead of calling the probe.
- `src/core/TaskCenter.cpp:290-303` — `cancel(int)` runs the cancel function under the owner's gate and returns
  `false` for a retired owner.
- `src/core/TaskCenter.cpp:218-232` — `doFinish()` drops the entry's own callbacks and its reference to the gate; it
  deliberately does **not** touch `m_gates`, which is what the round-1 code got wrong (review point 2).
- `include/TaskCenter.h:139-141`, `src/core/TaskCenter.cpp:315-327` — `callbacksKeptForTesting(owner)`: the testing
  seam the second regression reads (1 while a `forget()` on another thread would still have to wait for that owner's
  callbacks, 0 once they are all retired). House style: `SampleDecoder::decodeCallCountsForTesting`,
  `AudioDevice::setSampleRateForTesting`.

Why a gate and not a blocking round-trip: `QMetaObject::invokeMethod(..., Qt::BlockingQueuedConnection)` would
deadlock whenever the main thread is waiting for the worker that is destroying the owner (a `QThread::wait()` in a
destructor is exactly that shape). The gate waits only for a callback that is running now, which is the minimum the
guarantee requires. `retired` is read and written only under the gate mutex (no atomic needed, no data race); the
recursive mutex lets a callback report its own end, end its own task, or forget its own owner from inside itself.
The gate is taken outside `m_generationMutex` in both directions (the map is only copied from, never written, while
a gate is held), so there is no lock-order cycle.

Memory: `m_gates` holds one gate per owner that has ever begun a task and not forgotten it. In the product those are
the singletons that never go away (`RenderQueue`, `BrowserIndex`, `BatchFreeze`, the mastering run store, the video
extraction owner) plus `StemJobManager`/`StemSplitController` until their destructors call `forget()`; a forgotten
owner's entry is erased, and the next `begin()` gets a fresh gate. Growth is per owner address, not per task.

## Regression tests

Three cases, in two files; the first two are the round-1 regression and its sibling, unchanged in intent.

| Case | File | What it drives |
|---|---|---|
| `forgettingAnOwnerOffThreadStopsItsCallbacks` (`:107`) | `tests/src/core/TaskCenterOwnerLifetimeTest.cpp` | the original defect: a job, an off-thread `forget()`, then `tasks()`/`cancel()` before any event runs |
| `aSupersededGenerationIsForgottenWithTheRest` (`:147`) | same file | review point 1: a replacement begun on the owner's worker, so the old entry is still listed and callable, then `forget()` on that worker; `cancel()` and `tasks()` must not reach the old generation's callbacks |
| `aCallbackThatEndsItsOwnTaskStaysGuarded` (`:62`) | `tests/src/core/TaskCenterCallbackGateTest.cpp` | review point 2: a cancel that finishes its own task, read through `callbacksKeptForTesting()`: 1 while the call is running (a `forget()` would wait for it), 0 after `forget()`, and 1 again for the owner's next job |

Determinism: no sleeps, no wall clock. The first two cases use the thread join as the ordering edge (`forget()` has
returned on the owner's thread) and a posted marker for the queued cleanup (`QTRY_VERIFY` on that marker, the seam
`TaskCenterTest` already uses). The third runs entirely on one thread: the cancel callback is invoked synchronously
by `cancel()` and reads the seam between its own `finish()` and its return. The owner's destruction is a flag the
callbacks record, so a failing run reports the use-after-free instead of crashing.

The second file exists because the seam-based case cannot be built without the fix (see 4b below), and the
behavioural cases must stay buildable without it.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-464.r2/logs`. Builds ran in the worktree, `ctest` in
`<worktree>/build/tests`; no command was piped into the exit code it reports.

| Step | Command | EXIT |
|---|---|---:|
| manifests reproduce | `bash tests/all-sources-reproduce.sh > gate-1-all-sources.log 2>&1` | 0 (`REPRODUCES`) |
| tree regenerated for the new target | `cmake --build build --target TaskCenterTest -j4 > build-1-regen.log 2>&1` | 0 |
| GREEN build (first try) | `cmake --build build --target zene TaskCenterOwnerLifetimeTest TaskCenterCallbackGateTest -j4 > build-2-green.log 2>&1` | **2** — my seam lambda used `&m_owner` without capturing `this` (`'this' was not captured for this lambda function`, TaskCenterCallbackGateTest.cpp:71) |
| GREEN build | same after `[this, ...]` → `build-3-green.log` | 0 |
| GREEN test | `ctest -R '^(TaskCenterOwnerLifetimeTest\|TaskCenterCallbackGateTest)$' --output-on-failure > test-1-green.log 2>&1` | **0** (2/2) |
| product patch saved | `git diff -- include/TaskCenter.h src/core/TaskCenter.cpp > fix.patch` | 0 (152 lines) |
| patch reversed | `git apply -R fix.patch` | 0 |
| RED build, behavioural file | `cmake --build build --target TaskCenterOwnerLifetimeTest -j4 > build-4-red-behaviour.log 2>&1` | 0 |
| **RED test (review point 1)** | `ctest -R '^TaskCenterOwnerLifetimeTest$' --output-on-failure > test-2-red-behaviour.log 2>&1` | **8** — `Actual (first.callsAfterDestruction): 2`, `Loc: TaskCenterOwnerLifetimeTest.cpp(172)` |
| RED build, seam file | `cmake --build build --target TaskCenterCallbackGateTest -j4 > build-5-red-seam.log 2>&1` | **2** — `'class lmms::TaskCenter' has no member named 'callbacksKeptForTesting'` |
| **control: round-1 behaviour + read-only seam** | added a read-only `callbacksKeptForTesting()` to the reverted tree and nothing else, `cmake --build build --target TaskCenterCallbackGateTest -j4 > build-6-control-seam.log 2>&1` | 0 |
| final product patch saved | `git diff HEAD~1 -- include/TaskCenter.h src/core/TaskCenter.cpp > fix-round2.patch` (the whole round-2 product change, hardening included) | 0 (153 lines) |
| patch reversed (final code) | `git apply -R fix-round2.patch` | 0 |
| **RED, final product code** | `cmake --build build --target TaskCenterOwnerLifetimeTest -j4 > build-10-red-final.log 2>&1`, then `ctest -R '^TaskCenterOwnerLifetimeTest$' --output-on-failure > test-7-red-final.log 2>&1` | 0 / **8** |
| patch restored | `git apply fix-round2.patch` | 0 |
| **GREEN, final product code** | `cmake --build build --target zene TaskCenterOwnerLifetimeTest TaskCenterCallbackGateTest TaskCenterTest TaskIndicatorTest PeakJobsTest -j4 > build-11-green-restored.log 2>&1`, then `ctest -R '^(...five...)$' --output-on-failure > test-8-green-restored.log 2>&1` | 0 / **0** (5/5) |
| **control RED (review point 2)** | `ctest -R '^TaskCenterCallbackGateTest$' --output-on-failure > test-3-control-seam.log 2>&1` | **8** — `Actual (keptWhileRunning): 0`, `Expected (1)`, `Loc: TaskCenterCallbackGateTest.cpp(76)` |
| control removed / fix restored | `git diff ... > control-instrumented-round1.patch`, `git apply -R control-instrumented-round1.patch`, `git apply fix.patch` | 0 / 0 / 0 |
| GREEN build, restored | `cmake --build build --target zene TaskCenterOwnerLifetimeTest TaskCenterCallbackGateTest TaskCenterTest TaskIndicatorTest PeakJobsTest -j4 > build-7-green-restored.log 2>&1` | 0 |
| GREEN test | `ctest -R '^(TaskCenterOwnerLifetimeTest\|TaskCenterCallbackGateTest\|TaskCenterTest\|TaskIndicatorTest\|PeakJobsTest)$' --output-on-failure > test-4-green-restored.log 2>&1` | **0** (5/5) |
| family build | `cmake --build build --target StemJobManagerTest StemSplitBackgroundTest BatchFreezeTest ControlRenderJobTest MasteringTest LibraryBrowserTest -j4 > build-8-family.log 2>&1` | 0 |
| family test | `ctest -R '^(...all eleven...)$' --output-on-failure > test-9-green-family-final.log 2>&1` (final code) | **0** (11/11) |
| gates | `FEATURE_CHECK_LOG_DIR=.../feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-3-feature-check.log 2>&1` (final code) | **0** |

RED failure text for review point 1 (the same failure in `test-2-red-behaviour.log` and, on the final code, `test-7-red-final.log`):

```
FAIL!  : TaskCenterOwnerLifetimeTest::aSupersededGenerationIsForgottenWithTheRest() Compared values are not the same
   Actual   (first.callsAfterDestruction): 2
   Expected (0)                          : 0
   Loc: [../../tests/src/core/TaskCenterOwnerLifetimeTest.cpp(172)]
```

RED failure text for review point 2 (`test-3-control-seam.log`, round 1's behaviour with only the read-only seam
added — round 1's code has no seam, so the un-instrumented build stops at the compile error quoted above):

```
FAIL!  : TaskCenterCallbackGateTest::aCallbackThatEndsItsOwnTaskStaysGuarded() Compared values are not the same
   Actual   (keptWhileRunning): 0
   Expected (1)               : 1
   Loc: [../../tests/src/core/TaskCenterCallbackGateTest.cpp(76)]
```

Gate table (`gate-3-feature-check.log`, exit 0):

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

## Test matrix

| Path | Covered by | Result |
|---|---|---|
| normal (forget on the main thread drops callbacks now) | `TaskCenterTest::anOwnerGoingAwayEndsItsTasks` | pass |
| normal (a live owner's cancel and probe still run) | `TaskCenterTest::cancelRunsTheJobsOwnCancel`, `aProbeIsReadWhenTheListIs`, `TaskIndicatorTest` | pass |
| failure 1 (owner destroyed off-thread) | `forgettingAnOwnerOffThreadStopsItsCallbacks` | RED 8 / GREEN 0 |
| failure 2 (a replacement generation still listed at the forget) | `aSupersededGenerationIsForgottenWithTheRest` | RED 8 / GREEN 0 |
| failure 3 (a callback that ends its own task) | `aCallbackThatEndsItsOwnTaskStaysGuarded` | control RED 8 / GREEN 0 |
| reconfiguration (the owner's next job is guarded again) | last block of `forgettingAnOwnerOffThreadStopsItsCallbacks` and of `aCallbackThatEndsItsOwnTaskStaysGuarded` | pass |
| exhaustion (generation reuse, stale tokens, `MaxFinished` trimming) | `aLateFinishDoesNotEndAReusedLocalId`, `aLateProgressDoesNotChangeAReusedLocalId`, `theListKeepsABoundedHistory` | pass |
| other owners (`forget(A)` must not touch B) | every case uses its own owner address; the whole family keeps its own | pass |
| audio thread | nothing here is on it: `TaskCenter` documents itself as off-limits to the audio thread and no process, render, play-handle or mixer code is touched | n/a |
| platform build | `std::recursive_mutex` and `std::shared_ptr` only, over `unordered_map`/`vector`; no Qt-6-only API, no POSIX call, no `std::filesystem` | builds here (GCC 16.2.1, Qt 6.12) |

## Callers and siblings

- `forget()` callers: `src/gui/StemSplitController.cpp:83` (main thread), `src/core/StemJobManager.cpp:133` (any
  thread; its reports come from a detached worker), and the tests. Signature and meaning unchanged.
- The only places that call an entry's callbacks are `tasks()` and `cancel()`, both now under the owner's gate;
  nothing else can reach them (`Entry` is private). Every user-facing path goes through them: `task.list`
  (`ControlCommandsTask.cpp:51`), `task.cancel` (`:68`, `:81`), `ControlCommandsRenderQueue.cpp:312-336`, and
  `TaskIndicator.cpp:241-352`, whose Cancel button runs `task.cancel`. No command was added or reworded.
- A cancel function or probe that ends its own task, or reports progress, still runs with the recursive gate held —
  `StemSplitController::cancelPreparation` calls `finish()` from inside its own cancel, the case review point 2
  describes, and it passes through the same gate.
- `progress()`, `finish()`, `idOf()`, `activeCount()`, `clearFinished()`, `trimFinished()` invoke no callback;
  unchanged.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Review point 1:
  the whole round-2 product change reversed (`git apply -R fix-round2.patch`, exit 0) → build
  `build-10-red-final.log` exit 0, test `test-7-red-final.log` **exit 8**, `first.callsAfterDestruction: 2`;
  restored (`git apply fix-round2.patch`, exit 0) → `test-8-green-restored.log` **exit 0** (5/5). The same
  failure was seen earlier in the round on the committed round-2 code (`test-2-red-behaviour.log`, exit 8). Review point 2:
  the reversal removes the seam, so the case cannot compile (`build-5-red-seam.log` exit 2, quoted above); the
  control run — round 1's product behaviour plus the read-only seam, nothing else — fails at assertion level
  (`test-3-control-seam.log` **exit 8**, `keptWhileRunning: 0`), and the same case passes with the fix
  (`test-1-green.log`, exit 0).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  Cases 1-2: the join of the `std::thread` that calls `forget()` is the happens-before edge, and the queued cleanup
  is drained through a posted marker (`QTRY_VERIFY(drained)`, the same seam `TaskCenterTest` uses). Case 3: one
  thread only — `cancel()` invokes the callback synchronously, and the case reads the seam between the callback's
  own `finish()` and its return. No sleep, no timer, no polling on a clock; the callbacks record into plain ints the
  test owns.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** Both review points are closed by moving the gate to the owner: a superseded local id keeps the
  same gate (`begin()`, `:153`), and nothing but `forget()` removes it, so a task that ends inside its callback
  (`doFinish()`, `:218`) cannot unhook it. The invocation sites (`tasks()`, `cancel()`), the three `forget()`
  callers, and the generation map's users (`currentGeneration`, `clearGeneration`, `begin`, `doBegin`) were all
  followed. A header changed, so `zene` and every test target above was rebuilt before its result was believed.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No save/load, undo, project or audio code is touched;
  `TaskCenter` is session state only and nothing it holds is serialised. No limit was added. The only visible
  difference is inside the window the bug describes: a task whose owner is being forgotten reports
  `cancellable = false` and keeps its last progress until the queued cancellation lands — before, that row offered
  a Cancel whose callback dereferenced the dying owner. A live task is unchanged (`TaskCenterTest`,
  `TaskIndicatorTest`, `PeakJobsTest`, `StemJobManagerTest`, `StemSplitBackgroundTest`, `BatchFreezeTest`,
  `ControlRenderJobTest`, `MasteringTest`, `LibraryBrowserTest` all pass).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** Not claimed; the verdict is FIXED, and the RED runs above are on the previous code.
- **Realtime.** Nothing added runs on the audio thread: the changed file is the task list, documented as "calls
  may come from any thread except the audio thread" (`include/TaskCenter.h:103-106`), and no process, render,
  play-handle or mixer code is touched. No undo step is involved (nothing here mutates the project). No control
  command added or changed, so the ControlCommandsSnapshot canary does not move.
- **The untracked `Testing/` directory** noted by the reviewer was not created or touched by this work; nothing in
  this diff adds it, and `git status` is clean apart from the files named in the commit.

## Other findings (not fixed here)

- With one gate per owner, a `begin()` that races a `forget()` for the same owner is handed the gate `forget()` is
  retiring, so that task's callbacks never run. That is deliberate and the safe direction (the alternative is a
  callback that outlives the owner); a thread that begins a task while destroying its owner asks for both at once.
- `TaskCenter::tasks()` invokes each probe while iterating `m_entries`, so a probe that reported its own end
  through `finish()` would invalidate the iteration. That hazard predates this work (the pre-fix loop had the same
  shape), and no production probe reports anything (the only non-empty one reads two atomics).
- `cmake -S . -B build` is refused in this lane (`bunny-guard: configuring is the parent's job`, exit 97), so a new
  test target only becomes buildable after an existing target's build regenerates the tree (`build-1-regen.log`).
- `tests/fork-sources.txt`'s own recipe does not parse (documented at its header, pre-existing), so its entry list
  cannot be re-derived mechanically; the two new entries were added in sorted place and the whole-tree manifest does
  reproduce (`gate-1-all-sources.log`).

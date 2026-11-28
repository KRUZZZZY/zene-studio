FIXED

# Cluster new-p17-223: a dropped bus edit can still be reported as an accepted play handle

## Verdict: REAL (now FIXED)

Before the fix, `AudioEngine::addPlayHandle()` (`src/core/AudioEngine.cpp:1762`) did three things in this order:
1. It pushed the handle onto the staging list `m_newPlayHandles`.
2. It called the bus's `addPlayHandle()`, which returned `void`.
3. It returned `true`.

`AudioBusHandle::postPlayHandleEdit()` (`src/core/AudioBusHandle.cpp:323`) can drop an add silently in two places:
- **Realtime drop** (`AudioBusHandle.cpp:338-345`). The caller is under `RealtimeScope`, not in a render stage. The worker deferral buffer is unavailable or full (`AudioEngineWorkerThread::deferPlayHandleEdit`, `src/core/AudioEngineWorkerThread.cpp:90-100`). The bounded `m_playHandleEdits` queue is full. The edit is counted and discarded.
- **Deferral-storage drop** (`AudioBusHandle::applyPlayHandleEdit`, `AudioBusHandle.cpp:402-419`). The owner stage applies the add directly. The list is at capacity and the fixed deferral storage is full. The edit is counted and discarded.

In both cases the engine still staged the handle and reported success. The render then processed a handle that its bus never lists, so the bus never mixed or released its output. The regression test reproduced this before the fix: `addPlayHandle` returned true and left the handle staged (this session: `L/test-10.log`, below).

## Fix

This follows the round-1 diagnostic checkpoint. The engine gets the bus's answer before the handle is published, so nothing needs undoing.
- **`include/LocklessList.h:66-106`**: `push()` is split in two:
  - `reserve()` allocates from the allocator and constructs an unlinked element. It is lock-free and returns nullptr when the allocator is exhausted.
  - `publish()` is the unchanged CAS link loop.

  `push()` calls both, so it behaves exactly as before for every other user. An unused reservation goes back through the existing `free()`.
- **`include/AudioBusHandle.h` / `src/core/AudioBusHandle.cpp`**: `addPlayHandle()`, `postPlayHandleEdit()` and `applyPlayHandleEdit()` now return `bool`.
  - They return `false` only on the realtime drop (`AudioBusHandle.cpp:344`) and on the deferral-storage drop (`AudioBusHandle.cpp:416`).
  - Every other path returns `true`: owner-stage apply, worker deferral, queue push, waiting push, producer drain, and every removal.
  - `removePlayHandle()`, `removePlayHandleUnderEngineChangeLock()` and the queue drain in `applyPlayHandleEdits()` discard the result explicitly.
- **`src/core/AudioEngine.cpp:1772-1782`**: `addPlayHandle()` now runs in three steps:
  1. It reserves the staging element. On failure it keeps the existing handling.
  2. It posts the bus add.
  3. If the bus accepts, it publishes the element and returns `true`. If the bus refuses, it frees the reserved element and follows the existing per-type rule:
     - `InputMonitorHandle` returns `false`, and its caller keeps ownership.
     - Every other type goes to `disposePlayHandle(handle, RealtimeScope::isActive())` and returns `false`.

Realtime: the new path does only what the old path did. That is a lock-free allocator alloc, a CAS loop, and on refusal a lock-free allocator free (the render already calls `m_newPlayHandles.free()` on the audio thread, `AudioEngine.cpp:1104`). It does not lock, wait or log. Disposal on refusal is the same disposal the old code already used for a staging failure.

Ordering: the bus may now list the handle a moment before the engine stages it. The bus skips a handle whose buffer is null (`AudioBusHandle.cpp:245-260`, `ph->buffer().data() != nullptr`). So a listed handle that has not been rendered yet adds nothing to the mix.

Local TSan does not run on this machine. The concurrency argument comes from the design only:
- `reserve()` touches only the thread-safe allocator.
- `publish()` is the same release-CAS that `push()` used.
- No other thread can see a reserved element until it is published.

Callers checked:
- `AudioBusHandle::addPlayHandle` has one product caller (`AudioEngine.cpp:1776`). The test callers in `tests/src/core/FrozenTakeHandoffTest.cpp:516,535` ignore the result and still compile (`FrozenTakeHandoffTest` built and passed, `L/test-12.log`).
- `applyPlayHandleEdit` callers: owner stage (its result is returned), producer drain (its result is returned), engine-lock removal (discarded), queue drain (discarded), worker drain `AudioEngineWorkerThread.cpp:115` (discarded; see Other findings).
- `LocklessList::push` keeps its signature and behaviour.

## Regression test

`tests/src/core/AudioBusPlayHandleQueueTest.cpp:269` `realtimeAddRefusedByFullBusQueueIsNotStaged`:
1. It fills a bus's edit queue (`PlayHandle::MaxNumber` edits).
2. On a plain `std::thread` under `RealtimeScope` (no worker deferral buffer, no render stage), it calls `Engine::audioEngine()->addPlayHandle()` with a counted heap handle on that bus.
3. It asserts three things: the call returns false, the handle is not in `m_newPlayHandles`, and the engine disposed it exactly once.

It cleans up before asserting, so the run without the fix does not leak or leave a dangling pointer. It is deterministic: the thread is joined, with no sleeps or timing.

## Round 3: file-length gate and the moved tests

Once the round-2 fix was in, the file-length gate failed: `NEW: new file over 500 lines: tests/src/core/AudioBusPlayHandleQueueTest.cpp`. The gate counts code lines. The base file was just under 500, and the regression test pushed it to 546 (`logs/filelength-1.log`).

The regression test needs `AudioEngine`'s test-only friend (`include/AudioEngine.h:727`, `friend class ::AudioBusPlayHandleQueueTest`) to inspect `m_newPlayHandles`, so it stays in that file. Instead, two self-contained cluster new-p15-253 tests were moved into a new file, `tests/src/core/AudioBusConstructionTest.cpp`:
- `realtimeBusConstructionAllocatesNothing`
- `realtimeStandaloneBusNameIsStaticAcrossConstructions`

They use only public engine and bus API. Their bodies are byte-for-byte the same as before; I checked this by diffing the removed lines against the new file. They keep the same fixture (`Engine::init(true)`, stopped device).

The new file is registered in three places:
- `tests/CMakeLists.txt:608`
- `tests/fork-sources.txt`
- `tests/all-sources.txt`

Both tests still pass (`logs/move-test-1.log`, `logs/test-12.log`). The new test itself was also shortened by three code lines, with no change in behaviour.

## Commands and EXIT codes (this session; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-223.r3/logs`, L below)

| # | Command | EXIT | Result |
|---|---|---|---|
| move build | `cmake --build build --target AudioBusConstructionTest AudioBusPlayHandleQueueTest -j4 > L/move-build-2.log 2>&1` | 0 | built |
| move test | `cd build/tests && ctest -R "AudioBusConstructionTest\|AudioBusPlayHandleQueueTest" --output-on-failure > L/move-test-1.log 2>&1` | 0 | 100% tests passed out of 2 |
| 4b patch | `git diff HEAD~2 -- include/LocklessList.h include/AudioBusHandle.h src/core/AudioBusHandle.cpp src/core/AudioEngine.cpp > L/fix.patch` | 0 | |
| 4b revert | `git apply -R L/fix.patch` | 0 | |
| 4b revert build | `cmake --build build --target zene AudioBusPlayHandleQueueTest -j4 > L/build-10.log 2>&1` | 0 | built |
| 4b RED | `cd build/tests && ctest -R AudioBusPlayHandleQueueTest --output-on-failure > L/test-10.log 2>&1` | 8 | `FAIL!  : AudioBusPlayHandleQueueTest::realtimeAddRefusedByFullBusQueueIsNotStaged() '!accepted' returned FALSE. (addPlayHandle reported a handle whose bus edit was dropped as accepted)`; 0% tests passed, 1 tests failed out of 1 |
| 4b re-apply | `git apply L/fix.patch` (then `git diff --stat HEAD -- include src` printed nothing) | 0 | |
| GREEN build | `cmake --build build --target zene AudioBusPlayHandleQueueTest AudioBusConstructionTest AudioBusHandleTest FrozenTakeHandoffTest MixerConcurrencyTest AudioEngineTeardownTest AudioEngineNullRenderTest SampleClipWindowTest SamplePatternPassWindowTest -j4 > L/build-11.log 2>&1` | 0 | built |
| 4b GREEN | `cd build/tests && ctest -R AudioBusPlayHandleQueueTest --output-on-failure > L/test-11.log 2>&1` | 0 | 100% tests passed out of 1 |
| family | `cd build/tests && ctest -R "AudioBusPlayHandleQueueTest\|AudioBusConstructionTest\|AudioBusHandleTest\|FrozenTakeHandoffTest\|MixerConcurrencyTest\|AudioEngineTeardownTest\|AudioEngineNullRenderTest\|SampleClipWindowTest\|SamplePatternPassWindowTest" --output-on-failure -j4 > L/test-12.log 2>&1` | 0 | 100% tests passed out of 9 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-3.log 2>&1` | 0 | table below |

Gate table (`L/gates-3.log`):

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

Registration: the four changed inherited product files each have a `cluster new-p17-223` entry in `tests/upstream-modifications.txt`. The new test file is in `tests/fork-sources.txt` and `tests/all-sources.txt`. Both gates pass.

Delegation: Sonnet moved the two new-p15-253 tests into `AudioBusConstructionTest.cpp`, registered the file, and ran its build, test and three gates (`move-*.log`). Haiku ran the step-4b revert, re-apply and family sequence (`build-10/11`, `test-10/11/12`). I did the diagnosis, the fix design, the test compaction, the review of both diffs (I diffed the moved bodies against the removed lines), the gate run, this report, the manifest and the commit. DeepSeek was not used. The round-2 fix and test were written in round 2: Sonnet wrote the test, and I made the product edits.

## Other findings

- Follow-up (out of scope, as the checkpoint says): an add that was already accepted and queued can still be dropped later. This happens when it is applied (`AudioBusHandle::applyPlayHandleEdits` queue drain, and the worker deferral drain `AudioEngineWorkerThread.cpp:115`) and the list and the deferral storage are both full. By then `addPlayHandle()` has already returned true. The drop is counted (`droppedPlayHandleEdits`), but the engine still owns a handle that is not listed. A bounded fix belongs in a separate job, for example having the bus's render-time drop tell the engine to remove that handle.

## Self-check

- **Fails without the fix, passes with it.** Step 4b ran this session.
  - With the fix reverted (`git apply -R L/fix.patch`, rebuild `zene AudioBusPlayHandleQueueTest`), `ctest -R AudioBusPlayHandleQueueTest` gave EXIT=8 (`L/test-10.log`). The failure was `FAIL! ... realtimeAddRefusedByFullBusQueueIsNotStaged() '!accepted' returned FALSE`.
  - With the fix re-applied and rebuilt, it gave EXIT=0, 100% of 1 passed (`L/test-11.log`).
- **Deterministic.** The test has no sleeps, clocks or racing threads.
  - It fills the bus edit queue directly: `PlayHandle::MaxNumber` pushes into `m_playHandleEdits`, through `#define private public` on `AudioBusHandle.h`.
  - It makes the single `addPlayHandle()` call on a `std::thread` under `RealtimeScope`, and joins that thread before reading any state.
  - That plain thread has no worker deferral buffer, so the realtime queue-full drop (`src/core/AudioBusHandle.cpp:338-344`) is reached every time.
  - It restores the engine and the bus before asserting.
- **At the cause and complete.** `AudioEngine::addPlayHandle` (`src/core/AudioEngine.cpp:1772-1782`) gets the bus's answer before it publishes the staging element.
  - Both drop sites return false: `AudioBusHandle.cpp:344` (realtime) and `:416` (deferral storage). Every other path returns true, and removals discard the value explicitly.
  - `LocklessList::push` (`include/LocklessList.h:65-74`) keeps its contract. It now calls `reserve()` (`:78`) and then `publish()` (`:98`).
  - `AudioEngine::addPlayHandle` is the only product caller of the bus add. A bus refusal follows the existing per-type refusal rule.
  - A queued add can still be dropped later, when it is applied. Per the checkpoint, that is a separate bounded follow-up (see Other findings).
- **No collateral damage.**
  - No serialization or load path is touched, and no new limit is added.
  - The 9-suite family passes (`L/test-12.log`).
  - The audio thread gains no allocation, lock, wait or log: only the lock-free allocator alloc/free and the same CAS loop.
  - No control command was added.
  - The two moved tests keep their bodies unchanged and still run.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED. The RED run with the product change reverted (`L/test-10.log`, EXIT=8) shows the bug on the unfixed code. There, `addPlayHandle` returned true for a handle whose bus add was dropped.
- **No test skip.** The new test and the moved tests contain no `QSKIP` or `QEXPECT_FAIL`.
- **Gates.** `feature_check.py` gave EXIT=0, and all 8 rows PASS (`L/gates-3.log`).
- **State sequence** (the `AudioEngine*` change), driven by `AudioBusPlayHandleQueueTest::realtimeAddRefusedByFullBusQueueIsNotStaged`, in this order:
  1. The bus edit queue is full (MaxNumber edits) and the engine staging list is empty.
  2. A realtime `addPlayHandle` finds the bus refusing the add.
  3. `addPlayHandle` returns false, nothing is staged, and the handle has been disposed once.
  4. The queue is drained and the bus list cleared (clean engine).

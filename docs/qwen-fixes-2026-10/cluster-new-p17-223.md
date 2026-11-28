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

In both cases the engine still staged the handle and reported success. The render then processed a handle that its bus never lists, so the bus never mixed or released its output. The regression test reproduced this before the fix: `addPlayHandle` returned true and left the handle staged (log `test-1.log` / `test-8.log`, below).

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
- `AudioBusHandle::addPlayHandle` has one product caller (`AudioEngine.cpp:1776`). The test callers in `tests/src/core/FrozenTakeHandoffTest.cpp:516,535` ignore the result and still compile (`FrozenTakeHandoffTest` built and passed, `test-7.log`).
- `applyPlayHandleEdit` callers: owner stage (its result is returned), producer drain (its result is returned), engine-lock removal (discarded), queue drain (discarded), worker drain `AudioEngineWorkerThread.cpp:115` (discarded; see Other findings).
- `LocklessList::push` keeps its signature and behaviour.

## Regression test

`tests/src/core/AudioBusPlayHandleQueueTest.cpp:271` `realtimeAddRefusedByFullBusQueueIsNotStaged`:
1. It fills a bus's edit queue (`PlayHandle::MaxNumber` edits).
2. On a plain `std::thread` under `RealtimeScope` (no worker deferral buffer, no render stage), it calls `Engine::audioEngine()->addPlayHandle()` with a counted heap handle on that bus.
3. It asserts three things: the call returns false, the handle is not in `m_newPlayHandles`, and the engine disposed it exactly once.

It cleans up before asserting, so the run without the fix does not leak or leave a dangling pointer. It is deterministic: the thread is joined, with no sleeps or timing.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-223.r2/logs`)

| # | Command | EXIT | Result |
|---|---|---|---|
| RED (test only, no fix) | `cmake --build build --target AudioBusPlayHandleQueueTest -j4 > logs/build-1.log` | 0 | built |
| RED | `cd build/tests && ctest -R AudioBusPlayHandleQueueTest --output-on-failure > logs/test-1.log` | 8 | `FAIL! realtimeAddRefusedByFullBusQueueIsNotStaged() '!accepted' returned FALSE`; Totals 17 passed, 1 failed |
| full build | `cmake --build build -j4 > logs/build-2.log` | 97 | refused by the build guard ("build a named target"); named targets used instead |
| GREEN build | `cmake --build build -j4 --target zene AudioBusPlayHandleQueueTest AudioBusHandleTest FrozenTakeHandoffTest MixerConcurrencyTest AudioEngineTeardownTest AudioEngineNullRenderTest SampleClipWindowTest SamplePatternPassWindowTest > logs/build-5.log` | 0 | built |
| GREEN | `ctest -R AudioBusPlayHandleQueueTest --output-on-failure > logs/test-6.log` | 0 | 100% tests passed out of 1 |
| family | `ctest -R "AudioBusPlayHandleQueueTest\|AudioBusHandleTest\|FrozenTakeHandoffTest\|MixerConcurrencyTest\|AudioEngineTeardownTest\|AudioEngineNullRenderTest\|SampleClipWindowTest\|SamplePatternPassWindowTest" --output-on-failure -j4 > logs/test-7.log` | 0 | 100% tests passed out of 8 |
| 4b revert | `git diff -- include/LocklessList.h include/AudioBusHandle.h src/core/AudioBusHandle.cpp src/core/AudioEngine.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | |
| 4b revert build | `cmake --build build -j4 --target zene AudioBusPlayHandleQueueTest > logs/build-6.log` | 0 | |
| 4b RED | `ctest -R AudioBusPlayHandleQueueTest --output-on-failure > logs/test-8.log` | 8 | 0% passed, 1 failed; `FAIL! ... '!accepted' returned FALSE. (addPlayHandle reported a handle whose bus edit was dropped as accepted)` |
| 4b re-apply | `git apply logs/fix.patch` | 0 | |
| 4b re-apply build | `cmake --build build -j4 --target zene AudioBusPlayHandleQueueTest > logs/build-7.log` | 0 | |
| 4b GREEN | `ctest -R AudioBusPlayHandleQueueTest --output-on-failure > logs/test-9.log` | 0 | 100% tests passed out of 1 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log` | 1 | BLOCKED by the environment, see below |

**Gates step: BLOCKED (environment).** `feature_check.py` printed no PASS/FAIL table. It crashed before running any gate, because the lane's command guard refused the script's own baseline checkout. Copied from `logs/gates-1.log`:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
  File "/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9...']' returned non-zero exit status
```

The brief says a refused command means stop that step and report it rather than work around it, so the gates were not run another way. Unverified as a result: the CCN, file-length, registration and RT-safety gate verdicts. What I checked by hand:
- The changed functions stay small. `AudioEngine::addPlayHandle` gains one `if`. `LocklessList::reserve` and `publish` each have one branch or loop.
- No new product file was added.
- The four inherited files are registered.

Registration: the four changed inherited files each have a `cluster new-p17-223` entry in `tests/upstream-modifications.txt`, and the file ends with a newline. The test file is already registered in `tests/fork-sources.txt` and `tests/CMakeLists.txt:606`.

Delegation: Sonnet wrote the regression test and ran the RED build and test (`build-1.log`, `test-1.log`). Haiku's first run stopped because the build guard refuses full builds. Its second run did the named-target GREEN build, the family run and the full 4b revert/re-apply sequence (`build-5..7`, `test-6..9`). I did the diagnosis, the fix design and its implementation (four small edits), registration, review of each diff and log, the gates, this report, the manifest and the commit. DeepSeek was not used.

## Other findings

- Follow-up (out of scope, as the checkpoint says): an add that was already accepted and queued can still be dropped later. This happens when it is applied (`AudioBusHandle::applyPlayHandleEdits` queue drain, and the worker deferral drain `AudioEngineWorkerThread.cpp:115`) and the list and the deferral storage are both full. By then `addPlayHandle()` has already returned true. The drop is counted (`droppedPlayHandleEdits`), but the engine still owns a handle that is not listed. A bounded fix belongs in a separate job, for example having the bus's render-time drop tell the engine to remove that handle.

## Self-check

- **Fails without the fix, passes with it.** These exit codes come from `logs/test-8.log` and `logs/test-9.log` (step 4b):
  - Fix reverted (`git apply -R logs/fix.patch`, rebuild `zene AudioBusPlayHandleQueueTest`): `ctest -R AudioBusPlayHandleQueueTest` EXIT=8. The failure is `FAIL! realtimeAddRefusedByFullBusQueueIsNotStaged() '!accepted' returned FALSE`.
  - Fix re-applied and rebuilt: EXIT=0, 100% of 1 passed.

  The first RED run, before any product edit, also failed: `logs/test-1.log`, EXIT=8.
- **Deterministic.** The test has no sleeps, clocks or racing threads.
  - It sets up the full-queue state directly through the existing white-box access (`#define private public` for `AudioBusHandle`, and `friend class AudioBusPlayHandleQueueTest` in `AudioEngine`). It pushes `PlayHandle::MaxNumber` edits into `m_playHandleEdits`.
  - It runs the single `addPlayHandle()` call on a `std::thread` under `RealtimeScope` and joins it before reading any state.
  - The plain thread has no worker deferral buffer, so `deferPlayHandleEdit` returns false at `AudioEngineWorkerThread.cpp:93`. The queue-full realtime drop at `AudioBusHandle.cpp:338-345` is therefore reached every time.
- **At the cause and complete.** The drop now reaches the engine before the handle is published. Every caller and sibling was checked (see the "Callers checked" list under Fix):
  - Both drop sites return false. These are the realtime queue-full drop (`AudioBusHandle.cpp:344`) and the deferral-storage drop (`:416`). The deferral-storage drop reaches `addPlayHandle` through the owner-stage path (`:327-330`) and the producer-drain path.
  - Every other path returns true. Removals ignore the value explicitly.
  - `AudioEngine::addPlayHandle` is the only product caller of the bus add. Its existing per-type refusal rule (InputMonitorHandle returns false and its caller keeps ownership; other types are disposed) is applied unchanged to a bus refusal.
  - `LocklessList::push` keeps its contract for every other list user.
  - The remaining gap is a drop of an add that was already accepted and is applied later. It is listed under Other findings as a bounded follow-up, as the checkpoint instructed.
- **No collateral damage.**
  - Nothing touches serialization or project loading.
  - No limit or check was added. The bus refuses only in the two cases where it was already dropping the edit, so callers that used to succeed still succeed (the 8-suite family passes, `logs/test-7.log`, EXIT=0).
  - Nothing new runs on the audio thread: no allocation, lock, wait or log. Only the lock-free allocator alloc/free and the same CAS are used.
  - No control command was added.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED. The RED runs (`test-1.log`, `test-8.log`) show the bug on the unfixed code.
- **Gates.** `feature_check.py` was run twice (`logs/gates-1.log`, `logs/gates-2.log`, EXIT=1 both times). It cannot run in this lane: the command guard refuses the script's own `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` before any gate executes. This is an environment block, not a gate result. The gate table is therefore unverified this session and must be re-run where that checkout is allowed (the train). It was not worked around.

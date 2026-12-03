FIXED

# cluster new-p17-222: a queued removal can miss a newly staged play handle

## Verdict: REAL

`AudioEngine::removePlayHandle()` (src/core/AudioEngine.cpp, `removePlayHandle`) takes the queued path
(`m_playHandlesToRemove.push_back`) whenever the caller is not on the handle's affinity thread. A handle that
`addPlayHandle()` has just pushed onto `m_newPlayHandles` is in neither `m_playHandles` nor the capacity-deferred
array. `renderStageNoteSetup()` (src/core/AudioEngine.cpp, the `it_rem` loop) searched only those two, then
unconditionally erased the request. The same period's final drain of `m_newPlayHandles` then promoted the handle,
so it played after it had been removed (and, for a track handle, could outlive its track).

Red evidence (before the fix): the two new tests fail, see `test-red.log` below.

## Fix

- `src/core/AudioEngine.cpp`: new `AudioEngine::removeStagedPlayHandle()` unlinks the matching element from
  `m_newPlayHandles`; the removal loop in `renderStageNoteSetup()` now does
  `removeCapacityDeferredPlayHandle(handle) || removeStagedPlayHandle(handle)` and, on a hit, removes the handle
  from its bus (`removePlayHandleUnderEngineChangeLock`, which first applies the bus's pending queued add, so the
  bus does not re-add it) and disposes it, exactly as the deferred branch already did.
- `include/LocklessList.h`: `replaceFirst(expected, desired)`, a compare-exchange on the head. Producers
  (`addPlayHandle` from any thread) only push at the head; unlinking an inner element in place is safe, and the
  head is replaced by CAS and the scan retried if a producer pushed meanwhile. A plain `setFirst` here would lose
  a concurrent push.
- `include/AudioEngine.h`: declaration.
- Realtime: no allocation, lock, wait or log is added; element release uses the same `LocklessList::free` the
  render stage already used. TSan does not run on this box: the concurrency claim above is by design reasoning
  only (single consumer = render thread; the control-thread `removePlayHandle` runs under the change lock the
  render period holds).
- Siblings checked: `removePlayHandle` (control path, already splices `m_newPlayHandles`), `removePlayHandlesOfTypes`
  (already sweeps staged and deferred lists), `clearInternal` (queues only `m_playHandles` and deferred handles,
  staged handles are not stale there; unchanged). No control command added.
- Registered in tests/upstream-modifications.txt (4 lines).

## Tests (tests/src/core/AudioBusPlayHandleQueueTest.cpp)

- `queuedRemovePlayHandleCancelsStagedHandle`: add, queued remove, `renderStageNoteSetup()`; handle must be
  destroyed, never promoted, never played.
- `queuedRemovalOfStagedHandlesKeepsTheOthers`: three staged handles, remove the tail and the head, the middle one
  must still be promoted.
Both are single-threaded and deterministic (no sleeps or timing).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-222.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target AudioBusPlayHandleQueueTest -j4` (build-red.log) | 0 |
| RED test | `cd build/tests && ctest -R AudioBusPlayHandleQueueTest --output-on-failure` (test-red.log) | 8 (2 failed: the two new tests) |
| GREEN build | `cmake --build build --target zene AudioBusPlayHandleQueueTest -j4` (build-green.log) | 0 |
| GREEN test | `ctest -R AudioBusPlayHandleQueueTest --output-on-failure` (test-green.log) | 0 |
| family | `ctest -R "PlayHandle\|AudioEngine\|Lockless\|NotePlayHandle"` (test-green-family.log) | 0 (4/4 passed) |
| 4b revert | `git diff -- include/AudioEngine.h include/LocklessList.h src/core/AudioEngine.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build/test | rebuild target, `ctest -R AudioBusPlayHandleQueueTest` (build-4b-red.log, test-4b-red.log) | 0 / 8 (same 2 failures) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b green build/test | rebuild `zene` + target, ctest (build-4b-green.log, test-4b-green.log) | 0 / 0 |

## Gates (step 5): not run, blocked by the environment

`python3 .../qwen/feature_check.py <worktree>` (gates-1.log) exits 1 before printing any table:
`bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed`, raised from
`feature_check.py` line 60 (`base_listings`). I did not work around the guard. New function CCN is small
(`removeStagedPlayHandle`: one loop, three branches); no new file was added. This is unverified by the gate tool.

## Unverified

Only the `AudioBusPlayHandleQueueTest` and the 4-test family were run, not the full suite. Windows/Qt5 builds
were not tried (the change uses only std atomics and existing types).

## Delegation

Haiku ran the RED build/test, the GREEN build/test plus family run, and the 4b revert/re-apply cycle; I verified
the logs and the final `git diff --stat`. I wrote the fix, tests and this report.

## Self-check

- Red/green: with the product diff (AudioEngine.h, LocklessList.h, AudioEngine.cpp) reverted the test run exits 8
  with both new tests failing (test-4b-red.log); with it re-applied it exits 0 (test-4b-green.log).
- Deterministic: both tests run single-threaded; the removal is queued by calling `removePlayHandle` on a handle
  whose `affinityMatters()` is false (the queued path), and the render stage is driven by calling
  `renderStageNoteSetup()` directly. No sleeps, timers or threads.
- Complete: callers/siblings of the staging list (`removePlayHandle`, `removePlayHandlesOfTypes`, `clearInternal`,
  the final drain in `renderStageNoteSetup`) were read; the first two already handled the staged list, the drain
  is unchanged; the queued-removal loop was the only consumer that skipped it.
- No collateral damage: no saved-data or project format touched; no limit or check added; staged handles that
  were not requested for removal are still promoted (test `queuedRemovalOfStagedHandlesKeepsTheOthers`).
- Not ALREADY-FIXED / FALSE-POSITIVE: verdict is FIXED.
- Gates: `feature_check.py` and the gates row of `submit_check.py` fail on the same environment block
  (`bunny-guard ... git checkout ... gate-baselines/tree ... is not allowed`, gates-1.log); not a code failure
  and not worked around.

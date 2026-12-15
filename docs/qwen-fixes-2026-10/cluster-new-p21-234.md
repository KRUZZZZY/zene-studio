FIXED

new-p21-234: FIXED

## Decision: REAL

Before any fix, every sample-rate change on the control thread built a new
prepared-voice pool and kept the old one in `m_pools` for the whole life of
the instrument, with nothing ever pruning it:

- `plugins/Stk/Mallets/Mallets.h:249` (before) - `std::vector<std::unique_ptr<MalletsVoicePool>> m_pools;` owned the current pool and every retired pool.
- `plugins/Stk/Mallets/Mallets.cpp:284-291` (before) - the `AudioEngine::sampleRateChanged` lambda did `m_pools.push_back(...)` and published the new pool; no erase/prune path existed anywhere.
- Each pool owns 128 prepared STK voices (`MALLETS_VOICE_LIMIT`, `plugins/Stk/Mallets/Mallets.cpp:85`), so repeated device/sample-rate changes accumulated that footprint without bound.

Round 2 pruned only from the sample-rate-change slot and from a queued
`QMetaObject::invokeMethod` posted by `deleteNotePluginData()`. Review sent
it back because a pool that went idle after reconfiguration stayed allocated
until another rate change, and because posting a queued invoke on the render
owner is not a lock-free release path.

## Fix (at the cause, round 3 checkpoint design)

All pool freeing remains on the control thread; the render owner only writes
one lock-free atomic flag:

- `plugins/Stk/Mallets/Mallets.cpp:330-341` - the constructor creates an
  instrument-owned control-thread `QTimer` named
  `malletsRetiredPoolReclaimTimer` (`Qt::VeryCoarseTimer`, 1000 ms, the
  GranularPitchShifter reclaim pattern), starts it, and connects `timeout` to
  `reclaimRetiredPoolsIfPending()`. The timer is parented to `this`, so it
  lives on the instrument's thread and dies with the instrument.
- `plugins/Stk/Mallets/Mallets.cpp:777-789` - `deleteNotePluginData()` releases
  the slot and voice budget, then only
  `m_prunePending.store(true, memory_order_release)`. There is no queued
  `QMetaObject` invocation, allocation, free, lock or logging on this path.
- `plugins/Stk/Mallets/Mallets.cpp:396-403` -
  `reclaimRetiredPoolsIfPending()` returns unless the pending flag is set,
  otherwise runs `pruneRetiredPools()`.
- `plugins/Stk/Mallets/Mallets.cpp:375-391` - `pruneRetiredPools()` (control
  thread only) checks `activeMalletsVoicePoolReaders`. If a render reader is
  in the load-and-claim window it stores/keeps `m_prunePending` true and
  returns, so a later timer tick retries instead of deferring indefinitely.
  Otherwise it clears the flag with `exchange(false, acq_rel)` before scanning
  so a racing release either synchronizes-with the exchange or leaves the
  flag set for the next tick, then erases every pool that is not the
  published current pool and has `slotsInUse() == 0`.
- `plugins/Stk/Mallets/Mallets.cpp:320-328` - `sampleRateChanged` still builds,
  publishes and prunes synchronously as before.
- `plugins/Stk/Mallets/Mallets.h:256-277` - declares
  `pruneRetiredPools()`, `reclaimRetiredPoolsIfPending()`, the lock-free
  `m_prunePending` flag and the QObject-child `m_pruneTimer` pointer.
- `plugins/Stk/Mallets/Mallets.h:288-293` - `LMMS_TESTING`-only `Q_INVOKABLE`
  reader-hold seams, invoked through the meta-object by the test; a product
  build carries neither symbol. The `#endif` comments satisfy the namespace
  gate.
- `plugins/Stk/Mallets/Mallets.cpp:354-359` - destructor still unpublishes
  `m_voicePool` first; `m_pools` and the timer child are destroyed with the
  instrument on its own thread.

No new product file; `tests/fork-sources.txt` unchanged. The changed Mallets
files and the held test are listed in `tests/upstream-modifications.txt`
(updated for the timer design), and `tests/rt-safety-scope.txt` lines 86-87
describe the lock-free pending write and control-thread timer prune.

### Concurrency reasoning (TSan is not available on this box)

The render owner touches only lock-free atomics (`MalletsVoiceSlot::inUse`,
`MalletsVoicePool::m_slotsInUse`, `m_voicesInUse`, the seq_cst reader count
and `m_prunePending`); the timer callback and `pruneRetiredPools()` run only
on the instrument's control thread. A note between loading the published
pool and claiming increments the reader guard; a prune with a non-zero guard
keeps the pending flag set and retries on the next tick. A release that races
the exchange either happens-before the exchange (acquire syncs the slot
decrement before the scan) or leaves the flag true for the next tick. The
published pointer changes only in the control-thread `sampleRateChanged`
slot, which also runs the prune on that same thread; prune never erases the
published pool. The timer is a QObject child of the instrument, so it cannot
outlive it.

## Regression tests

`tests/src/plugins/MalletsInstrumentViewTest.cpp`:

- `retiredVoicePoolsAreReleasedOnceIdle` (`:446-545`): finds and validates
  the named timer (`isActive`, `interval() > 0`) and stops it; sustains a note
  across a rate change (2 pools); calls `deleteNotePluginData()` inside the
  allocation probe and asserts `tlAllocationCount == 0` and `tlFreeCount == 0`
  while the pool count is still 2; fires `timeout` with
  `QMetaObject::invokeMethod(..., Qt::DirectConnection)` and asserts the idle
  retired pool is freed (count 1); a fresh note is still voiced.
- `retiredPoolPruneRetriesAfterAnInFlightReader` (`:552-613`): holds the
  reader bracket open via the `LMMS_TESTING` seam (RAII release),
  fires one timer tick and asserts the pool is not freed (count 2), releases
  the reader, fires a second tick and asserts the retry frees it (count 1).

The test uses the named timer and direct `timeout` calls; it has no sleeps,
wall-clock waits or threads. The `AllocationProbe` include
(`../core/AllocationProbe.h`) links the standard probe library into this test
(`lmms_link_allocation_probe` in `tests/CMakeLists.txt:2441`), so allocations
inside `Mallets.cpp` are counted.

## Commands and exit codes (r3 run logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-234.r3/logs`.

| Step | Command | Exit | Log |
| --- | --- | --- | --- |
| Local configure refresh (after adding probe include) | `cmake --build build --target rebuild_cache` | 0 | `03-rebuild-cache.log` |
| Final build | `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4` | 0 | `14-build-final.log` |
| Final family test | `cd build/tests && ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` | 0 (1/1 passed) | `15-ctest-final.log` |
| Produce patch | `git diff -- plugins/Stk/Mallets/Mallets.cpp plugins/Stk/Mallets/Mallets.h > .../logs/fix.patch` | 0 | `fix.patch` |
| Reverse product patch | `git apply -R .../logs/fix.patch` | 0 | - |
| RED build (round-2 product code) | `cmake --build build --target MalletsInstrumentViewTest -j4` | 0 | `16-build-red-final.log` |
| RED test | `cd build/tests && ./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle retiredPoolPruneRetriesAfterAnInFlightReader` | 2 (both fail at `reclaimTimer != nullptr`, lines 478 and 577) | `17-test-red-final.log` |
| Restore patch | `git apply .../logs/fix.patch` | 0 | - |
| GREEN build | `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4` | 0 | `18-build-green-final.log` |
| GREEN targeted tests | `cd build/tests && ./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle retiredPoolPruneRetriesAfterAnInFlightReader` | 0 (4 passed, 0 failed) | `19-test-green-final.log` |
| GREEN ctest | `cd build/tests && ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` | 0 (1/1 passed) | `20-ctest-green-final.log` |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, all rows PASS) | `13-feature-check.log` |

The full product reversal now compiles against the regression test (the new
reader seam is invoked through the meta-object so its absence is a runtime
test failure, not a compile error) and fails both tests as recorded above.

Feature check table (saved in `13-feature-check.log`):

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

- **Verdict backed by evidence.** REAL: pre-fix `m_pools` had no prune path
  (historical `Mallets.cpp:284-291`, cited above); round-2 code only pruned at
  rate change or via the queued invoke, and round-3 now uses the instrument's
  control-thread timer as shown at `Mallets.cpp:330-341`, `375-403`,
  `777-789`.
- **Regression fails without the fix and passes with it.** Yes: reversed
  product patch built EXIT=0 (`16-build-red-final.log`), test EXIT=2 with both
  named tests failing at timer absence (`17-test-red-final.log`); restored
  patch built EXIT=0 (`18-build-green-final.log`), targeted tests EXIT=0
  (`19-test-green-final.log`, 4 passed), ctest EXIT=0 (`20-ctest-final.log`).
- **Deterministic, no wall-clock timing/sleeps/races.** Yes: the named timer
  is stopped and each `timeout` is emitted directly with
  `QMetaObject::invokeMethod(..., Qt::DirectConnection)`; the deferred-reader
  test uses the LMMS_TESTING seam and RAII release; device is stopped in
  `initTestCase`; no sleeps or threads.
- **Fix at cause and complete; callers/siblings checked.** Pool creation is
  only constructor + `sampleRateChanged`; freeing is only
  `pruneRetiredPools()`, now reached from `sampleRateChanged` synchronously
  and from the timer callback via `reclaimRetiredPoolsIfPending()`. The
  deferred-reader path leaves pending set for retry. The timer dies with the
  instrument QObject; the destructor still unpublishes first.
- **No collateral damage.** Save/load format, parameters, the 128-voice
  budget and the sustained-note handoff are unchanged; existing Mallets tests
  pass in the same executable. No `src/core/Song*`, `*Record*`, `*Undo*`,
  `*Transport*`, `*Take*` or `AudioEngine*` file was changed, and no control
  commands/undo changes were made.
- **Realtime.** `deleteNotePluginData()` now does only atomic stores/fetch_sub
  and the allocation probe proves zero allocations and zero frees on that
  call; no queued Qt invoke remains. All pool construction/freeing stays on
  the control thread.
- **Registration/gates.** `feature_check.py` EXIT=0 with all rows PASS
  (`13-feature-check.log`); upstream modifications and rt-safety scope updated.
- **GUI.** No GUI entry point was changed; no screenshot/recording required.

## Other findings

None. (Fontconfig cache warnings in test stderr are environmental noise and
do not affect exit codes.)

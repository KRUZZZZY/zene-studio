FIXED

new-p21-234: FIXED

## Decision: REAL

Before any fix, every sample-rate change on the control thread built a new
prepared-voice pool and kept the old one in `m_pools` for the whole life of
the instrument, with nothing ever pruning it:

- `plugins/Stk/Mallets/Mallets.h:249` (branch-base) -
  `std::vector<std::unique_ptr<MalletsVoicePool>> m_pools;` owned the current
  pool and every retired pool.
- `plugins/Stk/Mallets/Mallets.cpp:284-291` (branch-base) - the
  `AudioEngine::sampleRateChanged` lambda did `m_pools.push_back(...)` and
  published the new pool; no erase/prune path existed anywhere.
- Each pool owns 128 prepared STK voices (`MALLETS_VOICE_LIMIT`,
  `plugins/Stk/Mallets/Mallets.cpp:85`), so repeated device/sample-rate
  changes accumulated that footprint without bound.

## Fix (at the cause)

All pool freeing stays on the control thread; the render owner only writes
one lock-free atomic flag:

- `plugins/Stk/Mallets/Mallets.cpp:330-341` - the constructor creates an
  instrument-owned control-thread `QTimer` named
  `malletsRetiredPoolReclaimTimer` (`Qt::VeryCoarseTimer`, 1000 ms, the
  GranularPitchShifter reclaim pattern), starts it, and connects `timeout` to
  `reclaimRetiredPoolsIfPending()`. The timer is parented to `this`, so it
  lives on the instrument's thread and dies with the instrument.
- `plugins/Stk/Mallets/Mallets.cpp:755-767` - `deleteNotePluginData()` releases
  the slot and voice budget, then only
  `m_prunePending.store(true, memory_order_release)`. There is no queued
  `QMetaObject` invocation, allocation, free, lock or logging on this path.
- `plugins/Stk/Mallets/Mallets.cpp:396-403` -
  `reclaimRetiredPoolsIfPending()` returns unless the pending flag is set,
  otherwise runs `pruneRetiredPools()`.
- `plugins/Stk/Mallets/Mallets.cpp:375-391` - `pruneRetiredPools()` (control
  thread only) checks `activeMalletsVoicePoolReaders`. If a render reader is
  in the load-and-claim window it keeps `m_prunePending` true and returns, so
  a later timer tick retries instead of deferring indefinitely. Otherwise it
  clears the flag with `exchange(false, acq_rel)` before scanning so a racing
  release either synchronizes-with the exchange or leaves the flag set for
  the next tick, then erases every pool that is not the published current pool
  and has `slotsInUse() == 0`.
- `plugins/Stk/Mallets/Mallets.cpp:320-328` - `sampleRateChanged` still builds,
  publishes and prunes synchronously as before.
- `plugins/Stk/Mallets/Mallets.h:256-277` - declares
  `pruneRetiredPools()`, `reclaimRetiredPoolsIfPending()`, the lock-free
  `m_prunePending` flag and the QObject-child `m_pruneTimer` pointer.
- `plugins/Stk/Mallets/Mallets.h:280-289` - `LMMS_TESTING`-only `Q_INVOKABLE`
  reader-hold seams, invoked through the meta-object by the deferred-reader
  test; a product build carries neither symbol. The unused round-1
  pool-count/slots-in-use inspection methods were removed from both product
  files, so the main regression calls no product test seam at all.
- `plugins/Stk/Mallets/Mallets.cpp:354-359` - destructor still unpublishes
  `m_voicePool` first; `m_pools` and the timer child are destroyed with the
  instrument on its own thread.

No new product file; `tests/fork-sources.txt` unchanged. The changed Mallets
files and the held test are listed in `tests/upstream-modifications.txt`
(updated for the timer design and the probe-based regression), and
`tests/rt-safety-scope.txt` lines 86-87 describe the lock-free pending write
and control-thread timer prune.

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

- `retiredVoicePoolsAreReleasedOnceIdle` (`:477-557`): observes reclamation
  through the allocation probe (`tests/src/core/AllocationProbe.h`), not
  through any product test seam. The pool's STK voices and delay buffers are
  freed when the pool is destroyed, so the test finds the timer through
  generic `QObject::findChild<QTimer*>` (optional on branch-base code),
  validates `isActive`/`interval() > 0` and stops it when present; sustains a
  note across a rate change and verifies it still renders; calls
  `deleteNotePluginData()` inside the probe and asserts
  `tlAllocationCount == 0` and `tlFreeCount == 0`; fires `timeout` with
  `QMetaObject::invokeMethod(..., Qt::DirectConnection)` and asserts
  `tlFreeCount > 0` (the idle retired pool was freed); then verifies a fresh
  note is voiced.
- `retiredPoolPruneRetriesAfterAnInFlightReader` (`:565-626`): holds the
  reader bracket open via the meta-object-invoked `LMMS_TESTING` seam (RAII
  release), fires one timer tick and asserts `tlFreeCount == 0`, releases the
  reader, fires a second tick and asserts `tlFreeCount > 0` (the retry freed
  the now-idle pool).

The test has no sleeps, wall-clock waits or threads. Because it uses only
generic Qt APIs, `Instrument`/`MalletsInstrument` base methods, and the
existing allocation probe, it compiles against both the branch-base product
code (`be86a89e2f`, parent of the first new-p21-234 product commit; its
Mallets files are identical to `0cb51d5bc9`) and the complete fix. At runtime
on the branch-base product code the timer is absent, no pool is freed, and
the `reclaim.frees > 0` assertion fails behaviorally.

## Commands and exit codes (r4 run logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-234.r4/logs`.

| Step | Command | Exit | Log |
| --- | --- | --- | --- |
| Green build | `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4` | 0 | `09-build-green-final.log` |
| Green targeted tests | `cd build/tests && ./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle retiredPoolPruneRetriesAfterAnInFlightReader` | 0 (4 passed, 0 failed) | `10-test-green-final.log` |
| Green ctest | `cd build/tests && ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` | 0 (1/1 passed) | `11-ctest-green-final.log` |
| Produce full product patch vs branch base | `git diff be86a89e2f23dfaeef6f3a974ab828d89844673f -- plugins/Stk/Mallets/Mallets.cpp plugins/Stk/Mallets/Mallets.h > .../logs/fix.patch` | 0 | `fix.patch` |
| Reverse all product hunks | `git apply -R .../logs/fix.patch` | 0 | - |
| RED build against branch-base product code | `cmake --build build --target MalletsInstrumentViewTest -j4` | 0 | `12-build-red-base-final.log` |
| RED test | `cd build/tests && ./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle retiredPoolPruneRetriesAfterAnInFlightReader` | 2 (main test fails behaviorally at `reclaim.frees > 0`, line 543; deferred test fails runtime at missing seam line 613) | `13-test-red-base-final.log` |
| Restore all product hunks | `git apply .../logs/fix.patch` | 0 | - |
| GREEN build | `cmake --build build --target zene malletsstk MalletsInstrumentViewTest -j4` | 0 | `14-build-green-restored-final.log` |
| GREEN targeted tests | `cd build/tests && ./MalletsInstrumentViewTest retiredVoicePoolsAreReleasedOnceIdle retiredPoolPruneRetriesAfterAnInFlightReader` | 0 (4 passed, 0 failed) | `15-test-green-restored-final.log` |
| GREEN ctest | `cd build/tests && ctest -R '^MalletsInstrumentViewTest$' --output-on-failure` | 0 (1/1 passed) | `16-ctest-green-restored-final.log` |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, all rows PASS) | `17-feature-check.log` |

Feature check table (saved in `17-feature-check.log`):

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

- **The regression test FAILS with your product change reverted and PASSES
  with it (exit codes).** Yes: the complete new-p21-234 product patch
  (`plugins/Stk/Mallets/Mallets.cpp`, `plugins/Stk/Mallets/Mallets.h`) was
  reversed against branch base `be86a89e2f` with `git apply -R logs/fix.patch`
  EXIT=0; the test target rebuilt EXIT=0 (`12-build-red-base-final.log`);
  the test exited 2 (`13-test-red-base-final.log`) with
  `retiredVoicePoolsAreReleasedOnceIdle` failing at
  `reclaim.frees > 0` (line 543, unreclaimed pool) and
  `retiredPoolPruneRetriesAfterAnInFlightReader` failing at the missing
  runtime seam (line 613). Reapplied EXIT=0; rebuild EXIT=0
  (`14-build-green-restored-final.log`); targeted tests EXIT=0 (4 passed,
  `15-test-green-restored-final.log`); ctest EXIT=0
  (`16-ctest-green-restored-final.log`). The branch-base build compiled the
  regression successfully (no product inspection methods are called).
- **The test is deterministic: no wall-clock timing, sleeps or races (name
  the seam or injected values it uses).** It finds the named timer
  `malletsRetiredPoolReclaimTimer` through generic `QObject::findChild`,
  checks `isActive()`/`interval() > 0` and stops it; each tick is injected
  with `QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection)`;
  rate is injected via `device->setSampleRateForTesting(...)` + direct
  `emit engine->sampleRateChanged()`; the deferred-reader path holds the
  reader guard through the `LMMS_TESTING` meta-object seam
  `holdMalletsVoicePoolReaderForTesting`/`releaseMalletsVoicePoolReaderForTesting`
  in an RAII guard. Reclamation is measured through the allocation probe's
  `tlFreeCount` on the test/control thread. Device is stopped in
  `initTestCase`; no sleeps, clocks or worker threads.
- **The fix is at the cause and complete: every caller and sibling of what
  you changed was checked and stays consistent.** Pool creation is only the
  constructor and `sampleRateChanged`; freeing is only `pruneRetiredPools()`,
  reached synchronously from `sampleRateChanged` (`Mallets.cpp:327`) and from
  the control-thread timer callback (`Mallets.cpp:339-340,396-403`).
  `deleteNotePluginData()` only writes the lock-free pending flag
  (`Mallets.cpp:755-767`); a deferred reader leaves pending set for the next
  tick (`Mallets.cpp:377-381`). The timer is a QObject child and dies with the
  instrument; destructor still unpublishes first (`Mallets.cpp:354-359`).
  Verdict evidence: pre-fix `m_pools` had no prune path (branch-base
  `Mallets.cpp:284-291`).
- **No collateral damage: old projects and saved data still load as before,
  and any limit or check you added does not hit other callers that
  legitimately exceed it.** No save/load format, parameter, voice limit
  (`MALLETS_VOICE_LIMIT` 128) or shared voice budget changed; existing Mallets
  budget/publication/sustained-note tests pass unchanged in the same
  executable. No `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`,
  `*Take*` or `AudioEngine*` file was changed; no control commands or undo
  changes.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
  or the intended contract that shows it.** Not applicable - verdict is REAL.
- **Realtime.** `deleteNotePluginData()` does only atomic stores/fetch_sub
  and the allocation probe asserts `tlAllocationCount == 0` and
  `tlFreeCount == 0` on that call; no queued Qt invoke remains. All pool
  construction/freeing stays on the control thread.
- **Registration/gates.** `feature_check.py` EXIT=0 with all rows PASS
  (`17-feature-check.log`); upstream modifications and rt-safety scope updated.
- **GUI.** No GUI entry point was changed; no screenshot/recording required.

## Other findings

None. (Fontconfig cache warnings in test stderr are environmental noise and
do not affect exit codes.)

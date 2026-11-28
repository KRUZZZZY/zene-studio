FIXED

# Cluster new-p17-223: a dropped bus edit can still be reported as an accepted play handle

## Verdict: REAL (now FIXED)

Before the fix, `AudioEngine::addPlayHandle()` pushed the handle onto the staging list `m_newPlayHandles`, called the
bus's `void addPlayHandle()`, and returned `true`. `AudioBusHandle::postPlayHandleEdit()` drops an add silently when a
realtime producer that is not an audio worker finds the bus edit queue full (`src/core/AudioBusHandle.cpp:338-345`), and
when the owner stage finds the list and the deferral storage full (`AudioBusHandle.cpp:402-419`). The engine then
rendered a handle its bus never listed.

## Fix (rounds 1-3, kept)

- `include/LocklessList.h:66-106`: `push()` = `reserve()` (lock-free allocator slot) + `publish()` (the same CAS link).
- `include/AudioBusHandle.h` / `src/core/AudioBusHandle.cpp`: `addPlayHandle()`, `postPlayHandleEdit()` and
  `applyPlayHandleEdit()` return `false` only on the two drop sites (`AudioBusHandle.cpp:344`, `:416`).
- `src/core/AudioEngine.cpp:1830-1845` `addPlayHandle()`: reserve the element, post the bus add, publish only on accept.

## Round 4 (this round): no free or delete on the audio thread for a refused add

The round-3 refusal called `disposePlayHandle(handle, RealtimeScope::isActive())`, which for an ordinary handle is
`delete` / `NotePlayHandleManager::release` on the audio thread. Following the diagnostic checkpoint:

- `src/core/AudioEngine.cpp:1837-1843`: a refused `InputMonitorHandle` frees its element and returns false (the caller
  keeps ownership, as before). Every other refusal goes to `refuseStagedPlayHandle()` and returns false; nothing is staged.
- `src/core/AudioEngine.cpp:473-500` `refuseStagedPlayHandle()`:
  - off the realtime thread: free the element, `disposePlayHandle(handle, false)` (unchanged behaviour);
  - realtime, pooled sample voice (`m_sampleVoicePool->find`): free the element, dispose in place (realtime-safe recycle);
  - realtime, `handOverToOwner()` true: free the element (the owner took it);
  - realtime, anything else: CAS-push the already reserved element (it still holds the handle, linked through `next`)
    onto `std::atomic<LocklessList<PlayHandle*>::Element*> m_refusedPlayHandles` (`include/AudioEngine.h:976`). It needs
    no new capacity, so it cannot fail. Freeing the element on the audio thread is the lock-free allocator free the
    render already uses (`AudioEngine.cpp`, the staging drain in `renderStageNoteSetup`).
- `src/core/AudioEngine.cpp:504-518` `reclaimRefusedPlayHandles()` (control thread): exchange the head with nullptr;
  if anything was parked, take the (recursive) change lock, `disposePlayHandle(handle, false)` each handle and
  `m_newPlayHandles.free(e)`. The lock keeps the render out while a handle's destructor touches its track.
- Call sites: the `m_playHandleCapacityTimer` slot next to `MpeStreamSnapshot::reclaimRetired` (`AudioEngine.cpp:621`);
  `~AudioEngine` after the workers are joined and before the voice pool and the list allocator go (`:672`); the start of
  `clearNewPlayHandles()` under the change lock (`:1403`); the start of `removePlayHandle()` (`:1919`) and
  `removePlayHandlesOfTypes()` (`:1976`) under the change lock, guarded by `!RealtimeScope::isActive()` so the audio
  thread never disposes there. A parked NotePlayHandle or track-bound handle therefore cannot outlive its track.
- `include/AudioEngine.h`: the two declarations, the member, and `friend class ::AudioBusEditRefusalTest;` next to the
  existing test friend (`:735`, LMMS_TESTING only). Recorded in `tests/upstream-modifications.txt`.

Concurrency (local TSan does not run on this box; argued from the design): producers only CAS-push; consumers only
`exchange(nullptr)`, so each consumer takes a disjoint chain and there is no ABA (no single-element pop). Push is
release, exchange is acquire, so the consumer sees the element's `value`/`next`.

Callers of a `false` return already treat the handle as gone (the pre-existing staging-full path disposed it), so a
parked handle is never referenced again by its producer.

## Tests

- `tests/src/core/AudioBusPlayHandleQueueTest.cpp` restored byte-for-byte to base: `git checkout 23cd3568d9 --
  tests/src/core/AudioBusPlayHandleQueueTest.cpp` (`git diff 23cd3568d9 -- <file>` is empty). This removes the round-3
  weakening the submit check flagged.
- `tests/src/core/AudioBusConstructionTest.cpp` deleted, with its entries in `tests/CMakeLists.txt`,
  `tests/fork-sources.txt` and `tests/all-sources.txt`.
- New `tests/src/core/AudioBusEditRefusalTest.cpp` (registered in all three lists). Each slot fills a bus's edit queue
  with `PlayHandle::MaxNumber` edits, then calls `Engine::audioEngine()->addPlayHandle()` once on a joined
  `std::thread` under `RealtimeScope`, with the allocation probe armed, and records before it asserts:
  1. `realtimeRefusedAddIsNeitherStagedNorFreedOnTheAudioThread` (the regression): false, not staged, not deleted
     on the audio thread, no allocation and no free there; `clearNewPlayHandles()` then disposes it exactly once.
  2. `capacityTimerReclaimsParkedHandle`: the handle is on `m_refusedPlayHandles`; invoking the capacity timer's
     `timeout` signal (synchronous `QMetaObject::invokeMethod`, no waiting) disposes it once and empties the stack;
     a second tick disposes nothing.
  3. `trackRemovalReclaimsParkedHandle`: `removePlayHandlesOfTypes()` reclaims it.
  4. `realtimeRefusedInputMonitorStaysWithCaller`: false, not staged, not parked, never disposed by the engine.
  No sleeps, clocks or QSKIP/QEXPECT_FAIL.

## Commands and EXIT codes (this session; L = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-223.r4/logs`)

| # | Command | EXIT | Result |
|---|---|---|---|
| build | `cmake --build build --target zene AudioBusEditRefusalTest AudioBusPlayHandleQueueTest AudioBusHandleTest -j4 > L/build-1.log 2>&1` | 2 | `No rule to make target 'AudioBusEditRefusalTest'` (the new target appeared only after this run's re-configure) |
| build | `cmake --build build --target zene AudioBusPlayHandleQueueTest AudioBusHandleTest -j4 > L/build-1b.log 2>&1` | 0 | built |
| build | `cmake --build build --target AudioBusEditRefusalTest -j4 > L/build-2.log 2>&1` | 0 | built |
| test | `cd build/tests && ctest -R 'AudioBusPlayHandleQueueTest\|AudioBusHandleTest' --output-on-failure > L/test-2.log 2>&1` | 0 | 100% tests passed out of 2 |
| GREEN | `cd build/tests && ctest -R AudioBusEditRefusalTest --output-on-failure > L/test-3.log 2>&1` | 0 | 100% tests passed out of 1 |
| 4b patch | `git diff -- src/core/AudioEngine.cpp > L/fix.patch` | 0 | 121 lines |
| 4b revert | `git apply -R L/fix.patch` | 0 | |
| 4b build | `cmake --build build --target zene AudioBusEditRefusalTest -j4 > L/build-red.log 2>&1` | 0 | |
| 4b RED | `cd build/tests && ctest -R AudioBusEditRefusalTest --output-on-failure > L/test-red.log 2>&1` | 8 | `Totals: 4 passed, 2 failed`: `realtimeRefusedAddIsNeitherStagedNorFreedOnTheAudioThread` "the refused handle was deleted on the audio thread" and "the refused add freed memory on the audio thread"; `capacityTimerReclaimsParkedHandle` "the refused handle was not parked on the engine's refused stack" |
| 4b re-apply | `git apply L/fix.patch` | 0 | |
| 4b build | `cmake --build build --target zene AudioBusEditRefusalTest -j4 > L/build-green.log 2>&1` | 0 | |
| 4b GREEN | `cd build/tests && ctest -R AudioBusEditRefusalTest --output-on-failure > L/test-green.log 2>&1` | 0 | 100% tests passed out of 1 |
| family build | `cmake --build build --target zene AudioBusHandleTest AudioBusTest AudioEngineTeardownTest AudioEngineNullRenderTest AudioEngineProfilerTest SessionTuningTest SessionTuningPublicationTest AudioBusPlayHandleQueueTest AudioBusEditRefusalTest InputMonitorTest ArrangingCatchUpTest SessionTuningMenuTest SampleClipWindowTest SampleClipWindowRemainderTest -j4 > L/build-family.log 2>&1` | 0 | built |
| family | `cd build/tests && ctest -R '<the same 14 names>' --output-on-failure > L/test-family.log 2>&1` | 8 | 93% tests passed, 1 tests failed out of 14: only `ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate` "the mastering template could not be written to /home/kruzzzzy/.cache/ArrangingCatchUpTest/..." (environmental, see below) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-1.log 2>&1` | 1 | fork-sources / all-sources-reproduce FAIL: the new test was untracked, so the recipe did not derive it |
| gates | `git add tests/src/core/AudioBusEditRefusalTest.cpp`, then the same command `> L/gates-2.log 2>&1` | 0 | table below |

The 4b patch is the uncommitted `src/core/AudioEngine.cpp` diff (this round's behaviour change on top of round 3).
`include/AudioEngine.h` was kept for the RED build: it holds only declarations, the new member and the test friend,
and with it reverted the test cannot compile, which would prove nothing about behaviour. The RED run therefore shows
the round-3 behaviour (handle deleted on the audio thread, nothing parked). The round-3 RED against the base product
code (`addPlayHandle` returned true for a dropped add) is in the round-3 logs and was not rerun this round.

Gate table (`L/gates-2.log`):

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

Delegation: Sonnet wrote `AudioBusEditRefusalTest.cpp` to my design (I then switched slot 2 from a direct reclaim call
to the timer signal, so the RED build links, and added the allocation assertion). Haiku ran the first green build and
test pair, the step-4b revert/rebuild/RED/re-apply/rebuild/GREEN sequence, and the engine test family. I did the
diagnosis review, the product edits in `AudioEngine.h/.cpp` (about 80 lines, already open in my context), the test
restore/delete and registrations, one target build and the GREEN run, the gates, this report, the manifest and the
commit. DeepSeek was not used.

## Other findings

- Environment: `ArrangingCatchUpTest` needs a writable `~/.cache`; in this sandbox it is read-only, so that suite fails
  here regardless of this change.

- Follow-up (out of scope): an add already accepted and queued can still be dropped when it is applied
  (`AudioBusHandle::applyPlayHandleEdits` queue drain, worker deferral drain `AudioEngineWorkerThread.cpp:115`) when
  the list and the deferral storage are both full. It is counted (`droppedPlayHandleEdits`) but the engine keeps a
  handle the bus does not list.
- Pre-existing: when the staging allocator itself is exhausted (`reserve()` returns nullptr) or `criticalXRuns()`
  refuses the add, `addPlayHandle()` still calls `disposePlayHandle(handle, RealtimeScope::isActive())`, which deletes
  a non-pooled handle on the audio thread. That path has no reserved element to park; it needs its own bounded design.

## Self-check

- **Fails without the fix, passes with it.** RED `L/test-red.log` EXIT=8 (2 slots fail, messages above); GREEN
  `L/test-green.log` EXIT=0. Both with zene and the test rebuilt after each `git apply`.
- **Deterministic.** The queue is filled directly; the one `addPlayHandle()` runs on a joined thread; the timer tick
  is a synchronous `invokeMethod` of its `timeout` signal. No sleeps, clocks or races.
- **At the cause and complete.** Every refusal branch of `addPlayHandle()` is covered (`AudioEngine.cpp:1837-1843`,
  `:473-500`); every reclaim site the checkpoint names calls `reclaimRefusedPlayHandles()` (`:621`, `:672`, `:1403`,
  `:1919`, `:1976`). The pooled and handed-over cases stay in place as before. Siblings checked: the only consumer
  of `m_refusedPlayHandles` is `reclaimRefusedPlayHandles()`; the only producer is `refuseStagedPlayHandle()`, whose only
  caller is `addPlayHandle()` (`:1842`). The engine's other disposal paths (`renderStageNoteSetup` removal and the
  staging drain, `removePlayHandle`, `removePlayHandlesOfTypes`, `clearNewPlayHandles`) never see a parked element,
  because it is not on `m_newPlayHandles`, `m_playHandles` or the deferral array.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED. The bug is real on base 23cd3568d9: there
  `addPlayHandle()` ignored the bus's (then `void`) add and returned true after staging (round-3 RED, `!accepted`
  returned FALSE).
- **No collateral damage.** No load/save path, no limit, no control command. Off-thread refusal and InputMonitor
  behaviour are unchanged. The base queue test is restored unchanged and passes (`L/test-2.log`).
  14-suite engine/bus family: 13 pass; the one failure is `ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate`
  writing into `~/.cache`, which is read-only in this sandbox (`mkdir ~/.cache/ArrangingCatchUpTest` -> "Read-only file
  system", EXIT=1). It is a template-file write, not a play-handle path; not verified on a writable home.
- **Realtime.** The audio thread now only does the allocator free or a CAS push on refusal; the regression asserts
  zero allocations and zero frees on that thread. Reclaim runs only off it (guarded by `!RealtimeScope::isActive()`).
- **No weakening.** `git diff 23cd3568d9 -- tests/src/core/AudioBusPlayHandleQueueTest.cpp` is empty; the new test
  has no skip.
- **Gates.** `feature_check.py` EXIT=0, all 8 rows PASS (`L/gates-2.log`).
- **State sequence** (`AudioEngine*` change), `AudioBusEditRefusalTest::capacityTimerReclaimsParkedHandle`:
  1. bus edit queue full (MaxNumber edits), staging list and refused stack empty;
  2. realtime `addPlayHandle` refused: returns false, not staged, not deleted, handle parked on `m_refusedPlayHandles`;
  3. capacity timer tick: handle disposed once, refused stack empty;
  4. second tick: nothing disposed again; bus drained and engine clean.

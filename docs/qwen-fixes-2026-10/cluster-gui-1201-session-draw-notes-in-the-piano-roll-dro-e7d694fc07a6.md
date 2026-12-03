FIXED

# gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: Piano Roll playback misses render-period deadlines

gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: FIXED

## History

- **Round 1 (NEEDS-CONTEXT).** Sent back: no test.
- **Round 2 (FIXED, commit bf237228a5).** Playing the reported session (a tripleoscillator MIDI clip, a
  sample clip and ReverbSC on Master) heap-allocated on the render thread whenever a sample clip started:
  `new SamplePlayHandle(st, scheduled.window)` at `src/tracks/SampleTrack.cpp:222`. The engine freed the
  handle there too, through `AudioEngine::disposePlayHandle`. That was 38016 bytes per clip start. Round 2
  added a fixed 256-slot slab behind a class-level `operator new`/`operator delete`.
- **Round 3 (this round).** The reviewer showed that a valid session with more than 256 live sample
  handles (overlapping clips are allowed, `SampleTrack.cpp:178`) exhausted that slab. From then on the
  render thread fell back to the global allocator, and later freed those handles there. This round
  implements the reviewer's diagnostic checkpoint.

The note-start allocations of the same playback path were fixed earlier, after the sweep, by 22211a4780 (an
ancestor of HEAD). Limit of the claim: the sweep's `late` count is wall-clock time
(`src/core/AudioEngineProfiler.cpp:48-50`) on the non-real-time Dummy render thread
(`include/AudioDummy.h:93-124`), and the samples hold only the count. The fix removes every render-thread
heap allocation and free in the reported playback path, but it cannot prove that each of the three late
periods came from them rather than from OS preemption on a loaded host.

## Fix (round 3, on top of bf237228a5)

1. **Growable chunked slab** (`src/core/SamplePlayHandle.cpp:48-294`, `include/SamplePlayHandle.h:74-138`).
   - Up to `MaxStorageChunks` (32) chunks of `StorageChunkSlots` (128) slots. Chunk 0 is static
     (zero-initialised BSS).
   - Only the control thread adds chunks (`addChunk`). It refuses under `RealtimeScope`, serialises
     growth with a mutex that only control-thread growth takes, and allocates the chunk uninitialised, so
     its pages stay untouched until used. It publishes the chunk pointer, then the chunk count, each with
     a release store.
   - `slotIndexOf` checks the published chunks in a loop bounded by the acquire-loaded count.
   - One ABA-tagged Treiber free list spans all chunks, using global slot indices. A CAS bump counter is
     bounded by the published capacity.
2. **The render thread never calls the global allocator.**
   - `operator new(size_t, const std::nothrow_t&) noexcept` uses the slab only. When it is empty (or the
     object is too big) it returns nullptr, counts `storageExhaustions()`, sets the storage-low flag and
     calls `AudioEngine::requestPlayHandleCapacityRefresh()`.
   - The throwing `operator new` keeps its counted heap fallback for non-realtime callers only:
     TapTempo, the file-browser preview and tests.
   - Every slab take that leaves free slots at or below `StorageLowWaterSlots` (32) raises the same flag
     and request.
3. **Capacity grows ahead of demand, on the control thread.**
   - Each `SampleClip` reserves one slot of demand in its non-delegating constructors and releases it in
     its destructor (`src/core/SampleClip.cpp:62,116,163`). `SampleClip(Track*)` delegates to the main
     constructor.
   - `topUpStorageOnControlThread()` keeps capacity >= demand + `StorageHeadroomSlots` (64, for previews,
     TapTempo and handles waiting in the retire list). After a storage-low request it also keeps a chunk
     beyond use. It never grows under `RealtimeScope`.
   - The engine's existing control-thread service `AudioEngine::topUpPlayHandleCapacityOnControlThread()`
     calls it (`src/core/AudioEngine.cpp:1837`). That service runs from the 100 ms timer and from
     `addPlayHandle` on the control thread, and only when a refresh was requested. This is the same
     contract as `m_playHandles` and the realtime converter pool.
4. **The render-thread clip start is a backstop, not a spill** (`src/tracks/SampleTrack.cpp:223-231`). The
   start uses `new (std::nothrow)`. On nullptr the handle is not added: the clip's `setIsPlaying` latch is
   cleared, so the next pass starts it with that pass's window, the overflow is counted with
   `recordSampleVoiceOverflow()`, and the nothrow new has already requested a top-up. Because of point 3
   this branch should not be reached in practice. It only keeps the render thread allocation-free.
5. **The free path is safe** (`SamplePlayHandle::handOverToOwner`, `src/core/SamplePlayHandle.cpp:765-773`).
   - Under `RealtimeScope`, a handle that owns heap-backed state, or that is **not slab-backed** (so on
     the heap), is retired with `retireSelf()`, and `reclaimRetired()` frees it on the control thread.
   - A slab-backed handle is still deleted in place, which only pushes an index.
   - Off the render path nothing changes.

Callers and siblings checked:
- `handOverToOwner` has one caller, `AudioEngine::disposePlayHandle` (`src/core/AudioEngine.cpp:463`).
  It checks the SampleVoicePool members first, so pool handles never reach the new rule.
- The one override is `TestTonePlayHandle` (`src/core/ControlCommandsAudioTestTone.cpp:102`). It never
  calls the base, so it is unchanged.
- `PreviewPlayHandle` (`src/core/ControlCommandsBrowserMedia.cpp:163`) is heap-backed. Disposed on the
  render path it is now retired, not freed there.
- The other `new SamplePlayHandle` sites are all non-realtime and use the throwing form:
  `plugins/TapTempo/TapTempo.cpp:59` and `src/gui/FileBrowser.cpp:859`.
- The engine only ever `delete`s what reaches disposal, so every such handle was already `new`-created.
  Retiring a non-slab handle there is the same ownership, deferred.

Concurrency, reasoned because local TSan does not run on this box:
- Chunk publication: pointer, then count, both with release stores. Every reader acquires the count
  before indexing chunks, and slot indices are only handed out below the published capacity.
- The free list's release push and acquire pop order one thread's destruction of an object before another
  thread's construction in the same slot. The tag in the head defeats ABA.
- The mutex is taken only in `addChunk`, which returns before taking it under `RealtimeScope`.
- The demand and in-use counters are relaxed atomics used only for sizing decisions.

Memory: 38016 B per slot. Chunk 0 is 4.8 MiB of BSS, and each added chunk is 4.8 MiB of uninitialised heap
whose pages become resident only as slots are used. That is the memory the old heap path held for live
handles. The maximum is 32 chunks (4096 slots).

## Tests

- **Round-3 regression (RED -> GREEN):** `tests/src/core/NoteStartAllocationTest.cpp`, slot
  `manyOverlappingSampleClipsStartAndEndWithoutTouchingTheHeap`.
  - **Setup:** 300 overlapping sample clips on one track. That is more than round 2's fixed 256 slots and
    more than one chunk plus headroom, so it spans the scheduler's 64-clip batches. All share one decoded
    kick.
  - **Measured:** the song plays through the real `SampleTrack::play` scheduling and `disposePlayHandle`
    disposal, past the kick's end, then stops and renders 8 more periods. The allocation probe is armed
    around every `renderNextPeriod()`.
  - **Assertions:** all 300 clips started in the first pass; no period allocated; no period freed; the
    output sounded.
  - On round-2 code it fails with `period 0 allocated 44 times` (300 - 256).
- **Retained round-2 regression:** `theReportedSessionAllocatesNothingOnTheRenderThread` (the reported
  session) still passes.
- **New contract**, in `tests/src/core/SamplePlayHandleRetireTest.cpp`. Round 2's
  `theSlabServesItsSlotsThenTheHeapAndTakesTheSlotsBack` is replaced, as the reviewer asked:
  - `demandGrowsStorageAheadOfUse`: 200 clips raise demand by 200, capacity >= demand + headroom, and
    deleting the clips gives the demand back;
  - `anExhaustedSlabRefusesWithoutTheHeapUntilTheControlThreadGrowsIt`: with every slot held, a nothrow
    new returns nullptr with 0 allocations and `storageExhaustions` + 1; the throwing new still serves a
    non-realtime caller from the heap; `topUpStorageOnControlThread()` grows, and the next nothrow new
    succeeds;
  - `aSampleClipThatFindsNoStorageStartsOnALaterPass`: exhaustion through the scheduling path. With every
    slot held, one rendered period leaves the clip not playing, with `sampleVoiceOverflows` + 1 and 0
    allocations. Once the slots are released, the next period starts it;
  - `aHeapBackedHandleDisposedOnTheRenderPathIsRetiredNotFreed`: under `RealtimeScope`, `handOverToOwner()`
    returns true with 0 frees, and `reclaimRetired()` frees it afterwards;
  - `aSlabBackedHandleIsStillDeletedInPlace`: `handOverToOwner()` returns false, and the delete frees
    nothing;
  - kept: `aDerivedClassBiggerThanASlotIsPlacedOnTheHeap` and
    `aHandleDeletedThroughTheBasePointerReturnsItsSlot`.
  - Existing slot `disposingASlippedCompHandleDoesNotFreeOnTheRenderPath`: its final "an ordinary handle
    is not handed over" check now uses a slab handle (`new (std::nothrow)`) instead of a stack object. Its
    assertion is unchanged. An "ordinary" handle is now a slab one: a stack handle never reaches engine
    disposal, which `delete`s.
- **Unchanged and passing:** `AudioBusPlayHandleQueueTest::realtimeStandaloneBusNameIsStaticAcrossConstructions`
  (its exact count of 2, from round 2).
- **Deterministic:** no wall-clock timing, sleeps or threads. The seams are the thread-local operator-new
  probe (`tests/src/core/AllocationProbe.h`) armed around each `renderNextPeriod()`; the
  `storageCapacity()`, `storageDemand()`, `storageExhaustions()` and `heapBackedAllocations()` counters;
  `sampleVoiceOverflows()`; and `topUpStorageOnControlThread()`, which the test calls directly in place of
  the 100 ms timer. Period counts are derived from the sample length and `framesPerPeriod()`.

## Commands and EXIT codes

The logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6.r3/logs`,
called `L` below. ctest ran from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED, round-2 code, test written first | `cmake --build build --target NoteStartAllocationTest -j4` | 0 | build-1.log |
| RED, round-2 code, test written first | `ctest -R NoteStartAllocationTest --output-on-failure` | 8 | test-1.log (`period 0 allocated 44 times`) |
| GREEN, first run | `cmake --build build --target zene NoteStartAllocationTest SamplePlayHandleRetireTest AudioBusPlayHandleQueueTest -j4` | 0 | build-2.log |
| GREEN, first run | `ctest -R "NoteStartAllocationTest\|SamplePlayHandleRetireTest\|AudioBusPlayHandleQueueTest" --output-on-failure` | 0 | test-2.log (3/3) |
| siblings, first run | FrozenTakeHandoffTest, MixerToolsTest, SampleClip* | 0 / 0 | build-3.log / test-3.log (18/18) |
| 4b revert | `git diff -- include/SamplePlayHandle.h src/core/SamplePlayHandle.cpp src/tracks/SampleTrack.cpp src/core/SampleClip.cpp src/core/AudioEngine.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 | |
| 4b RED | `cmake --build build --target NoteStartAllocationTest -j4` | 0 | build-4.log |
| 4b RED | `ctest -R NoteStartAllocationTest --output-on-failure` | **8** | test-4.log |
| 4b re-apply | `git apply $L/fix.patch` | 0 | (5 files, +221/-42) |
| 4b GREEN | `cmake --build build --target zene NoteStartAllocationTest SamplePlayHandleRetireTest AudioBusPlayHandleQueueTest -j4` | 0 | build-5.log |
| 4b GREEN | `ctest -R "NoteStartAllocationTest\|SamplePlayHandleRetireTest\|AudioBusPlayHandleQueueTest" --output-on-failure` | **0** | test-5.log (3/3) |
| wider siblings | build FrozenTakeHandoffTest MixerToolsTest ArticulationPlaybackTest InstrumentTrackRenderPathTest TrackSynthesisLoadTest | 0 | build-6.log |
| wider siblings | `ctest -R "FrozenTakeHandoffTest\|MixerToolsTest\|SampleClip\|ArticulationPlaybackTest\|InstrumentTrackRenderPathTest\|TrackSynthesisLoadTest" --output-on-failure` | 0 | test-6.log (21/21) |
| per-slot | `./SamplePlayHandleRetireTest` (in build/tests) | 0 | test-7.log: `Totals: 10 passed, 0 failed, 0 skipped` |
| per-slot | `./NoteStartAllocationTest` (in build/tests) | 0 | test-8.log: `Totals: 6 passed, 0 failed, 0 skipped` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log |

The RED failure in test-4.log:
```
FAIL!  : NoteStartAllocationTest::manyOverlappingSampleClipsStartAndEndWithoutTouchingTheHeap() 'report.allocating < 0' returned FALSE. (period 0 allocated 44 times)
   Loc: [../../tests/src/core/NoteStartAllocationTest.cpp(371)]
```
The SamplePlayHandleRetireTest matrix slots use the new API, so they cannot compile with the product
change reverted. They are contract tests; the RED proof is the NoteStartAllocationTest slot.

Gate table (gates-1.log): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology and doc-figures all PASS with exit 0. complexity and file-length: PASS, no new item in your
files. `RESULT: PASS`.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Yes:
  `manyOverlappingSampleClipsStartAndEndWithoutTouchingTheHeap`. With the round-3 product diff reverted
  (`git apply -R fix.patch`), ctest gave EXIT=8 with `period 0 allocated 44 times` (test-4.log). With it
  re-applied, EXIT=0 (test-5.log, and test-8.log per slot). The round-2 regression
  `theReportedSessionAllocatesNothingOnTheRenderThread` is retained and passes.
- **The test is deterministic.** It has no wall-clock timing, sleeps or threads. The seams are the
  thread-local allocation probe (`tests/src/core/AllocationProbe.h`), the slab's counters
  (`storageCapacity`, `storageDemand`, `storageExhaustions`, `heapBackedAllocations`),
  `AudioEngine::sampleVoiceOverflows()`, and a direct `topUpStorageOnControlThread()` call in place of the
  100 ms timer. The audio device is stopped, so the test thread renders every period itself.
- **The fix is at the cause and complete.** The cause is the render-thread clip start and disposal. Both
  paths are covered: the start through nothrow new with a latch-clearing backstop, and the disposal
  through slab return or retire.
  - Every caller and sibling was checked: `handOverToOwner`'s single caller (`AudioEngine.cpp:463`) and its
    only override (TestTone, unchanged), the derived PreviewPlayHandle, the non-realtime `new` sites
    (TapTempo, FileBrowser), the SampleVoicePool members (unaffected), and every SampleClip constructor.
  - Sibling families pass: SampleClip* (16), FrozenTakeHandoffTest, MixerToolsTest,
    ArticulationPlaybackTest, InstrumentTrackRenderPathTest, TrackSynthesisLoadTest and
    AudioBusPlayHandleQueueTest (21/21 in test-6.log).
- **No collateral damage.**
  - No file format or project data changed, so old projects load exactly as before.
  - No caller is refused:
    - non-realtime `new` still falls back to the heap when the slab is full;
    - overlapping clips all start (300/300 in the regression);
    - the only refusal is the render-thread backstop, which defers a clip to the next pass instead of
      allocating, and the control thread grows capacity ahead of demand, so it is not reached in
      practice.
  - The capacity limit is 4096 slots (32 chunks). It bounds slab growth only, not playback.
- **ALREADY-FIXED / FALSE-POSITIVE code reference.** Not applicable: the verdict is FIXED.
- **Realtime.** Nothing callable under `RealtimeScope` allocates, frees, locks, waits or logs. That covers
  both `operator new`s on the slab path, `operator delete` on a slab slot, `noteStorageLow` (two atomic
  stores), `handOverToOwner`/`retireSelf` (one CAS) and `releaseClipStorage`. The mutex and chunk
  allocation are control-thread only. No undo step or control command was added.
- **Reviewer's other points.** The `Testing/` directory is not present in the worktree root now
  (`ls -la Testing` gave "No such file or directory"), and `git status` is clean after the commit. The
  allocation test does not establish the cause of the wall-clock deadline misses. That limit is stated
  under History above.
- **`AudioEngine.cpp` changed** (one line), so the proof manifest carries a `state-sequence` from the
  regression test: stopped, 300 clips loaded -> playing, all 300 started in period 0 -> playing, kick ended
  and handles disposed -> stopped, 8 more periods. No allocation or free occurred in any of these states.

Delegation:
- Sonnet #1 wrote the 300-clip RED regression and ran it on round-2 code (EXIT=8, 44 allocations).
- Sonnet #2 implemented the growable slab, nothrow start, demand reservation and retire rule I designed,
  plus the matrix tests, and ran the first GREEN and sibling runs.
- Haiku ran the 4b revert/RED/re-apply/GREEN sequence, the wider sibling families and the gates.
- I reviewed every diff, searched every `handOverToOwner` caller and override, ran the per-slot binaries,
  and wrote this report.

## Other findings

- The same sweep chunk flags `audio-clipping` on `a-piano-roll-note-entry`: the master held peak rose from
  0.883 to 1.278. This is a level question, not investigated here.
- `PlayHandle::m_playHandleOverflow` (`include/PlayHandle.h:186`) is a `std::vector` that is filled only
  for a period longer than `InlineBufferFrames`. The engine period always fits
  (`src/core/PlayHandle.cpp:37`). Not investigated.
- The sweep's perf sampler records only the `late` count, not `cpu.load`'s `late_periods.marks`
  (`took_us`, position). Capturing the marks would let a dropout finding name the overrunning period.

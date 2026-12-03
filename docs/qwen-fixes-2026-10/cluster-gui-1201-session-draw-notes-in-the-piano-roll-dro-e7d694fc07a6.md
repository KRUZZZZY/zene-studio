FIXED

# gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: Piano Roll playback misses render-period deadlines

gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: FIXED

Round 2. Round 1 reported NEEDS-CONTEXT and was sent back for having no test. This round measures the
reported session itself, a tripleoscillator MIDI clip plus a sample clip plus ReverbSC on Master, and asks
whether any render period heap-allocates. One still did: **every sample-clip start heap-allocated its
`SamplePlayHandle` on the render thread, and every clip end freed it there.** That is fixed here.

## Diagnosis

1. The sweep (050/m0-train-58) ran on 2026-12-01 at 17:38 (`sweep.log`), on the Dummy backend
   (`chunk-01/events.jsonl`, use `start`). Its build predates commit 22211a4780, authored 2026-12-02 09:01
   for sibling cluster `gui-1201-session-play-and-stop-dropouts-e7d694fc07a6`. That commit removed the
   heap allocations a note start made on the render thread (the handle's period buffer, BaseDetuning and the
   tuning singleton). `git merge-base --is-ancestor 22211a4780 HEAD` gave exit 0, so it is on this branch.
   Its guard, `NoteStartAllocationTest::aPlayedClipAllocatesNothingOnTheRenderThread`, covers only a
   tripleoscillator clip.
2. The new slot `NoteStartAllocationTest::theReportedSessionAllocatesNothingOnTheRenderThread` plays the
   whole reported session. On this branch it failed: `period 0 of the play allocated 1 times`
   (`logs/test-1.log`). A gdb backtrace on the armed probe (`logs/gdb-3.log`) is
   `operator new <- SampleTrack::play(...)::{lambda()#1} <- SampleTrack::play <- Song::processNextBuffer
   <- AudioEngine::renderStageNoteSetup <- AudioEngine::renderNextPeriod`. That is the
   `auto smpHandle = new SamplePlayHandle(st, scheduled.window);` in `flushScheduledClips`, at
   `src/tracks/SampleTrack.cpp:222`. The finished handle is deleted on the render thread by
   `AudioEngine::disposePlayHandle` (`src/core/AudioEngine.cpp:453-468`, `else { delete handle; }`).
   `sizeof(SamplePlayHandle)` is 38016 bytes, so each clip start was a 38 KB malloc on the render thread.
3. ReverbSC is not an allocator: in the reported session, only period 0, the sample clip's start,
   allocated. TripleOscillator builds its note state in place (`plugins/TripleOscillator/TripleOscillator.cpp:330-349`).

Limit of the claim: the sweep's `late` count is wall-clock (`src/core/AudioEngineProfiler.cpp:48-50`) on
a non-real-time Dummy thread (`include/AudioDummy.h:93-124`), and the samples hold only the count. This
fix removes the last render-thread heap allocation and free in the reported playback path. It cannot prove
that every one of the three late periods came from an allocation, rather than from OS preemption on a
loaded host.

## Fix

`SamplePlayHandle` gets a class-level `operator new` / `operator delete`, backed by a preallocated
static slab of `PooledStorageSlots` (256) slots. This is the same idea as NotePlayHandleManager's pool for
notes.
- `include/SamplePlayHandle.h:73-91`: the declarations, `PooledStorageSlots` and `heapBackedAllocations()`.
- `src/core/SamplePlayHandle.cpp:46-157`: the slab, in zero-initialised static storage. Its free list is a
  lock-free Treiber stack of slot indices, with an ABA tag in the 64-bit head and
  `static_assert(is_always_lock_free)`. A CAS bump counter hands out never-used slots and never counts past
  the slab.
  - `operator new` takes a slot. Only if the slab is full, or the object is bigger than a slot (a derived
    class), does it fall back to `::operator new`, counted by `heapBackedAllocations()`. **No caller is
    refused.**
  - `operator delete` decides **by address**. A slab slot goes back on the stack, and anything else goes to
    `::operator delete`.
  - Neither function locks, allocates, logs or waits. Each is CCN <= 10 (the complexity gate passed).

Every caller and sibling was checked, and none changed:
- `src/tracks/SampleTrack.cpp:222` is the clip start on the render thread, and the fixed path.
- The other `new SamplePlayHandle` sites run on the control or GUI thread and now use the slab too:
  `plugins/TapTempo/TapTempo.cpp:59`, `src/gui/FileBrowser.cpp:859`, and the tests.
- The derived classes are `TestTonePlayHandle` (`src/core/ControlCommandsAudioTestTone.cpp:82`) and
  `PreviewPlayHandle` (`src/core/ControlCommandsBrowserMedia.cpp:163`). Each is bigger than a slot, so it
  goes to the heap as before and is freed by address. This is tested.
- The engine deletes through `PlayHandle*` (`AudioEngine.cpp:468`). The virtual destructor makes the
  deleting destructor use `SamplePlayHandle::operator delete`. Tested.
- `SamplePlayHandle::reclaimRetired()` deletes retired heap-backed handles on the control thread, and its
  `delete` returns the slot the same way.
- `AudioEngine::SampleVoicePool` (`src/core/AudioEngine.cpp:158-168`) holds handles as **members**, never via
  `new`, so it is untouched.

Concurrency, reasoned because local TSan does not run on this box: push publishes the slot with a release
CAS and pop takes it with an acquire CAS. That orders one thread's destruction of an object before another
thread's construction in the same slot. The tag changes on every push and pop, so a stale head cannot
succeed in a CAS (ABA). The new tests are single-threaded.

Memory: 256 × 38016 B ≈ 9.3 MiB of zero-initialised static storage. Pages become resident only as slots
are used, which is the same memory the heap held for live handles before. A slot's first use costs a
few minor page faults (zero pages), with no malloc or lock.

## Tests

- **Regression (RED -> GREEN):** `tests/src/core/NoteStartAllocationTest.cpp`, slot
  `theReportedSessionAllocatesNothingOnTheRenderThread`.
  - It builds the session: a tripleoscillator clip, a sample track whose clip holds
    `data/samples/drums/bassdrum01.ogg`, and `reverbsc` on the master channel.
  - It plays from tick 0 past the notes, stops, renders 8 more periods, and asserts that no period allocates
    on the render thread (`AllocationProbe.h`).
  - It also asserts that the sample loaded, the reverb instantiated and the output sounded, so a pass is not
    vacuous.
  - `tests/CMakeLists.txt` adds the `reverbsc` build dependency and a `ZENE_SOURCE_DIR` compile definition
    for the sample path.
- **Test matrix**, in `tests/src/core/SamplePlayHandleRetireTest.cpp`:
  - exhaustion and reuse: `theSlabServesItsSlotsThenTheHeapAndTakesTheSlotsBack`. 256 handles add 0 heap
    placements, the 257th adds exactly 1, and after deleting them a new handle is again a slot;
  - oversized derived class: `aDerivedClassBiggerThanASlotIsPlacedOnTheHeap`. It is placed on the heap and
    deleted through `PlayHandle*`;
  - base-pointer delete: `aHandleDeletedThroughTheBasePointerReturnsItsSlot`. The same slot is handed out
    again, with no heap growth.
- **Existing count updated (tightened, not weakened):**
  `tests/src/core/AudioBusPlayHandleQueueTest.cpp:509-511`, `realtimeStandaloneBusNameIsStaticAcrossConstructions`.
  It counted exactly 4 operator-new calls: two handles plus their two standalone buses. The handles now come
  from the slab, so the exact count is 2, the buses. It is still an exact `QCOMPARE`, and the bus-name
  pointer-identity assertion is unchanged. In the RED run it fails with `Actual 4, Expected 2`, which is a
  second independent proof that the handles no longer allocate.
- **Deterministic:** no wall-clock timing, sleeps or threads. The seams are the thread-local
  operator-new probe (`tests/src/core/AllocationProbe.h`, armed around each `renderNextPeriod()`), the
  `heapBackedAllocations()` counter, and a fixed period count from `Engine::framesPerTick()`.

## Commands and EXIT codes (from the logs in `.../gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6.r2/logs`)

`L` = that log folder. ctest ran from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED, before any fix | `cmake --build build --target NoteStartAllocationTest -j4` | 0 | build-1.log |
| RED, before any fix | `ctest -R NoteStartAllocationTest --output-on-failure` | 8 | test-1.log (`period 0 of the play allocated 1 times`) |
| GREEN | `cmake --build build --target zene NoteStartAllocationTest SamplePlayHandleRetireTest AudioBusPlayHandleQueueTest -j4` | 0 | build-5.log |
| GREEN | `ctest -R "NoteStartAllocationTest\|SamplePlayHandleRetireTest\|AudioBusPlayHandleQueueTest" --output-on-failure` | 0 | test-5.log (3/3 passed) |
| 4b, revert | `git diff -- include/SamplePlayHandle.h src/core/SamplePlayHandle.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 | |
| 4b, RED | `cmake --build build --target NoteStartAllocationTest AudioBusPlayHandleQueueTest -j4` | 0 | build-6.log |
| 4b, RED | `ctest -R "NoteStartAllocationTest\|AudioBusPlayHandleQueueTest" --output-on-failure` | **8** | test-6.log (both failed; see below) |
| 4b, re-apply | `git apply $L/fix.patch` | 0 | |
| 4b, GREEN | `cmake --build build --target zene NoteStartAllocationTest AudioBusPlayHandleQueueTest -j4` | 0 | build-7.log |
| 4b, GREEN | `ctest -R "NoteStartAllocationTest\|AudioBusPlayHandleQueueTest" --output-on-failure` | **0** | test-7.log (2/2 passed) |
| siblings | `cmake --build build --target AudioBusPlayHandleQueueTest FrozenTakeHandoffTest MixerToolsTest -j4` | 0 | build-3.log |
| siblings | `ctest -R "AudioBusPlayHandleQueueTest\|FrozenTakeHandoffTest\|MixerToolsTest"` | 8 | test-3.log: only the stale count of 4, since updated to 2 and green in test-5/test-7; FrozenTakeHandoffTest and MixerToolsTest passed |
| siblings | build of the 16 `SampleClip*` tests / `ctest -R "SampleTrack\|SampleClip"` | 0 / 0 | build-4.log / test-4.log (16/16) |
| gates | `python3 .../qwen/feature_check.py <worktree>` | 0 | gates-1.log (all PASS, `RESULT: PASS`) |

The RED failures in test-6.log:
```
FAIL!  : NoteStartAllocationTest::theReportedSessionAllocatesNothingOnTheRenderThread() 'report.playing < 0' returned FALSE. (period 0 of the play allocated 1 times)
FAIL!  : AudioBusPlayHandleQueueTest::realtimeStandaloneBusNameIsStaticAcrossConstructions() Compared values are not the same
   Actual   (lmms::test::tlAllocationCount): 4
   Expected (std::uint64_t{2})             : 2
```
The new `SamplePlayHandleRetireTest` slots use the new API (`heapBackedAllocations()`,
`PooledStorageSlots`), so they cannot compile with the fix reverted. They are matrix tests, not the RED
proof.

Gate table (gates-1.log): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology and doc-figures all PASS with exit 0. complexity and file-length: PASS, no new item.
`RESULT: PASS`.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Yes. Reverting with
  `git apply -R fix.patch` and building gave ctest EXIT=8 (test-6.log), and re-applying gave EXIT=0
  (test-7.log). The failure lines are quoted above.
- **The test is deterministic.** It has no wall-clock timing, sleeps or threads. The seams are the
  thread-local operator-new probe (`tests/src/core/AllocationProbe.h`, armed around each
  `renderNextPeriod()` call), the `SamplePlayHandle::heapBackedAllocations()` counter, and a period count
  derived from `Engine::framesPerTick()`. The audio device is stopped in `initTestCase`, so the test thread
  renders every period itself.
- **The fix is at the cause and complete.** The cause is the render-thread `new`/`delete` of the clip's
  handle (`SampleTrack.cpp:222`, `AudioEngine.cpp:468`). The class-level allocator covers both, and every
  other path into the same storage:
  - the control-thread `new` sites (TapTempo, FileBrowser, tests);
  - the derived classes (heap by size, freed by address; tested);
  - `reclaimRetired()`'s control-thread delete;
  - the `SampleVoicePool` member handles, which never use `new` and are unaffected.
  - Sibling families: SampleClip* (16/16), FrozenTakeHandoffTest and MixerToolsTest pass, and
    AudioBusPlayHandleQueueTest passes with its exact count updated.
- **No collateral damage.**
  - No project or file format changed, so old projects and saved data load exactly as before.
  - The slab adds no limit. Past 256 live handles, or for a bigger derived object, `operator new` falls back
    to the global heap, exactly the old behaviour, and counts it. No caller is ever refused (tested by the
    exhaustion slot).
  - Behaviour outside allocation is unchanged. The one existing test edit replaces an exact count of 4 with
    an exact count of 2, the two handle allocations this fix removes, and the bus-name assertion is
    unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE code reference.** Not applicable: the verdict is FIXED. The earlier
  note-start part of the same playback path was fixed after the sweep by 22211a4780 (an ancestor of HEAD),
  which this fix complements.
- Realtime, undo and commands: nothing new on the audio thread allocates, frees, locks, waits or logs; the
  slab is lock-free CAS on static storage. No undo step or control command was added.
- `AudioEngine*` / `Song*` / `*Record*` / `*Undo*` / `*Transport*` / `Take*` files were not changed, and
  nothing under `src/gui` changed.

Delegation:
- Sonnet #1 wrote the reported-session regression slot and its CMake hookup, built and ran it (RED), and
  located the allocating frame with gdb.
- Sonnet #2 implemented the slab I designed and the three matrix tests, and ran the sibling families.
- Haiku ran the GREEN build and test, the 4b revert/RED/re-apply/GREEN sequence, and the gates.
- I reviewed every diff. I dropped Sonnet's comment-only edit to SampleTrack.cpp and its registration line,
  removed a debug print, and made the one-line exact-count update in AudioBusPlayHandleQueueTest.

## Other findings

- The same sweep chunk flags `audio-clipping` on `a-piano-roll-note-entry`: the master held peak rose from
  0.883 to 1.278. This is a level question, not investigated here.
- `PlayHandle::m_playHandleOverflow` (`include/PlayHandle.h:186`) is a `std::vector` that is filled only for
  a period longer than `InlineBufferFrames`. That would allocate on the render thread for over-long periods.
  It is not this cluster's path (the engine period always fits, `src/core/PlayHandle.cpp:37`), and it was
  not investigated.
- The sweep's perf sampler records only the `late` count, not `cpu.load`'s `late_periods.marks` (`took_us`,
  position). Capturing the marks would let future dropout findings name the period that overran.

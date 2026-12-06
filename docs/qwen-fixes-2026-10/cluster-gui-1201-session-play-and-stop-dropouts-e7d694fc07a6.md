FIXED

# gui-1201-session-play-and-stop-dropouts-e7d694fc07a6: Playback misses render-period deadlines

gui-1201-session-play-and-stop-dropouts-e7d694fc07a6: FIXED

Round 2. Round 1 reported NEEDS-CONTEXT with no test, and the submit check sent it back ("tests: no
test added or changed"). This round measured the repro's playback path with the allocation probe and
found a real realtime defect in the stage the finding points at (`renderStageNoteSetup`,
`src/core/AudioEngine.cpp:1242`). This change fixes that defect.

## Verdict: REAL, and what exactly is fixed

**Defect.** Every period in which a note starts heap-allocates on the render thread, inside
`AudioEngine::renderNextPeriod()` → `renderStageNoteSetup()` → `Song::processNextBuffer` →
`InstrumentTrack::triggerNote` → `NotePlayHandleManager::acquire`
(`src/core/NotePlayHandle.cpp` ~817-829):

1. `PlayHandle::PlayHandle` built its period buffer with `BufferManager::acquire()`
   (`src/core/PlayHandle.cpp:41` before the fix), which is `std::vector<SampleFrame>(s_framesPerPeriod)`
   (`src/core/BufferManager.cpp:42`, 2048 bytes). That is one allocation per note start, and a free
   when the note ends.
2. `NotePlayHandle::NotePlayHandle` did `m_baseDetuning = new BaseDetuning(...)`
   (`src/core/NotePlayHandle.cpp:92` before the fix), with a `delete` in the destructor (`:152`).
   That is another allocation per root note start.
3. The first note of the process created the `SessionTuning` singleton lazily
   (`src/core/SessionTuning.cpp:177-182`, `new SessionTuning()` plus a `Keymap`), reached from
   `NotePlayHandle::updateFrequency` (`NotePlayHandle.cpp` ~688). That allocation, and a QObject
   created on the render thread, happened once on the audio thread.

Measured before the fix: the first play period allocated 5 times, each later note-start period 2
times, and steady periods 0. The regression test reproduces it: `period 0 of the play allocated 5
times` (`logs/33-test-red.log`). Allocating on the audio thread breaks the realtime rule. When the
host is paging, as it was in the sweep, a `malloc` that needs fresh pages can block the render
thread for milliseconds: the "late period" the sweep counted.

**Fix (at the cause, smallest change):**
- `include/PlayHandle.h`, `src/core/PlayHandle.cpp`: the period buffer is inline storage
  (`std::array<SampleFrame, InlineBufferFrames>`, 256 frames, `static_assert`ed equal to
  `DEFAULT_BUFFER_SIZE`). `buffer()` is a span of `BufferManager::framesPerPeriod()` frames into it.
  The engine's period is `std::min(framesPerAudioBuffer, DEFAULT_BUFFER_SIZE)`
  (`src/core/AudioEngine.cpp:491`), so it always fits. A heap fallback keeps the old behaviour for
  any caller that initialises the manager with a longer period. `doProcessing()` and `buffer()`
  behave as before, with the same size and the same zeroing. `PlayHandle` stays non-copyable
  (`QMutex`), so the span cannot dangle.
- `include/BufferManager.h`: an inline `framesPerPeriod()` accessor. `acquire()` is unchanged; it is
  still used by `AudioBusHandle` on the control side.
- `include/NotePlayHandle.h`, `src/core/NotePlayHandle.cpp`: the root note's `BaseDetuning` is an
  inline `std::optional` member (`emplace`, no `new`/`delete`). Sub-notes still point at the
  root's, as before.
- `NotePlayHandleManager::init()` (`src/core/NotePlayHandle.cpp:800`) creates the `SessionTuning`
  singleton. Its only production caller is startup on the main thread (`src/core/main.cpp:690`), so
  the singleton is no longer created on the render thread.

**What this does not claim.** The sweep also recorded late periods while idle: 44 in 12010 idle
samples across the run's 14 chunks, against 14 in 616 playing samples. The process's resident size
was 20-55 MB of about 300 MB, so the host was paging an unprivileged Dummy-device render thread
(`include/AudioDummy.h:93-95`, plain `start()`). The measured window excludes the engine lock
(`AudioEngine.cpp:1226` lock, then the timer `:1236`-`:1311`). The idle late periods come from the
host, and no code change removes them (round 1's analysis, `../r1/logs/01-perf-analysis.log`). This
fix removes the render-thread allocations that note starts added to every playing session.

## Regression test

`tests/src/core/NoteStartAllocationTest.cpp` (new; registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt` and `tests/all-sources.txt`):
- `aPlayedClipAllocatesNothingOnTheRenderThread` runs the repro: a tripleoscillator track and a
  one-bar clip with keys 60/64/67 at ticks 0/48/96, length 24. It plays from bar 1 and renders every
  period synchronously with the thread-local allocation probe (`tests/src/core/AllocationProbe.h`)
  armed. It asserts that no period allocates, through the note starts, the note ends and 8 periods
  after stop, and that the clip actually sounded, so a zero cannot be vacuous. It is deterministic:
  it counts allocations, with no clock, sleep or second thread. The engine device is stopped and
  periods are rendered by direct `renderNextPeriod()` calls.
- `aPlayHandleBufferIsOnePeriodLong` covers the reconfiguration and fallback paths. A handle's
  buffer is exactly one period long for periods of 0, 48, the engine's, and 2 × `DEFAULT_BUFFER_SIZE`
  (the heap fallback).

Test matrix:
- **Normal:** the play path (test a).
- **Reconfiguration:** a different `BufferManager::init` value (test b).
- **Exhaustion:** a period longer than the inline buffer falls back to the heap (test b). Exhausting
  the note pool (`NotePlayHandleManager::extend`) is inherited and out of scope.
- **Audio thread:** no new allocation, lock, wait or log. The fix only removes allocations.
- **Platforms:** `std::array`, `std::span` and `std::optional` (C++20), no Qt-6-only API.

**Existing test changed: `tests/src/core/ArticulationPlaybackTest.cpp`
(`anArticulationAddsNoAllocationOnTheAudioThread`).** Its guard
`QVERIFY2(plain > 0, "the probe counted nothing in a period that starts a note: it is not counting")`
used the note-start allocation, which is this bug, as proof that the probe counts. With the fix that
period allocates nothing, so the guard failed (`ArticulationPlaybackTest ... 'plain > 0' returned
FALSE`, family run `logs/25-test-family.log`). I replaced it with two checks, and the test is
stricter, not weaker:
- `QCOMPARE(plain, 0)`: the period that starts a note allocates nothing. Its own assertion
  `withArticulation <= plain` now means the articulation path allocates zero.
- A positive control: one deliberate `::operator new(64)` in a counting window must count exactly 1,
  so the probe is shown to count without relying on the defect.

The edit fits the file-length ratchet: the file is at 500 code lines, and the gate passes.

## Commands and EXIT codes (logs in `.../gui-1201-session-play-and-stop-dropouts-e7d694fc07a6.r2/logs`)

- RED, before the fix: `cmake --build build --target zene NoteStartAllocationTest -j4` →
  `20-build-red.log` EXIT=0. `cd build/tests && ctest -R NoteStartAllocation --output-on-failure` →
  `21-test-red.log` EXIT=8 (`period 0 of the play allocated 5 times`).
- GREEN: `22-build-green.log` EXIT=0, `23-test-green.log` EXIT=0.
- Family run, before the ArticulationPlayback guard change: `24-build-family.log` EXIT=0,
  `25-test-family.log` EXIT=8. 17/18 passed; the one failure was ArticulationPlaybackTest's guard,
  discussed above.
- Step 4b proof:
  - `cmake --build build --target zene NoteStartAllocationTest ArticulationPlaybackTest -j4` →
    `30-build-green.log` EXIT=0. `ctest -R "NoteStartAllocation|ArticulationPlayback"
    --output-on-failure` → `31-test-green.log` EXIT=0 (2/2).
  - `git diff -- include/BufferManager.h include/NotePlayHandle.h include/PlayHandle.h
    src/core/NotePlayHandle.cpp src/core/PlayHandle.cpp > logs/fix.patch && git apply -R
    logs/fix.patch` EXIT=0.
  - Rebuild → `32-build-red.log` EXIT=0. `ctest -R NoteStartAllocation --output-on-failure` →
    `33-test-red.log` **EXIT=8**: `FAIL! : NoteStartAllocationTest::aPlayedClipAllocatesNothingOnTheRenderThread()
    'playing < 0' returned FALSE. (period 0 of the play allocated 5 times)`.
  - `git apply logs/fix.patch` EXIT=0. Rebuild → `34-build-green2.log` EXIT=0.
    `ctest -R "NoteStartAllocation|ArticulationPlayback" --output-on-failure` → `35-test-green2.log`
    **EXIT=0** (100% passed out of 2).
- Gates: `python3 .../feature_check.py <worktree>` → `43-feature-check.log` **EXIT=0**, RESULT: PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length all PASS). The earlier runs 40-42 failed on registration
  before the new file was staged and on file-length, both fixed as described.
- Full rebuild and wide test run: see "Full rebuild" below.

## Full rebuild

- `cmake --build build --target all -j4` → `50-build-all.log` EXIT=97: the build guard refuses
  it (`bunny-guard: target 'all' not allowed`). I used named targets instead.
- `ctest -N -R "NoteStart|NotePlay|Note.*Play|Instrument|Allocation|Articulation|Mpe|Arpegg|Tuning|AudioBus|TripleOsc|Preset|UnmuteChase|TakeLaneComp|ClipTranspose|PlayHandle"`
  → `62-ctest-list.log` EXIT=0, 57 tests.
- `cmake --build build --target zene tripleoscillator kicker bitinvader organic sfxr monstro nes watsyn audiofileprocessor <47 test targets> -j4`
  → `64-build-named.log` **EXIT=0**. Run `63` (EXIT=2) asked for a test name with no target in this
  configuration (`No rule to make target 'Lv2InstrumentKeyRegressionTest'`). The ten names with no
  target here were dropped: the conditional Lv2/Clap/Vst3 instrument tests and two script-only ctest
  entries.
- `ctest -R "<same regex>" -j4 --output-on-failure` → `70-test-wide.log` EXIT=8:
  `82% tests passed, 10 tests failed out of 57`. All 47 built test targets pass except two:
  - The 8 Lv2/Clap/Vst3 instrument tests are "Not Run": they have no executable in this build
    configuration.
  - `ControlChainPresetTest` (`aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues`:
    `loadEffects(source, 2, &ids)` returned 1, expected 2) and `ControlChainPresets` ("this build
    loaded only 1 effect(s), the proof needs 2") fail for an environmental reason. `loadEffects`
    loads whatever effect modules are built (`tests/src/core/ControlChainPresetTest.cpp`,
    `loadEffects`), and `ls build/plugins/*.so` in this tree shows exactly one effect module,
    `libamplifier.so`; the rest are instruments. The count depends on which plugins have been built,
    not on play-handle buffers. These tests do not touch the note-start path.
- Not rebuilt: the targets outside this list. Changing `PlayHandle.h`/`NotePlayHandle.h` changes
  object sizes, so the train's full build recompiles every includer. Locally, the guard allows only
  named targets.

Delegation: Sonnet (1) measured the repro's per-period allocations with a scratch probe test and
located the three sites (scratch reverted, logs 10-19). Sonnet (2) wrote the RED test, implemented
the fix I designed, did the registration, and ran the family (logs 20-27). Haiku (1) ran the step-4b
red/green sequence (logs 30-35). Haiku (2) ran the full `all` rebuild and the wide ctest (logs
50-61). I reviewed every diff and made the ArticulationPlaybackTest guard change and the
long-period case in test (b) myself.

## Other findings

- `NotePlayHandleManager::acquire`/`release` still take a `QReadWriteLock` on the render thread, and
  `extend()` allocates when the 256-slot pool runs out (inherited LMMS, `NotePlayHandle.cpp`
  ~817-860). Not hit by this repro. Worth its own item.
- `InstrumentTrack::m_processHandles.push_back` and `parent->m_subNotes.push_back` can grow on the
  render thread when their capacity is exceeded (not observed in this repro).
- The perf sweep counts late periods on the Dummy device on a shared, paging host with a threshold
  of 2. Idle runs alone produce about 3 per chunk (round 1 analysis).

## Self-check

- **The regression test fails with the product change reverted and passes with it.** I ran
  `git apply -R logs/fix.patch`, rebuilt (`32-build-red.log`, EXIT=0) and ran
  `ctest -R NoteStartAllocation --output-on-failure` → `33-test-red.log`, **EXIT=8**:
  `aPlayedClipAllocatesNothingOnTheRenderThread() 'playing < 0' returned FALSE. (period 0 of the play
  allocated 5 times)`. Then I ran `git apply logs/fix.patch` (EXIT=0), rebuilt
  (`34-build-green2.log`, EXIT=0) and ran `ctest -R "NoteStartAllocation|ArticulationPlayback"` →
  `35-test-green2.log`, **EXIT=0** (2/2). The ArticulationPlayback guard was then compacted for the
  file-length ratchet with the same assertions. It passes in the wide run (`70-test-wide.log`, not in
  the failed list).
- **The test is deterministic.** It counts allocations, not time. The seam is the thread-local
  allocation probe (`tests/src/core/AllocationProbe.h`: `tlCountAllocations` / `tlAllocationCount`,
  armed around each `renderNextPeriod()`). The fixture stops the device thread
  (`audioDev()->stopProcessing()`), and the test renders every period itself on one thread. Notes,
  ticks and period counts are fixed values (keys 60/64/67, ticks 0/48/96, length 24; the
  `BufferManager::init` values 0, 48, the engine's period and 512). There are no sleeps, no clock and
  no second thread. Sonnet's scratch measurement confirmed that worker threads allocated nothing in
  these periods: a process-wide count matched the thread-local one.
- **The fix is at the cause and complete.** The allocations were removed where they happen.
  - `PlayHandle`'s constructor is the base of every handle (`NotePlayHandle`, `InstrumentPlayHandle`,
    `SamplePlayHandle`, `PresetPreviewPlayHandle`, `InputMonitorHandle`, `SessionCellPlayHandle`,
    `SampleRecordHandle`; `include/*.h`), so all of them get the inline buffer with the same size and
    zeroing.
  - `BufferManager::acquire()` has one other caller, `AudioBusHandle::prepareStorage`
    (`src/core/AudioBusHandle.cpp:117`, lazy, only while its buffer is empty). It is unchanged.
  - `m_baseDetuning` users (`NotePlayHandle.cpp:670, 760-762`, `NotePlayHandle.h:155`) read the
    same pointer. Sub-notes still share the root's (`:97`).
  - `NotePlayHandleManager::init()`'s production caller is `src/core/main.cpp:690`, on the main
    thread.
  - The family runs (`25-test-family.log`, `70-test-wide.log`) cover Mpe, SessionTuning, AudioBus,
    allocation, TakeLaneComp, UnmuteChase and other note tests.
- **No collateral damage.** Nothing in project or saved-data formats changed. The fix touches only
  in-memory buffers and object lifetime. No limit was added. A period longer than 256 frames, which
  only a test can ask for (every `BufferManager::init` call site uses 0, 48, 64, 256 or the engine's
  period, per Sonnet's check), still gets a full-length heap buffer. `aPlayHandleBufferIsOnePeriodLong`
  checks that with 512 frames. Each `NotePlayHandle` pool slot grows by the inline buffer (about 2 KB;
  256 slots ≈ 512 KB, allocated once at `NotePlayHandleManager::init`). This replaces the same 2 KB
  per sounding note previously allocated on the render thread. Gates pass (`43-feature-check.log`,
  EXIT=0). The two wide-run failures are environmental: only `libamplifier.so` is built as an effect,
  and the tests need two effects (see "Full rebuild").
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict is FIXED.

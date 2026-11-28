FIXED

# new-p14-167-port: the "SPSC" MIDI output queue had two producers

Verdict: **REAL**, fixed at the cause. `MidiOutQueue` is the realtime ALSA-sequencer output queue
(`include/MidiOutQueue.h`, used only by `MidiAlsaSeq`), and it was documented and implemented as
single-producer while two threads push into it. Its `push()` read the producer position, wrote the slot and
then wrote the position back, so two producers could load the same position: one of the two accepted events
was overwritten (lost) and the consumer could copy a slot that was still being written (corrupt). The queue
is now a bounded, lock-free multi-producer/single-consumer ring with one sequence number per slot.

## The defect (file:line)

- The pre-fix producer, in this branch's tree at `11347b71e8` (`include/MidiOutQueue.h:63-77`):
  `const auto write = m_write.load(std::memory_order_relaxed);` ... `m_slots[write & (Slots - 1)] =
  Command{...};` ... `m_write.store(write + 1, std::memory_order_release);`. Load, slot write, store back:
  a read-modify-write that only one thread may perform.
- Producer 1, the render thread: `src/tracks/InstrumentTrackNotes.cpp:252` / `:260` (note on / note off)
  -> `MidiPort::processOutEvent` (`src/core/midi/MidiPort.cpp:196`) ->
  `m_midiClient->processOutEventAt` (`:222`) -> `MidiAlsaSeq::processOutEventAt`
  (`src/core/midi/MidiAlsaSeq.cpp:352`) -> `enqueueOutEvent` (`:367`) ->
  `m_outQueue.pushAndRequestWake` (`:375`).
- Producer 2, the main thread: `MidiPort::updateOutputProgram()` (`src/core/midi/MidiPort.cpp:549`, a
  private slot wired to the bank/program models with `Qt::DirectConnection` at `:107-111`) ->
  `sendOutputPatch()` (`:558`) -> `processOutEvent` at `:565`, `:569`, `:571` -> the same client path.
  `MidiPort` states the threading itself: "written on whatever thread calls processOutEvent() (the audio
  thread for the note path, the caller for LED feedback)" (`include/MidiPort.h:126-131`).
- Not already fixed, and not covered by Q050-277: that fix routed `MidiClient::sendFromNonAudioThread`
  (the MIDI clock's capture sender) into a second queue, but the patch path enters through
  `processOutEvent`, not `sendFromNonAudioThread` (`src/core/midi/MidiPort.cpp:222`). The sibling was
  recorded, unfixed, by the earlier report: `docs/qwen-fixes-2026-10/cluster-new-p12-118.md:128-131`
  ("`MidiAlsaSeq`'s audio-path queue is a single-producer `MidiOutQueue` ... although
  `MidiPort::processOutEvent` is also called from the main thread (`sendOutputPatch()`); ... the sibling
  is left alone").

## The fix (`7bc59401b2`)

- `push()` claims the position with one compare-exchange (`include/MidiOutQueue.h:109`) and only then fills
  the slot, publishing it with a release store on the slot's own sequence (`:113`). A slot is written by
  exactly the producer that owns its position.
- `pop()` (`:151`) copies the value only after an acquire load shows the slot published, and frees it with
  `read + Slots` (`:159`) before publishing the head the producers read. A producer still writing the head
  slot makes `pop()` report "nothing yet" for that one call - it can never return a half-written command,
  and the wake the push requests brings the consumer back.
- Unchanged on purpose: `Capacity` (1024), `NoteOffReserve`/`Slots` (2048, power of two), the note-off rule
  (`limit`), the wake protocol (`pushAndRequestWake`/`acknowledgeWake`), `overflowCount()`, `dueNs`, the
  `Command` type and every public signature. The shape is the one this repo already uses for
  multi-producer queues (`include/MpscQueue.h`, `plugins/Vst3Effect/Vst3MidiQueue.h`).
- Comments that called the audio queue single-producer were corrected: `include/MidiAlsaSeq.h:223-225`,
  `src/core/midi/MidiAlsaSeq.cpp:370-372` and `:393-395`, `include/MidiClient.h:205-207`. The separate
  off-audio queue (`m_nonAudioQueue`, Q050-277) stays: it keeps its own room and its own refusal count, and
  moving it onto `m_outQueue` would change a tested contract outside this finding.
- Test seam: `MidiOutQueue::setPushHookForTesting` (`include/MidiOutQueue.h:73-81`, `#ifdef LMMS_TESTING`)
  holds the first producer between the position read and the claim. It is the only way to make the loss
  deterministic; the product never sets it and the product build has no hook call
  (`runPushHookForTesting` is empty without `LMMS_TESTING`).

## Test matrix

| Case | Test (all in this family run) |
| --- | --- |
| the finding: two producers, one claim window | `MidiOutQueueProducersTest::twoProducersKeepEveryAcceptedEvent` (new) |
| normal path, order, 100000 events | `MidiOutQueueTest::ProducerConsumer_PreservesOrder` |
| wake protocol, one wake per drain | `FirstPushAfterAnAcknowledgedDrainRequestsOneWake`, `FullQueue_RequestsNoWake` |
| failure / refusal, counted not silent | `FullQueue_CountsOverflowWithoutDroppingSilently` |
| exhaustion and the note-off reserve | `FullQueue_StillTakesTheNoteOffOfASoundingNote`, `NoteOffRoom_IsBoundedAndReservedForNoteOffs` |
| reconfiguration | none in this unit (a queue has no configuration); the client wiring is covered by `offAudioOutputNeverSharesTheAudioThreadsQueue` and `MidiAlsaSeqShutdownTest` |
| audio-thread rules | `AudioEnqueue_IsAllocationFreeAndLockFree` (allocation probe, 1000 push/pop); the producer path adds one atomic load and one compare-exchange, no allocation, lock, wait, syscall or log |
| platforms | header-only C++20 with `static_assert(std::atomic<std::uint64_t>::is_always_lock_free)`; no new OS API, no Qt-6-only call. Built and run on this Linux/ALSA box; the Qt5/MSVC CI compiles the same header |

## Commands and results (all from this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-167-port.r2/logs`.

| Step | Command | Result |
| --- | --- | --- |
| build, test + seam, no fix | `cmake --build build -j4 --target MidiOutQueueTest > .../logs/build-1-red.log 2>&1` | BUILD_EXIT=0 |
| run, test + seam, no fix | `ctest -R MidiOutQueue --output-on-failure > .../logs/test-1-red.log 2>&1` (from `build/tests`) | **TEST_EXIT=8**; the new slot failed: `'count == 2' returned FALSE (a producer's accepted event was overwritten and never reached the consumer)` |
| build with the fix | `cmake --build build -j4 --target zene MidiOutQueueTest > .../logs/build-2-green.log 2>&1` | BUILD_EXIT=0 |
| run with the fix | `ctest -R MidiOutQueue --output-on-failure > .../logs/test-2-green.log 2>&1` | TEST_EXIT=0 |
| family build (fixed) | `cmake --build build -j4 --target zene MidiOutQueueTest MidiAlsaSeqShutdownTest MidiOutTimingTest MidiAlsaRawShutdownTest ControllerScriptTest ExternalMidiDeviceTest MidiClockCaptureOutputTest MidiClockSourceTest MidiClockTest MidiJackOutScheduleTest MidiOssTest MidiReconnectTest MidiSndioTest RecordingPassTest RetroMidiCaptureCommandsTest CaptureMidiMenuTest ExternalDeviceCardTest MidiClockMenuTest MidiReconnectActionTest McuSurfaceTest McuSurfaceFeedbackTest MpscQueueTest > .../logs/build-3-family.log 2>&1` | BUILD_EXIT=0 |
| family run 1 | `ctest -R "MidiOutQueue\|MidiAlsaSeq\|MidiOutTiming\|MidiAlsaRaw\|MidiClock\|MidiJack\|MidiOss\|MidiSndio\|MidiReconnect\|RecordingPass\|RetroMidiCapture\|MpscQueue\|ControllerScript\|ExternalMidiDevice\|ExternalDeviceCard\|CaptureMidiMenu\|McuSurface" --output-on-failure > .../logs/test-4-family.log 2>&1` | TEST_EXIT=8: `ControlMidiReconnectSharedTest` Not Run (target not built yet) and `McuSurfaceFeedbackTest` failed (pre-existing, see Other findings) |
| 4b: product diff | `git diff -- include/MidiOutQueue.h include/MidiAlsaSeq.h include/MidiClient.h src/core/midi/MidiAlsaSeq.cpp > .../logs/fix.patch` | DIFF_EXIT=0 (231 lines) |
| 4b: revert | `git apply -R .../logs/fix.patch` | REVERT_EXIT=0 |
| 4b: rebuild reverted | `cmake --build build -j4 --target zene MidiOutQueueTest > .../logs/build-4-reverted.log 2>&1` | BUILD_EXIT=0 |
| 4b: run reverted | `./MidiOutQueueTest twoProducersKeepEveryAcceptedEvent > .../logs/test-6-reverted-red.log 2>&1` | **TEST_EXIT=1**, `'count == 2' returned FALSE` |
| pre-existing MCU check, reverted | `./McuSurfaceFeedbackTest > .../logs/test-6b-mcu-reverted.log 2>&1` | TEST_EXIT=1, same `recArmsTheTracksRecordRoute` failure -> not caused by this change |
| 4b: restore | `git apply .../logs/fix.patch` | APPLY_EXIT=0 |
| 4b: rebuild restored | `cmake --build build -j4 --target zene MidiOutQueueTest MidiAlsaSeqShutdownTest ... ControlMidiReconnectSharedTest > .../logs/build-5-restored.log 2>&1` | BUILD_EXIT=0 |
| 4b: run restored | `./MidiOutQueueTest twoProducersKeepEveryAcceptedEvent > .../logs/test-7-restored-green.log 2>&1` | TEST_EXIT=0 |
| family run 2 | `ctest -R "MidiOutQueue\|..." --output-on-failure > .../logs/test-8-family-final.log 2>&1` | TEST_EXIT=8: 25/26 pass; only `McuSurfaceFeedbackTest` (pre-existing); `ControlMidiReconnect` skips itself |
| gates, round 1 | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 .../feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | **GATES_EXIT=1**, `FAIL file-length NEW: new file over 500 lines: tests/src/core/MidiOutQueueTest.cpp (549)` - the regression was moved to its own file because of this |
| new test file: configure + build | `cmake --build build -j4 --target zene MidiOutQueueProducersTest MidiOutQueueTest > .../logs/build-6-newfile.log 2>&1` | BUILD_EXIT=2: the same invocation reconfigured the tree and then make did not yet know the new target ("No rule to make target"); re-running it is the next row |
| new test file: rebuild | `cmake --build build -j4 --target MidiOutQueueProducersTest MidiOutQueueTest > .../logs/build-7-newfile.log 2>&1` | BUILD_EXIT=0 |
| new test file, fixed | `./MidiOutQueueProducersTest > .../logs/test-9-newfile-green.log 2>&1` | TEST_EXIT=0 |
| final 4b: product diff | `git diff -- include/MidiOutQueue.h include/MidiAlsaSeq.h include/MidiClient.h src/core/midi/MidiAlsaSeq.cpp > .../logs/fix2.patch` | DIFF_EXIT=0 (231 lines) |
| final 4b: revert | `git apply -R .../logs/fix2.patch` | REVERT_EXIT=0 |
| final 4b: rebuild reverted | `cmake --build build -j4 --target zene MidiOutQueueProducersTest > .../logs/build-8-reverted.log 2>&1` | BUILD_EXIT=0 |
| final 4b: RED | `./MidiOutQueueProducersTest > .../logs/test-10-reverted-red.log 2>&1` | **TEST_EXIT=1**; `MidiOutQueueProducersTest.cpp(80) 'count == 2' returned FALSE (a producer's accepted event was overwritten and never reached the consumer)` |
| final 4b: restore | `git apply .../logs/fix2.patch` | APPLY_EXIT=0 |
| final 4b: rebuild | `cmake --build build -j4 --target zene MidiOutQueueProducersTest MidiOutQueueTest > .../logs/build-9-restored.log 2>&1` | BUILD_EXIT=0 |
| final 4b: GREEN | `./MidiOutQueueProducersTest > .../logs/test-11-restored-green.log 2>&1` | **TEST_EXIT=0**, 3 passed |
| family rebuild (final tree) | `cmake --build build -j4 --target zene MidiOutQueueProducersTest MidiOutQueueTest MidiAlsaSeqShutdownTest ... ControlMidiReconnectSharedTest > .../logs/build-10-family.log 2>&1` | BUILD_EXIT=0 |
| family run (final tree) | `ctest -R "MidiOutQueue\|..." --output-on-failure > .../logs/test-12-family-final.log 2>&1` | TEST_EXIT=8: **26/27 pass** (including `MidiOutQueueProducersTest` #166); only `McuSurfaceFeedbackTest` (pre-existing); `ControlMidiReconnect` skips itself |
| gates, round 2 | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check-2 python3 .../feature_check.py <worktree> > .../logs/gates-2.log 2>&1` | **GATES_EXIT=0**, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| submit check, before the report | `python3 .../submit_check.py <worktree> new-p14-167-port > .../logs/submit-1.log 2>&1` | SUBMIT_EXIT=1: only the two report items failed (`report ... missing`, `Self-check`); every mechanical item PASS |

## Files changed

- `include/MidiOutQueue.h` - multi-producer ring (per-slot sequence, compare-exchange claim) plus the
  test-only push hook; class and method comments updated.
- `include/MidiAlsaSeq.h`, `src/core/midi/MidiAlsaSeq.cpp`, `include/MidiClient.h` - comments that called
  this queue single-producer now say what it is and who produces into it. No behaviour change.
- `tests/src/core/MidiOutQueueProducersTest.cpp` (new) - the regression; registered in
  `tests/CMakeLists.txt`, `tests/all-sources.txt` and `tests/fork-sources.txt`.
- `tests/src/core/MidiOutQueueTest.cpp` - the first copy of the regression (commit `11347b71e8`) is removed;
  the file is back to its previous content because it is at the file-length gate's 500 code lines.

## Other findings (not fixed here)

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails on this tree
  (`recorder.track(route).isArmed()` false, `tests/src/core/McuSurfaceFeedbackTest.cpp:135`) **with the
  product patch reverted as well** (`.../logs/test-6b-mcu-reverted.log`, TEST_EXIT=1), so it predates this
  change.
- `ControlMidiReconnect` skips itself (its own code), and `ControlMidiReconnectSharedTest` reported "Not
  Run" until its target was built (test-4-family.log vs test-12-family-final.log) - a build-order artefact
  of my first family invocation, not a failure.
- The 100000-event `MidiOutQueueTest::ProducerConsumer_PreservesOrder` flake recorded by
  `cluster-new-p12-118.md` did not reproduce: it passed in every run here (test-2, test-7, test-12).

## Self-check

- **Fails with the product change reverted, passes with it.** Final pair, same test binary, same machine:
  revert `git apply -R .../logs/fix2.patch` (REVERT_EXIT=0) -> `cmake --build ... > build-8-reverted.log`
  (BUILD_EXIT=0) -> `./MidiOutQueueProducersTest > test-10-reverted-red.log` **TEST_EXIT=1** with
  `MidiOutQueueProducersTest.cpp(80) 'count == 2' returned FALSE (a producer's accepted event was
  overwritten and never reached the consumer)`; restore `git apply .../logs/fix2.patch` (APPLY_EXIT=0) ->
  rebuild (`build-9-restored.log`, BUILD_EXIT=0) -> `./MidiOutQueueProducersTest >
  test-11-restored-green.log` **TEST_EXIT=0**. The same pair with the regression inside
  `MidiOutQueueTest.cpp` is `test-6-reverted-red.log` (TEST_EXIT=1) and `test-7-restored-green.log`
  (TEST_EXIT=0), and at ctest level `test-1-red.log` (TEST_EXIT=8) / `test-2-green.log` (TEST_EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
  `MidiOutQueue::setPushHookForTesting` (`include/MidiOutQueue.h:73-81`, `#ifdef LMMS_TESTING`): `push()`
  calls the hook after it has read the producer position and before it claims it. The test's hook holds the
  first producer there (`QSemaphore entered` released on entry, `QSemaphore release` let go by the test once
  it has run the second producer's push), then asserts the two events (key+velocity) and the count. Nothing
  sleeps and no assertion is a duration; `tryAcquire(1, 10000)` only bounds the failure case (a hang becomes
  a `QVERIFY`).
- **The fix is at the cause and complete.** Every caller and sibling was checked: `m_outQueue`'s two
  producers (`src/tracks/InstrumentTrackNotes.cpp:252/260` -> `MidiPort.cpp:222` -> `MidiAlsaSeq.cpp:375`;
  `MidiPort.cpp:549/558/565/569/571`), the single consumer (`MidiAlsaSeq::run()`'s drain and
  `drainOutQueue()`), `MidiAlsaSeq::drainOutputForTesting` and both overflow accessors; the same class's
  other user, `m_nonAudioQueue`, has one producer (`MidiClient`'s off-audio mutex) and is unchanged in
  behaviour. `MidiOutQueue`'s only product users are those two members (`include/MidiAlsaSeq.h:225/227`) -
  no other client uses it (`MpscQueue` serves MidiAlsaRaw/MidiJack and is already multi-producer). The
  class is header-only, so declaration and definition are the same file, and every target that includes it
  was rebuilt (`zene` plus the 24 test targets in `build-10-family.log`).
- **No collateral damage.** No project, model, save format or control command is touched; the queue is
  per-client runtime state. The limits are unchanged (Capacity 1024, note-off reserve 1024, same refusal
  rule and the same overflow counter), and the tests that pin them all pass
  (`FullQueue_CountsOverflowWithoutDroppingSilently`, `FullQueue_StillTakesTheNoteOffOfASoundingNote`,
  `NoteOffRoom_IsBoundedAndReservedForNoteOffs`, `FirstPushAfterAnAcknowledgedDrainRequestsOneWake`,
  `FullQueue_RequestsNoWake`, `AudioEnqueue_IsAllocationFreeAndLockFree` - see test-12-family-final.log).
  The one observable difference is the intended MPSC semantics: `pop()` may report "nothing yet" while a
  producer is mid-push at the head, and delivers that event on the next drain (the wake is already written
  by the same push); no event is lost or reordered.
- **Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The evidence that the
  finding is real is in "The defect (file:line)": the read-modify-write producer
  (`include/MidiOutQueue.h:63-77` at `11347b71e8`) and the two threads that reach it
  (`InstrumentTrackNotes.cpp:252/260` and `MidiPort::sendOutputPatch`, `MidiPort.cpp:558-571`).

FIXED

# new-p14-167-port: the "SPSC" MIDI output queue had two producers

Verdict: **REAL**, fixed at the cause, and round 3 repairs what round 2 got wrong. `MidiOutQueue` is the
realtime ALSA-sequencer output queue (`include/MidiOutQueue.h`, used only by `MidiAlsaSeq`), and it was
implemented as single-producer while two threads push into it. Its `push()` read the producer position,
wrote the slot and then wrote the position back, so two producers could load the same position: one of the
two accepted events was overwritten (lost) and the consumer could copy a slot still being written (corrupt).

Round 2 made the queue multi-producer but left a second defect, which the review found and this round fixes:
a producer whose claim position another producer took, and whose event the consumer had already delivered,
measured the distance from that stale position. `m_read` is then PAST `position`, the unsigned difference
wraps, and the producer counted an overflow and dropped its event while the queue was empty. The guard is
now in `push()` (`include/MidiOutQueue.h:96-105`): when `read > position`, adopt the current claim position
and retry; when `read <= position` the distance test is exact and a refusal is a real full queue.

## The stale-claim refusal (review round 3)

- Round 2's `push()` loaded the claim position once (`include/MidiOutQueue.h:91`), then, every iteration,
  loaded the head (`:95`) and tested `position - read >= limit` (`:106` before this round's guard). With the
  head past a stale position, `position - read` wraps: `0 - 1` is `2^64 - 1`, which is `>= limit` for both
  1024 and 2048, so the event was refused and `m_overflow` was incremented - an event dropped although the
  consumer had drained the queue. A refused note-off is the worst case (Q3244: the receiver keeps the note
  held).
- The fix is the reviewer's diagnostic: `if (read > position) { position = m_write.load(...); continue; }`
  (`include/MidiOutQueue.h:96-105`), two relaxed loads and one compare on the producer path, no counter, no
  wait. After the re-read the head is never past the position (the consumer cannot pass the claim
  position), so the distance test at `:106` is exact and `difference < 0` is unreachable.
- Deterministic regression: `MidiOutQueueProducersTest::aStaleClaimPositionIsRetriedNotRefused`
  (`tests/src/core/MidiOutQueueProducersTest.cpp:100-127`). It holds the first producer at the existing
  push hook after it read its position, pushes a second event from the test thread, pops it (so the head
  advances past the held position), releases the held producer, and then requires the held push to be
  accepted (`:122`), `overflowCount()` to stay 0 (`:124`) and its event to be delivered intact (`:125-126`).
  `twoProducersKeepEveryAcceptedEvent` is kept unchanged.

## The original finding (round 2), still the same defect

- The pre-fix producer, in this branch's tree at `11347b71e8` (`include/MidiOutQueue.h:63-77`):
  `const auto write = m_write.load(std::memory_order_relaxed);` ... `m_slots[write & (Slots - 1)] =
  Command{...};` ... `m_write.store(write + 1, std::memory_order_release);` - load, slot write, store back,
  a read-modify-write only one thread may perform.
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
- Not covered by Q050-277: that fix routed `MidiClient::sendFromNonAudioThread` (the MIDI clock's capture
  sender) into a second queue, but the patch path enters through `processOutEvent`, not
  `sendFromNonAudioThread` (`src/core/midi/MidiPort.cpp:222`). The sibling was recorded, unfixed, by the
  earlier report: `docs/qwen-fixes-2026-10/cluster-new-p12-118.md:128-131`.

## The fix as it now stands (`7bc59401b2` plus this round's guard)

- `push()` claims the position with one compare-exchange (`include/MidiOutQueue.h:119`) and fills the slot
  only after it owns it, publishing it with a release store on the slot's own sequence (`:123`). A slot is
  written by exactly the producer that owns its position.
- `pop()` (`:161`) copies the value only after an acquire load shows the slot published, and frees it with
  `read + Slots` (`:169`) before publishing the head the producers read. A producer still writing the head
  slot makes `pop()` report "nothing yet" for that one call - never a half-written command - and the wake
  the push requests brings the consumer back.
- Unchanged on purpose: `Capacity` (1024), `NoteOffReserve`/`Slots` (2048, power of two), the note-off rule
  (`limit`), the wake protocol (`pushAndRequestWake`/`acknowledgeWake`), `overflowCount()`, `dueNs`, the
  `Command` type and every public signature. The shape is the one this repo already uses for
  multi-producer queues (`include/MpscQueue.h`, `plugins/Vst3Effect/Vst3MidiQueue.h`).
- Comments that called the audio queue single-producer were corrected in round 2
  (`include/MidiAlsaSeq.h:223-225`, `src/core/midi/MidiAlsaSeq.cpp:370-372` and `:393-395`,
  `include/MidiClient.h:205-207`). The separate off-audio queue (`m_nonAudioQueue`, Q050-277) stays: it
  keeps its own room and its own refusal count, and moving it onto `m_outQueue` would change a tested
  contract outside this finding.
- Test seam: `MidiOutQueue::setPushHookForTesting` (`include/MidiOutQueue.h:73-81`, `#ifdef LMMS_TESTING`)
  holds the first producer between the position read and the claim. The product never sets it, and in a
  product build `runPushHookForTesting()` is empty.

## Test matrix

| Case | Test |
| --- | --- |
| the finding: two producers, one claim window | `MidiOutQueueProducersTest::twoProducersKeepEveryAcceptedEvent` |
| round 3: claim position overtaken, head past it | `MidiOutQueueProducersTest::aStaleClaimPositionIsRetriedNotRefused` |
| normal path, order, 100000 events | `MidiOutQueueTest::ProducerConsumer_PreservesOrder` |
| wake protocol, one wake per drain | `FirstPushAfterAnAcknowledgedDrainRequestsOneWake`, `FullQueue_RequestsNoWake` |
| failure / refusal, counted not silent | `FullQueue_CountsOverflowWithoutDroppingSilently` |
| exhaustion and the note-off reserve | `FullQueue_StillTakesTheNoteOffOfASoundingNote`, `NoteOffRoom_IsBoundedAndReservedForNoteOffs` |
| reconfiguration | none in this unit (a queue has no configuration); the client wiring is covered by `offAudioOutputNeverSharesTheAudioThreadsQueue` and `MidiAlsaSeqShutdownTest` |
| audio-thread rules | `AudioEnqueue_IsAllocationFreeAndLockFree` (allocation probe); the producer path adds one atomic load and one compare-exchange, and this round adds two loads and one compare - no allocation, lock, wait, syscall or log |
| platforms | header-only C++20 with `static_assert(std::atomic<std::uint64_t>::is_always_lock_free)`; no new OS API, no Qt-6-only call. Built and run on this Linux/ALSA box; the Qt5/MSVC CI compiles the same header |

## Commands and results (all from this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-167-port.r3/logs`.

| Step | Command | Result |
| --- | --- | --- |
| RED (new slot, no guard) | `cmake --build build -j4 --target MidiOutQueueProducersTest > .../logs/build-1-red.log 2>&1`; then `./MidiOutQueueProducersTest > .../logs/test-1-red.log 2>&1` from `build/tests` | BUILD_EXIT=0; **TEST_EXIT=1**; `FAIL!: aStaleClaimPositionIsRetriedNotRefused() 'heldAccepted' returned FALSE. (the held push was refused although the queue had room: its claim position was stale)`; `Totals: 3 passed, 1 failed` |
| GREEN (guard in) | `cmake --build build -j4 --target MidiOutQueueProducersTest > .../logs/build-2-green.log 2>&1`; then `./MidiOutQueueProducersTest > .../logs/test-2-green.log 2>&1` | BUILD_EXIT=0; **TEST_EXIT=0**; `Totals: 4 passed, 0 failed` |
| 4b: product diff | `git diff -- include/MidiOutQueue.h > .../logs/fix.patch` | DIFF_EXIT=0 (21 lines, only this round's guard) |
| 4b: revert | `git apply -R .../logs/fix.patch` | REVERT_EXIT=0 |
| 4b: rebuild reverted | `cmake --build build -j4 --target MidiOutQueueProducersTest > .../logs/build-3-reverted.log 2>&1` | BUILD_EXIT=0 |
| 4b: RED | `./MidiOutQueueProducersTest > .../logs/test-3-reverted-red.log 2>&1` | **TEST_EXIT=1**; `FAIL!: aStaleClaimPositionIsRetriedNotRefused() 'heldAccepted' returned FALSE. (...)` at `MidiOutQueueProducersTest.cpp(122)`; `twoProducersKeepEveryAcceptedEvent` still passes; `Totals: 3 passed, 1 failed` |
| 4b: restore | `git apply .../logs/fix.patch` | APPLY_EXIT=0 |
| 4b: rebuild restored | `cmake --build build -j4 --target zene MidiOutQueueProducersTest MidiOutQueueTest MidiAlsaSeqShutdownTest MidiOutTimingTest > .../logs/build-4-family.log 2>&1` | BUILD_EXIT=0 |
| 4b: GREEN | `./MidiOutQueueProducersTest > .../logs/test-5-green.log 2>&1` | **TEST_EXIT=0**; `Totals: 4 passed, 0 failed`; both slots listed PASS |
| family run | `ctest -R "MidiOutQueue\|MidiAlsaSeq\|MidiOutTiming\|MidiAlsaRaw\|MidiClock\|MidiJack\|MidiOss\|MidiSndio\|MidiReconnect\|RecordingPass\|RetroMidiCapture\|MpscQueue\|ControllerScript\|ExternalMidiDevice\|ExternalDeviceCard\|CaptureMidiMenu\|McuSurface" --output-on-failure > .../logs/test-6-family.log 2>&1` | TEST_EXIT=8; **96% tests passed, 1 failed out of 27**; `MidiOutQueueProducersTest` (#166) passes; only `324 - McuSurfaceFeedbackTest` fails (pre-existing, see Other findings); `ControlMidiReconnect` skips itself |
| gates | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 .../feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | **GATES_EXIT=0**, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Round 2's logs (the original finding's red/green, the file-length split and the submit runs) are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-167-port.r2/logs`: `test-10-reverted-red.log`
(TEST_EXIT=1, `count == 2` FALSE) and `test-11-restored-green.log` (TEST_EXIT=0) are the two-producer
regression's proof, and `gates-2.log`/`submit-3-final.log` are the round-2 gate table and submit check.

## Files changed

- `include/MidiOutQueue.h` - multi-producer ring (per-slot sequence, compare-exchange claim, the
  stale-claim retry of this round) plus the test-only push hook; class and method comments updated.
- `include/MidiAlsaSeq.h`, `src/core/midi/MidiAlsaSeq.cpp`, `include/MidiClient.h` - comments that called
  this queue single-producer now say what it is and who produces into it. No behaviour change.
- `tests/src/core/MidiOutQueueProducersTest.cpp` - both regressions (the original overwrite and this
  round's stale claim); registered in `tests/CMakeLists.txt`, `tests/all-sources.txt` and
  `tests/fork-sources.txt`.
- `tests/src/core/MidiOutQueueTest.cpp` - the first copy of the regression (commit `11347b71e8`) was moved
  out in round 2 because the file is at the file-length gate's 500 code lines; the file is back to its
  previous content.

## Other findings (not fixed here)

- `McuSurfaceFeedbackTest::recArmsTheTracksRecordRoute` fails on this tree
  (`recorder.track(route).isArmed()` false, `tests/src/core/McuSurfaceFeedbackTest.cpp:135`). Round 2 ran
  it **with the product patch reverted** and it failed identically
  (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-167-port.r2/logs/test-6b-mcu-reverted.log`,
  TEST_EXIT=1), so it predates this change; it is not touched here.
- `ControlMidiReconnect` skips itself (its own code), so the family run reports it as Skipped.
- The review noted that "the specified round-one review file was unavailable". There is no review file for
  this cluster in the worktree (`docs/qwen-fixes-2026-10/` has the reports, not the reviews), so round 1's
  points could not be re-read; this round answers the round-3 note at the top of the brief.
- The untracked `Testing/` directory under the build tree was left unchanged (the build tree is not part of
  any commit).

## Self-check

- **The regression fails with the product change reverted and passes with it.** Round 3, only the guard
  hunk reversed (`git diff -- include/MidiOutQueue.h > fix.patch`, DIFF_EXIT=0; `git apply -R`, REVERT_EXIT=0):
  `build-3-reverted.log` BUILD_EXIT=0 -> `test-3-reverted-red.log` **TEST_EXIT=1** with
  `'heldAccepted' returned FALSE. (the held push was refused although the queue had room: its claim
  position was stale)` at `MidiOutQueueProducersTest.cpp(122)`; restore `git apply fix.patch` (APPLY_EXIT=0)
  -> `build-4-family.log` BUILD_EXIT=0 -> `test-5-green.log` **TEST_EXIT=0**, 4 passed. The original
  two-producer slot's pair is round 2's `test-10-reverted-red.log` (TEST_EXIT=1) /
  `test-11-restored-green.log` (TEST_EXIT=0).
- **The tests are deterministic: no wall-clock timing, sleeps or races.** Both use the seam
  `MidiOutQueue::setPushHookForTesting` (`include/MidiOutQueue.h:73-81`, `#ifdef LMMS_TESTING`): `push()`
  calls the hook after it has read the producer position and before it claims it. The hook holds only the
  first caller (`QSemaphore entered` on entry, `QSemaphore release` let go by the test), so the second push
  and the pop happen in a defined order. Nothing sleeps and no assertion is a duration; `tryAcquire(1,
  10000)` only bounds the failure case (a hang becomes a `QVERIFY`).
- **The fix is at the cause and complete.** The stale-claim case is fixed where the distance is computed
  (`include/MidiOutQueue.h:96-105`), for both limits (ordinary `Capacity` and the note-off reserve), and it
  cannot mask a real full queue: after the guard `read <= position`, so `position - read` is exact and a
  refusal there means at least `limit` events really are pending. Every caller and sibling was checked:
  `m_outQueue`'s two producers (`src/tracks/InstrumentTrackNotes.cpp:252/260` -> `MidiPort.cpp:222` ->
  `MidiAlsaSeq.cpp:375`; `MidiPort.cpp:549/558/565/569/571`), the single consumer (`MidiAlsaSeq::run()`'s
  drain and `drainOutQueue()`), `MidiAlsaSeq::drainOutputForTesting` and both overflow accessors; the same
  class's other user, `m_nonAudioQueue`, has one producer (`MidiClient`'s off-audio mutex) and is unchanged.
  `MidiOutQueue`'s only product users are those two members (`include/MidiAlsaSeq.h:225/227`);
  `MpscQueue` (MidiAlsaRaw/MidiJack) and `Vst3MidiQueue` are already multi-producer and untouched. The
  class is header-only, and every target that includes it was rebuilt (`zene`, `MidiOutQueueProducersTest`,
  `MidiOutQueueTest`, `MidiAlsaSeqShutdownTest`, `MidiOutTimingTest` - `build-4-family.log`).
- **No collateral damage.** No project, model, save format or control command is touched; the queue is
  per-client runtime state. The limits are unchanged (Capacity 1024, note-off reserve 1024, same refusal
  rule and the same overflow counter) and the tests that pin them all pass in `test-6-family.log`
  (`FullQueue_CountsOverflowWithoutDroppingSilently`, `FullQueue_StillTakesTheNoteOffOfASoundingNote`,
  `NoteOffRoom_IsBoundedAndReservedForNoteOffs`, `FirstPushAfterAnAcknowledgedDrainRequestsOneWake`,
  `FullQueue_RequestsNoWake`, `AudioEnqueue_IsAllocationFreeAndLockFree`). Old projects are unaffected: no
  serialisation path reaches this class. The one observable difference is the intended MPSC semantics:
  `pop()` may report "nothing yet" while a producer is mid-push at the head and delivers that event on the
  next drain (the wake is already written by the same push); no event is lost or reordered.
- **The verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The evidence that the
  finding is real is in "The original finding (round 2), still the same defect": the read-modify-write
  producer (`include/MidiOutQueue.h:63-77` at `11347b71e8`) and the two threads that reach it.
- **Unverified:** local ThreadSanitizer does not run on this box, so the memory ordering (release/acquire on
  the per-slot sequence, the head, and the claim compare-exchange) is reasoned, not TSan-measured.

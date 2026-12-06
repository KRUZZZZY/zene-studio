FIXED

## Cluster new-p16-188 - a snapshot can wait forever after racing an in-flight MIDI event

Verdict: **REAL**, fixed at the cause in `include/RetroMidiRing.h`. Round 1 was sent back for one
remaining window: a push that read the old pending flag could finish **after** the request was
published but **before** `beginSnapshot()` sampled the in-flight flag, so no epoch was acknowledged
and no in-flight push was recorded. That window is closed in round 2 by sampling the producer's
progress *before* publishing the request, and it has its own regression test (exit 8 without the
fix, exit 0 with it).

### The round-2 review point, confirmed in the round-1 code

- Round-1 `beginSnapshot()` published the request and then sampled the producer:
  `m_snapshotPending.store(true, ...)` at `include/RetroMidiRing.h:193`, then
  `m_pushInFlightAtRequest.store(m_pushInFlight.load(...))` at `:194-195` (numbers of the round-1
  tree, `413b799563`; the reviewer cited the same statements as `:148`, `:171`, `:193`, `:210`).
- `push()` read `m_snapshotPending` once (`:149`) and a push that read it before the publish never
  stored `m_writerAck`. If that push finished between `:193` and `:195`, the sample read the flag
  clear and `writerIdle()` (`:210-211`: `pushInFlightAtRequest && !pushInFlight`) stayed false until
  an event that may never arrive.
- The sample cannot be fixed by moving it later: a push can always finish in any gap between the
  publish and a post-publish sample. The request must instead record something a *completed* push
  cannot leave unchanged.

### The round-2 fix (`include/RetroMidiRing.h`)

1. `beginSnapshot()` (`:185-206`): samples the writer's progress (`m_sequence`, which every push that
   writes moves) **before** publishing the request (`:195-196`), then publishes it seq_cst
   (`:202`). A push that read the old flag may finish before or after anything post-publish looks at
   the writer, but it cannot leave `m_sequence` where the sample found it.
2. `writerIdle()` (`:211-224`): true when the producer acknowledged this epoch (`:215`); while a
   push is writing, false (`:216`); otherwise true once the progress has moved since the sample
   (`:222-223`). A ring with no write since the sample still waits for the acknowledgement, as
   before.
3. `push()` is unchanged from round 1 (`:141-178`): the in-flight marker is published seq_cst before
   the request load and cleared on both exits (`:148`, `:154`, `:171`). The seq_cst pairs still
   guarantee that a push which is writing is never invisible to a `writerIdle()` that answers "no
   push in flight".
4. State: `m_pushInFlightAtRequest` (a boolean sample of a moment that can be missed) is replaced by
   `m_sequenceAtRequest` (`:386`); the producer-owned in-flight flag keeps its own cache line
   (`:390`). No new producer atomic and no new producer cost: `m_sequence` was already published by
   every writing push.

Why this closes the window: the sample happens before the publish, so any push that can still be
under way when the request is published has either not moved `m_sequence` yet (it is writing, and
`m_pushInFlight` makes `writerIdle()` false until it is over) or has moved it (it is over, and
`writerIdle()` is true). There is no ordering in which a push that read the old flag finishes and
leaves both the in-flight flag clear and the progress equal to the sample.

### Regression test (the exact ordering the review named)

`tests/src/core/RetroMidiRingTest.cpp:349-402` - `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished`:

- a producer thread is paused by the `LMMS_TESTING` pre-write seam with the push already past its
  snapshot check (`paused` flag), so it will write without acknowledging;
- the test then calls `beginSnapshot()`; the post-publication seam
  (`include/RetroMidiRing.h:283-294`, called at `:203-205`) releases the push and waits (bounded,
  no clock) for `push()` to return, so the push finishes **inside** the publication window - the
  ordering that lost the acknowledgement;
- the push is joined before any assertion, then `QVERIFY(ring.writerIdle())` (`:394`), the retained
  window is copied (5 events, the raced one last) and no copy is refused.

On the round-1 handshake this fails at `:394`; on the round-2 handshake it passes. Both handshakes
in the test are flag handshakes with a bounded yield loop (`waitForFlag`, `:72-80`): no sleep, no
wall-clock decision, and the flags are set before the assertion, never raced.

### Test matrix

| path | case | test | result |
|---|---|---|---|
| normal | push/copy/order/wrap/capacity | existing `Full_..., WrapArou..., CopyOut_IsClamped...` | pass (`test-5-family.log`) |
| normal | request, drop + ack, copy | existing `Snapshot_PausesTheProducerAndCountsWhatItDropped` | pass |
| normal | request with a continuously running producer | existing `Snapshot_ThenCopyIsTakenWithoutRefusalWhileTheProducerRuns` | pass |
| failure (finding, round 1) | request inside a push, then quiet | `SnapshotRacedByAnInFlightPush_ReportsTheWriterIdleWithoutALaterEvent` (`:255-294`) | pass |
| failure (review, round 2) | push finishes **after** publication, before the request returns | **new** `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished` (`:349-402`) | fails before the fix (`:394`), passes after |
| failure (state) | the progress sample must not leak into the next request | `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest` (`:299-327`) | pass |
| exhaustion | copy retry budget, overwrite accounting, allocation probe | existing `ConcurrentSnapshot_...`, `ProducerPath_DoesNotAllocate`, `SnapshotPath_DoesNotAllocate` | pass |
| reconfiguration | repeated begin/end, snapshot while running | existing `ConcurrentSnapshot_...`, `SnapshotPath_DoesNotAllocate` | pass |
| MIDI-thread constraints | lock-free producer atomics, no allocation | `theProducerCountersAreLockFree`, `ProducerPath_DoesNotAllocate`, rt-safety sweep | pass |
| platform build | MSVC/Qt 5: no Qt types, no Qt-6-only API, C++20 only | header compiles; no new dependency | built (`build-1.log`, `build-5-family.log`) |

### Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-188.r2/logs`)

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target RetroMidiRingTest -j4` (seam + new test, round-1 handshake) | 0 | `build-1.log` |
| 2 | `ctest -R "RetroMidiRingTest" --output-on-failure` | **8** - `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished` fails at `:394` | `test-1.log` |
| 3 | `cmake --build build --target RetroMidiRingTest -j4` (round-2 fix) | 0 | `build-2.log` |
| 4 | `ctest -R "RetroMidiRingTest" --output-on-failure` | 0 | `test-2.log` |
| 5 | `git diff -- include/RetroMidiRing.h > .../fix.patch` then `sha256sum .../fix.patch` | 0; `33dd61cf0a83c3e5f654eced1e960487d1fd7a24614514a3365ac8d2dda13e80` | `fix.patch` |
| 6 | `git apply -R .../fix.patch` | 0 | - |
| 7 | `cmake --build build --target RetroMidiRingTest -j4` (fix reverted) | 0 | `build-3-red.log` |
| 8 | `ctest -R "RetroMidiRingTest" --output-on-failure` (fix reverted) | **8** - `'ring.writerIdle()' returned FALSE` at `:394` | `test-3-red.log` |
| 9 | `git apply .../fix.patch` | 0 | - |
| 10 | `cmake --build build --target RetroMidiRingTest -j4` (restored) | 0 | `build-4-green.log` |
| 11 | `ctest -R "RetroMidiRingTest" --output-on-failure` (restored) | 0 | `test-4-green.log` |
| 12 | `cmake --build build --target zene MidiRetroCaptureTest RetroMidiCaptureCommandsTest RetroAudioCaptureTest MidiClockTest MidiAlsaRawShutdownTest RecordingPassTest -j4` | 0 | `build-5-family.log` |
| 13 | `ctest -R "RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroAudioCaptureTest\|MidiClockTest\|MidiAlsaRawShutdownTest\|RecordingPassTest" --output-on-failure` | 0 (7/7 passed) | `test-5-family.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8 rows) | `gates.log` |
| 15 | `python3 tests/rt-safety-sweep.py` | 0 (`PASS`) | `gate-rtsafety.log` |

The sha256 in row 5 is the one `sha256sum` printed for `fix.patch` in this run; it is repeated in the
proof manifest.

### Gates (`feature_check.py`, exit 0)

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

`include/RetroMidiRing.h` was already registered in `tests/fork-sources.txt:1409` and
`tests/upstream-modifications.txt:99`; no file was added, so no registration list changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R fix.patch` exit 0, rebuild exit 0 (`build-3-red.log`), `ctest` **exit 8**
  with `'ring.writerIdle()' returned FALSE` at `RetroMidiRingTest.cpp:394` (`test-3-red.log`).
  Restored: `git apply fix.patch` exit 0, rebuild exit 0 (`build-4-green.log`), `ctest` **exit 0**
  (`test-4-green.log`). Before the fix existed at all, the same test failed on the round-1 tree
  (`test-1.log`, exit 8), so it is the new test that fails, not a stale assertion.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses two flag handshakes
  (`waitForFlag`, `RetroMidiRingTest.cpp:72-80`): the pre-write seam pauses the producer, the
  post-publication seam releases it and waits for `push()` to return, and the producer is joined
  before any assertion. The bounded yield loops only bound a hang; the outcome does not depend on
  time. The seam is `LMMS_TESTING`-only (`include/RetroMidiRing.h:283-294`, runner at `:350-359`).
- **The fix is at the cause and complete: every caller and sibling checked.**
  - `src/` has no caller of `beginSnapshot()`, `writerIdle()` or `endSnapshot()` (fff grep over
    `src/ include/`); the consumer API is exercised by `tests/src/core/RetroMidiRingTest.cpp` and
    `tests/src/core/MidiRetroCaptureTest.cpp:242-253`. Both pass (`test-5-family.log`).
  - The reviewer's window is the reason the sample moved before the publish: the in-flight sample in
    round 1 was removed, not reordered, so there is no post-publish gap left to lose a push. The
    in-flight flag still covers "a push is writing right now" (`writerIdle()` `:216`).
  - Sibling: `include/RetroAudioRing.h:149-161` carries the same handshake and the same exposure,
    with the live consumer `src/core/RetroAudioCapture.cpp:201-208`. It is not changed here: out of
    this finding's file and scope, it needs its own deterministic seam, and its consumer's
    no-acknowledgement timeout path is asserted by `RetroAudioCaptureTest.cpp:566-573`. Listed under
    Other findings; that test still passes unchanged (`test-5-family.log`).
  - `docs/MIDI-RETRO-CAPTURE.md` section 3.5 is updated to the shipped handshake so the design
    record and the code agree.
- **No collateral damage.** The ring holds runtime capture state only (`include/RetroMidiCapture.h:44-52`);
  no save/load path, command, undo transaction or validation was touched. Behaviour outside the
  raced request is unchanged: a push that sees the request still drops and acknowledges; a request
  published with no write since its sample still waits for the acknowledgement (existing test and
  `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest`); a push that races a request still keeps its
  event (`:397-398`). `RetroAudioCaptureTest`, `MidiRetroCaptureTest`, `RetroMidiCaptureCommandsTest`,
  `MidiClockTest`, `MidiAlsaRawShutdownTest` and `RecordingPassTest` all pass (`test-5-family.log`).
- **Realtime.** `RetroMidiRing::push` is the MIDI-thread writer declared at
  `tests/rt-safety-scope.txt:114`. No producer code changed in round 2 (the progress counter is the
  existing publication sequence); the rt-safety sweep reports `PASS` (`gate-rtsafety.log`), the
  allocation probe test passes, and the lock-free static_assert still gates the build. Nothing new
  runs on the audio thread.
- **Undo and commands.** No control command, transaction or undo step was added or changed; the
  job's diff from the branch base touches the ring header, its test file and docs only.
- **ALREADY-FIXED / FALSE-POSITIVE evidence (ASK, not applicable).** The verdict is FIXED: the
  round-1 defect is shown by the code as found and by the failing test (`test-1.log`), and the
  round-2 window by the same test failing with the round-2 fix reverted (`test-3-red.log`).

## Other findings

- `include/RetroAudioRing.h:149-161` (`beginSnapshot()`, `writerIdle()`) and its `push()`
  (`:109-144`) carry the same handshake with the same exposure, and this ring has a live production
  consumer (`src/core/RetroAudioCapture.cpp:201-208`: a period that read `snapshotInFlight()` as
  false just before `beginSnapshot()`, followed by a stopped engine, spends the whole
  `QuiesceTimeoutMs` in the quiesce spin and can return `quiesced == false`). It deserves its own
  cluster with its own seam; deliberately not changed here.
- Round 1's `m_pushInFlightAtRequest` design is superseded by `m_sequenceAtRequest`; there is no
  leftover reference to the old member (`grep` over the tree finds none outside this report).
- No other problems were observed in the files this job touched.

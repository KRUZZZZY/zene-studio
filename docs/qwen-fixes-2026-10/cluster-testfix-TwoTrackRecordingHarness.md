FIXED

Cluster: testfix-TwoTrackRecordingHarness (round 3, supersedes rounds 1-2)

## Verdict and decision

FIXED. REAL defect in the test harness, not in the product. The product's
drop-newest ring overflow is specified behaviour (`include/RecordRingBuffer.h:101-117`,
`docs/specs/SPEC-two-track-recording.md` section 3.3/4.4). The harness paced its
stand-in audio thread with `sleep_until(start + k*period)` (absolute deadlines,
`b4834f2dd0^:tests/src/core/TwoTrackRecordingHarness.cpp:328-330`). After any
scheduling stall every missed deadline is already past, so the producer pushed
the stall's worth of audio back to back into the finite 65536-frame ring and
overflowed it, which fails the exact frame checks. It only showed in the loaded
promoting bar.

Round 3 changes the approach after the round-2 review (round 2's virtual
schedule, warm-up latch and `LMMS_TESTING` writer-gate hooks are all removed):

- `tests/src/core/BlockPacer.h` (new, header-only, clock-injected):
  `BlockPacer<Source>::waitForSlot()` sleeps to `next`, then books
  `next = max(next + period, now)`. A stall costs one late block and the
  schedule restarts from the wake-up time. No allocation, no lock.
- `tests/src/core/TwoTrackRecordingHarness.cpp`:
  - `selfTestPacer()` drives the same `BlockPacer` type against a `FakeClockSource`
    with a scripted 2 s stall at block 20 of 188 and asserts at most 1 late block
    and at most 1 back-to-back release afterwards; the old absolute-deadline formula
    runs through the same fake as a negative control and must burst >= 90 blocks.
  - `produceCapture()` is again an independent real-time-rate producer through the
    real `MultiTrackRecorder::processInput` (device-rate ring/writer pressure is
    preserved; it never waits on the writers), now using `BlockPacer` with the real
    `SteadyClockSource`. `TotalFrames` = 96000 is not a multiple of 512 (187.5 blocks).
  - `recorderFailed()` stops the producer as soon as either route reports a write
    error or a ring overflow, so a failed disk write ends the run with the existing
    exact-check failures instead of hanging.
- `include/TrackRecorder.h` and `src/core/audio/TrackRecorder.cpp` are byte-identical
  to their state before round 2 (`git diff b4834f2dd0^ -- include/TrackRecorder.h
  src/core/audio/TrackRecorder.cpp` is empty): the writer-gate hooks are reverted.
- `tests/fork-sources.txt` and `tests/all-sources.txt` register `BlockPacer.h`.
  `tests/upstream-modifications.txt` already lists the harness .cpp.

## Evidence (logs in /home/kruzzzzy/.config/kads/zene/state/runs/testfix-TwoTrackRecordingHarness.r3/logs)

- Green build: `cmake --build build --target TwoTrackRecordingHarness -j4` EXIT=0 (`build-1-green.log`)
- Green test: `cd build/tests && ctest -R '^TwoTrackRecordingHarness$' --output-on-failure` EXIT=0 (`test-1-green.log`)
  Self-test output: `non-bursting pacer : late=1 back-to-back=1`, `absolute deadlines : late=168 back-to-back=167 (negative control)`.
- RED (pacer reversed to `m_next = m_next + m_period;`, `fix.patch` = the fix):
  build EXIT=0 (`build-2-red.log`); same ctest command EXIT=8 (`test-2-red.log`):
  `late=168 back-to-back=167`, `[FAIL] pacer: a 2 s stall leaves at most one late block`,
  `[FAIL] pacer: a 2 s stall releases at most one block back to back`.
  The failure is driven entirely inside the registered test (fake clock, no signal, no sleep).
- GREEN again: `git apply fix.patch` EXIT=0, rebuild EXIT=0 (`build-3-green.log`), ctest EXIT=0 (`test-3-green.log`).
- Write-error path: `cd build; trap "" XFSZ; ulimit -f 16; timeout 60s tests/TwoTrackRecordingHarness`
  EXIT=1, `RESULT: FAIL - 10 check(s) failed` (`writeerr-1.log`); r2 reproduced EXIT=124 (hang) under the same limit
  in the review. The producer exits on `writeErrorCount() > 0`, so the harness terminates with a failure.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, no FAIL (`feature-1.log`).
- Family (built with the reverted TrackRecorder): `cmake --build build --target RecordRingBufferTest RecordingCrashLossTest RecordingRealtimeTest RecordingPassTest -j4` (`build-4-family.log`); `ctest -R '^(RecordRingBufferTest|RecordingCrashLossTest|RecordingRealtimeTest|RecordingPassTest|TwoTrackRecordingHarness)$'` 5/5 Passed (`test-4-family.log`). Exit codes were reported by the delegate; the pass lines were read from the log by me.

## Self-check

- Test fails with the product change reverted and passes with it: the fix lives in
  `BlockPacer.h`; reversed -> ctest EXIT=8, restored -> EXIT=0 (above). The red run builds and fails on
  its behaviour assertions (not on a missing helper).
- Deterministic: the stall is scripted on `FakeClockSource` (virtual time, `sleepUntil` jumps time); no
  wall-clock sleeps, no signals, no thresholds on elapsed time. The real-clock producer only supplies pacing
  and its pass/fail checks are the exact frame/digest ones, never a time bound.
- Fix at the cause and complete: the only absolute-deadline pacing in this harness was this one loop.
  An fff search for `sleep_until` over `tests/src/core/Record*` this session finds no use in the sibling
  recording tests (`RecordingCrashLossTest.cpp:31` only mentions it in a comment about the old version).
  Product code is untouched relative to base.
- No collateral damage: only test files and test-source lists changed; no product behaviour, saved data
  or limits touched. The earlier writer-gate hooks (LMMS_TESTING only) are reverted.
- Realtime: the pacer is allocation-free and the existing allocation probe still reports 0 allocations on
  the producer thread; no control commands added.

## Other findings

None.

Delegation: Haiku built and ran the recording test family (family build and ctest run); I wrote the design, code,
red/green proof and this report myself.

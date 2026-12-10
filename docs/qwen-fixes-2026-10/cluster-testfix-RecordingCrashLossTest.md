FIXED

Cluster: testfix-RecordingCrashLossTest

## Verdict and decision

FIXED (test defect; the product behaviour is correct). The recorder does not lose more
than the stated bound while the disk-writer is healthy — the old test manufactured an
unhealthy writer by pacing its pushes with the wall clock, then asserted the healthy-writer
bound anyway.

Evidence for the decision:

- The stated contract is conditional, by design, in `include/RecordingJournal.h:28-38`:
  a crash loses at most `lossBoundFrames()` "while the disk-writer is healthy", and a
  *stalled* writer is explicitly the excluded case (whatever sat in the ring is lost, up to
  `RingCapacityFrames`). The product honours this: commits (WAV header rewrite + sync +
  journal rewrite, `src/core/audio/TrackRecorder.cpp:265-280`) run only on the
  disk-writer thread, triggered from `writerLoop()` at `src/core/audio/TrackRecorder.cpp:436-440`;
  no correct product change can make the bound hold while that thread is descheduled,
  because the audio thread may not do file I/O. So the finding's "fix the product if the
  product is wrong" branch does not apply.
- The old test paced pushes with `sleep_until` on an accumulated deadline (old
  `tests/src/core/RecordingCrashLossTest.cpp` child loop). After any scheduling stall
  (CPU throttling in the promoting bar freezes the whole process), `sleep_until` returns
  immediately for every missed period, so the child burst-pushes the entire stall's worth
  of audio in microseconds while the writer is still catching up. The measured "loss" is
  then the stall duration, not the recorder's lag — which is why the test failed in a
  loaded bar and passed alone.
- Deterministic reproduction against the *old* binary: SIGSTOP/SIGCONT the crash child
  for 0.8 s mid-recording (a scheduler stall, applied externally, affecting both the
  pushing thread and the writer thread exactly as CPU throttling does):
  - `logs/repro-old-sigstop.log`: captured=48640, journal frames_on_disk=10240,
    file frames=10240, recovered=10240, **lost=38400 > bound 8896**.
  - Formal RED run (step 4b, below): captured=48640, recovered=15360, **lost=33280**,
    assertion `lost<=8896` false, EXIT=1 (`logs/red-reverted-sigstop.log`).
  The loss tracks the stall (0.8 s ≈ 38400 frames), confirming the mechanism.

## The fix (test only, no product change)

`tests/src/core/RecordingCrashLossTest.cpp` rewritten so the crash points are latched on
the recorder's own counters instead of the wall clock; no assertion was loosened, skipped
or retried, and no timeout or tolerance was widened (`waitForFinished(30000)` and the
QTest QTRY defaults are unchanged):

- Crash child protocol (`--crash-child <take> <report> <pre-blocks> <final-blocks>
  <writer-catches-up>`): pre-blocks are pushed in stages of 10 blocks (5120 frames, the
  first block multiple at/over the 4800-frame journal interval). After each stage the child
  waits (`waitForCondition`, yield-spin on atomic counters) until `commitCount` has moved
  *and* `framesRecorded == framesPushed`. Because `RecordRingBuffer` publishes only whole
  512-frame writes (`include/RecordRingBuffer.h:111`), recorded increments are
  512-multiples, so the crossing commit lands exactly at the stage end:
  `journalled == recorded == pushed`, writer idle. The child reports that journalled count
  as `synced`.
- Final blocks are then pushed in one burst and the child SIGKILLs itself — either
  immediately, or (the deterministic form of the old grace sleeps) after latching until
  `framesRecorded == framesPushed`. Whatever the writer does during the burst can only
  raise the recovered count above `synced` (commits are monotonic; a crash mid-commit
  leaves the previous journal/header), so `lost <= finalBlocks*512 <= bound` holds on
  every scheduler. The parent additionally asserts the exact counts
  (`captured == (pre+final)*512`, `synced == pre*512`, `framesOnDisk >= synced`,
  `recovered >= synced`, and `recovered == synced` for the writer-catches-up rows, whose
  final burst is under one journal interval so no commit can fire) — strictly stronger
  than the old lost-only assertions, which are all retained (lost < 1 s, lost <= bound,
  libsndfile holds and can read every recovered frame, pattern check).
- `captureStaysAllocationFreeWhileTheWriterCommits` likewise replaced its
  `sleep_for(10667us)` pacing with the same latched stages: counting is enabled only
  around the pushes themselves, and between stages the test QTRY-latches on
  `framesRecorded >= pushedTarget`, so the writer provably commits between stages.
- Rows keep the old meanings and captured totals where they matter: first block (512),
  a few blocks (3072), just under one interval (4608), just over one interval
  (6144 = 5120 latched + 1024), 0.5 s (24576), 1 s (48640), 2.1 s (101376), plus a
  just-under-the-bound row (8704 of 8896 after the last commit). `theReportStatesTheMeasuredBound`
  is unchanged.

First GREEN run (`logs/test-3-verbose.log`, EXIT=0): every row recovers exactly its
latched commit (e.g. `pre=190 final=17 captured=105984 synced=97280 recovered=97280
lost=8704 bound=8896`), allocation test commits=12, total test time 1.26 s (was 9.77 s).

## Commands run (all output in the run logs folder; exits copied from the logs)

- `cmake --build build --target RecordingCrashLossTest -j4` (baseline) — EXIT=0 (`logs/build-1.log`)
- `ctest -R RecordingCrashLossTest --output-on-failure` from `build/tests` (baseline,
  alone) — EXIT=0, passed in 9.77 s (`logs/test-1-baseline-alone.log`); matches the
  finding: passes alone. 12 parallel instances also all EXIT=0 (`logs/parallel-*.log`,
  max lost 4608) — plain parallelism on this 20-core box does not stall a process long
  enough; the SIGSTOP stall below is the deterministic trigger.
- SIGSTOP/SIGCONT 0.8 s stall of the old crash child — lost=38400 > 8896
  (`logs/repro-old-sigstop.log`)
- `cmake --build build --target RecordingCrashLossTest -j4` (rewritten) — EXIT=0 (`logs/build-2.log`)
- `ctest -R RecordingCrashLossTest --output-on-failure` — EXIT=0 in 1.27 s (`logs/test-2-rewritten.log`)
- `./RecordingCrashLossTest` verbose — EXIT=0, 14 passed (`logs/test-3-verbose.log`)
- 16 parallel instances of the rewritten binary — all EXIT=0, max lost 8704, no FAIL
  (`logs/parallel-new-*.log`)
- `git diff -- tests/src/core/RecordingCrashLossTest.cpp > .../logs/test-fix.patch` — EXIT=0;
  `git apply -R .../logs/test-fix.patch` — EXIT=0
- `cmake --build build --target RecordingCrashLossTest -j4` (reverted/old test) — EXIT=0 (`logs/build-3-reverted.log`)
- RED: SIGSTOP stall script vs reverted binary, asserting lost<=8896 — **EXIT=1**,
  lost=33280 (`logs/red-reverted-sigstop.log`)
- `git apply .../logs/test-fix.patch` — EXIT=0;
  `cmake --build build --target RecordingCrashLossTest -j4` — EXIT=0 (`logs/build-4-restored.log`)
- `ctest -R RecordingCrashLossTest --output-on-failure` — EXIT=0 in 1.30 s (`logs/test-4-green-restored.log`)
- GREEN stall script (same 0.8 s SIGSTOP stall vs restored binary) — EXIT=0,
  captured=48640 synced=46080 recovered=46080 lost=2560 (`logs/green-restored-sigstop.log`)
- `cmake --build build --target RecordingCrashLossTest RecordingRealtimeTest
  RecordingRecoveryMenuTest ControlRecordingRoutesTest RecordingInputPathTest
  RecordingPassTest RecordingLatencyTest TwoTrackRecordingHarness -j4` — EXIT=0 (`logs/build-5-family.log`)
- `ctest -R Recording --output-on-failure` — EXIT=0, 9/9 passed (`logs/test-5-family.log`)
- `python3 .../qwen/feature_check.py <worktree>` — EXIT=0, RESULT: PASS, all 8 gates PASS (`logs/gates-1.log`)

Adaptation note for step 4b: there is no product change to revert (the product is right),
so the patch reversed/restored is the test-fix patch itself, and the RED condition is the
test's own failure mode (writer stall), applied deterministically with SIGSTOP instead of
hoping the bar stalls the process. Without the rewrite the stall makes the bound
assertion fail (EXIT=1, lost 33280–38400); with it the same stall passes (EXIT=0,
lost 2560).

## Self-check

- Tester fails without the fix / passes with it: demonstrated above — reverted (old) test
  binary + deterministic 0.8 s stall → EXIT=1 (lost=33280 > 8896, `logs/red-reverted-sigstop.log`);
  restored (rewritten) binary → `ctest -R RecordingCrashLossTest` EXIT=0
  (`logs/test-4-green-restored.log`) and the identical stall → EXIT=0, lost=2560
  (`logs/green-restored-sigstop.log`). The old test passing alone (EXIT=0,
  `logs/test-1-baseline-alone.log`) is precisely the reported flake.
- Deterministic: no wall-clock timing, sleeps or races remain in the test code (only the
  words in comments). Synchronisation is by latch on the recorder's atomic counters
  (`commitCount`, `framesRecorded`, `framesPushed`, `journalledFrames`) via a yield-spin
  in the child and QTRY_VERIFY in the allocation test — the same seam the product already
  exposes for tests. Outcomes asserted (exact captured/synced/recovered relationships)
  are scheduler-invariant by the monotonic-commit argument in the file header; verified
  empirically under 16-way parallel load (all EXIT=0) and under external SIGSTOP stalls.
- Fix at the cause, complete, siblings consistent: the cause is the test's wall-clock
  pacing, fixed in the test. No product code changed, so every caller/sibling is
  untouched and consistent: `lossBoundFrames`/`recoverableFrames` users
  (`src/core/ControlCommandsRecording.cpp:131`, `src/core/RecordingJournal.cpp:358,371`),
  `journalledFrames` user (`src/core/ControlRecordingSupport.cpp:207`), Recovery menu
  scan path, and `MultiTrackRecorder` wrapping `TrackRecorder` — all verified by the
  family run (`ctest -R Recording`, 9/9 EXIT=0, `logs/test-5-family.log`).
- No collateral damage: zero product, format or data changes; journals/WAVs are written
  and read by the unchanged product code. Bound figures unchanged
  (`theReportStatesTheMeasuredBound` still asserts 4800 and 8896 and passes). No new
  limit or check was added to any product path, so no legitimate caller can be rejected.
- Product-correct (false-positive) evidence: `include/RecordingJournal.h:28-38` states
  the bound holds while the disk-writer is healthy and excludes a stalled writer;
  commits happen only on the writer thread (`src/core/audio/TrackRecorder.cpp:265-280,436-440`),
  so a >0.185 s writer stall necessarily exceeds the bound on the audio side pushing
  realtime audio — intended behaviour, now no longer asserted against by the test.
  Undo/commands/realtime: no product code, no commands, nothing on the audio thread was
  added or changed; the allocation test still proves the audio-side entry point allocates
  nothing while the writer commits (commits=12 in the verbose run).

## Other findings

- None in product code. The pre-existing Windows `QSKIP` for the SIGKILL rows was left
  exactly as it was (not added by this change); the latch child remains POSIX-only
  because it kills itself with SIGKILL.

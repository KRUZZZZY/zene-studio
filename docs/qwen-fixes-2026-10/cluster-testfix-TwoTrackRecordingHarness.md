FIXED

Cluster: testfix-TwoTrackRecordingHarness

## Verdict and decision

FIXED. The defect is in the test harness, not in the product. The product behaves
exactly as designed; the harness paced its stand-in audio thread with the wall
clock in a way that converts any scheduling stall into an instant burst that
overflows the finite ring by design — so the harness failed in the loaded
promoting bar while passing alone, with no code change behind it.

1. **The old pacing was an absolute-deadline `sleep_until`.**
   `tests/src/core/TwoTrackRecordingHarness.cpp` (pre-fix) computed
   `blockEnd = startTime + position / SampleRate` and called
   `std::this_thread::sleep_until(blockEnd)` before each `processInput`. After
   any stall (a loaded promoting bar, a descheduled producer thread) every
   missed deadline is already in the past, so `sleep_until` returns immediately
   and the producer burst-pushes the whole stall's worth of 512-frame blocks
   into the 65536-frame ring (`include/TrackRecorder.h:69`
   `RingCapacityFrames = 1 << 16`) faster than the disk writers drain it.
   `RecordRingBuffer::writeStrided` (`include/RecordRingBuffer.h:101-117`) is
   drop-newest by design: it counts the overflow and never overwrites unread
   data. The harness then asserted the exact frame count, zero overflow and a
   bit-exact digest, so a dropped frame failed ~10 checks at once. No product
   change can make that pacing sound: the ring's capacity is finite and the
   drop-newest policy is the specified realtime behaviour
   (`docs/specs/SPEC-two-track-recording.md` §3.3/§4, invariant 4). This is the
   same defect class already recorded for `RecordingCrashLossTest`'s original
   `sleep_until` pacing (`docs/qwen-fixes-2026-10/cluster-testfix-RecordingCrashLossTest.md:9-16`,
   `tests/src/core/RecordingCrashLossTest.cpp:30-33`), which was fixed there by
   latching the pusher on recording instead of the wall clock. This fix applies
   that established pattern to this harness.

2. **Reproduced deterministically (this session).** Stopping the old binary with
   SIGSTOP for 2.5 s after 0.3 s (the promoting bar's stall, injected rather
   than waited for) made it fail 3/3 trials: `overflow=19200/18176/19200`,
   `RESULT: FAIL - 10 check(s) failed` (`logs/test-3-red-old-stalled-*.log`).
   An earlier 2.5 s-stop/0.8 s variant failed 2/3 (`overflow=7680/768`).
   Alone (no stall) the old binary passed 3/3 and under 12-way concurrency
   passed 12/12 — matching the finding's "passed alone, tolerated in the bar".

3. **The fix (test only, no product change).**
   `tests/src/core/TwoTrackRecordingHarness.cpp`: the producer no longer sleeps
   until a wall-clock deadline. After pushing each 512-frame block it yields
   until **both** routes report `framesRecorded() == framesPushed()` — i.e. the
   disk writers have written everything pushed so far. That latch is the
   deterministic surrogate for the device clock: however long the producer is
   descheduled, it can leave at most one 512-frame block outstanding, so a
   stall can never become a burst into a full ring. The allocation probe still
   runs on the producer thread across the whole capture loop (the yield loop
   allocates nothing; `std::vector` block is sized before counting, as before),
   so the "audio-thread path did not allocate" check still measures exactly
   `processInput`. All other checks are unchanged and still exact: WAV header,
   frame counts, pushed/recorded/overflow/write-error counters, per-sample
   comparison against the synthetic source within half a 24-bit LSB, and the
   FNV-1a digest equality. Nothing was skipped, loosened, widened or retried;
   no timeout or tolerance was touched (there is no wall-clock deadline left
   to widen).

   Anti-vacuity: the latch waits on *recording*, never on a commit. The writers
   commit the take only every journal interval (0.1 s = 4800 frames at 48 kHz,
   `src/core/audio/TrackRecorder.cpp:444-448`, `RecordingJournal.h`), so while
   latched the recorded-but-not-journalled lag is positive at most samples.
   The harness now samples `framesRecorded() - journalledFrames()` per route
   after each latched block and asserts the maximum was `> 0`
   ("writers lagged their journals during the latched capture"). Observed
   value: **5120 frames** in every run (the first 512-frame multiple at or
   over the 4800-frame interval) — in the plain run, in all 3 stalled runs and
   in all 12 concurrent runs. If a future change latched on commits instead,
   every sample would read zero and this check would fail rather than letting
   the exact comparisons assert a tautology. The sampled lag is bounded by
   construction (one journal interval + one writer batch, in writer program
   order), so the `> 0` assertion — not an upper bound — is the non-vacuous
   statement; the exactness assertions below it are what catch writer lag
   growing without bound (they compare every sample).

4. **Why no product change.** Checked every path the finding could implicate:
   `TrackRecorder::processInputInterleaved` (`src/core/audio/TrackRecorder.cpp:368-392`)
   is realtime-safe (one ring store + one relaxed add, no allocation) and drops
   newest on overflow via `RecordRingBuffer::writeStrided`
   (`include/RecordRingBuffer.h:114` counts `frames - toWrite`). The writers
   (`writerLoop`, `TrackRecorder.cpp:397-452`) drain in 4096-frame batches with
   a 2 ms idle sleep — ample for a 512-frame/period producer, and measured
   draining the full 96000 frames in ~0.5 s under the latch. `MultiTrackRecorder`
   (`src/core/audio/MultiTrackRecorder.cpp:111-127`) only forwards; the
   `recordertaps::audioTapped` gate is a lock-free atomic read (default
   `Source::Input`, not tapped in this harness — verified by the passing
   demux/digest checks). The allocation probe, the unavailable-route section
   (delivered-width reduction marking the route unavailable,
   `TrackRecorder.cpp:382-388`) and `disarmAll()` are unchanged and still
   exercised. Enlarging the ring or blocking the producer to absorb a
   wall-clock burst would change specified realtime behaviour to satisfy a
   test artefact — rejected. (Sibling check: the only other `sleep_until`
   pacing in the tests is `LinkAudioStreamTestParts1.h`, which fills a
   callback buffer from an accumulated deadline for a link-clock test — a
   different contract (it models a remote link's clock, not an SPSC ring's
   backpressure) and not implicated here; left untouched.)

## Test matrix

- Normal path: latched capture of 96000 frames (2 s @ 48 kHz, 512-frame
  blocks, partial final block) through the real `MultiTrackRecorder::
  processInput` entry point, cross-mapped channels (track0←ch1, track1←ch0);
  both WAVs verified sample-exact + digest-exact; producer allocation count 0;
  unavailable-route section (mono delivery marks ch1 route unavailable,
  accepts no further frames) unchanged.
- Failure path: injected process stall (SIGSTOP 2.5 s at 0.3 s) — the exact
  promoting-bar failure mode. Old harness: FAIL 3/3 (overflow 18176–19200).
  New harness: PASS 3/3 (overflow 0, lag 5120).
- Exhaustion path: the ring-overflow behaviour itself is unchanged and still
  covered where it belongs — `RecordRingBufferTest::Full_DropsNewestAndCountsOverflow`
  (deterministic, single-threaded) passes in the family run. The harness no
  longer tries to prove it via a wall-clock accident.
- Reconfiguration path: delivered-width reduction section (track1 disarmed,
  1-channel interleaved block → track0 route unavailable, 0 allocations)
  unchanged and passing within the same run.
- Audio-thread constraints: no product code changed; nothing new allocates,
  locks, waits or logs on any realtime path. The producer thread in the test
  is the stand-in audio thread and its allocation probe is unchanged.
- Platform/build: the change uses only `std::this_thread::yield`, the
  `TrackRecorder` atomic counters and existing includes; no new platform
  surface. Builds with `-j4` here (Qt 6); hosted Qt 5/MSVC see the same
  standard-library calls. Runtime dropped from ~2.5 s to ~0.5 s (no longer
  waits out 2 s of wall clock), which also removes the harness's own
  contribution to bar load.

## Commands run (logs in the run's logs folder; exits copied from the logs)

- `cmake --build build --target TwoTrackRecordingHarness -j4` (old harness) — EXIT=0 (`logs/build-1.log`)
- `ctest -R TwoTrackRecordingHarness --output-on-failure` from `build/tests` (old, alone) — EXIT=0, Passed 2.54 s (`logs/test-1.log`)
- SIGSTOP-stall reproduction against the preserved old binary — EXIT=1, overflow=7680/768 (2/3 trials; first exploration)
- `cmake --build build --target TwoTrackRecordingHarness -j4` (new harness) — EXIT=0 (`logs/build-3-newharness.log`; `build-2` was a compile error for an unqualified `TrackRecorder`, fixed by qualifying — no behaviour change)
- `ctest -R TwoTrackRecordingHarness --output-on-failure` (new, alone) — EXIT=0, Passed 0.71 s (`logs/test-2-green-newharness.log`)
- SIGSTOP stall (0.3 s + 2.5 s) old binary ×3 — EXIT=1 ×3, overflow 19200/18176/19200 (`logs/test-3-red-old-stalled-0..2.log`)
- SIGSTOP stall new binary ×3 — EXIT=0 ×3, overflow=0, max lag 5120 (`logs/test-4-green-new-stalled-0..2.log`)
- 12 concurrent new-binary instances — all EXIT=0, lag 5120 each (`logs/parallel-new-*.log`)
- `cmake --build build --target ArmedTrackRecordClipTest MultiTrackRecorderTest RecordClipTest RecordRingBufferTest RecordingCrashLossTest zene -j4` — EXIT=0 (`logs/build-4-family.log`)
- `ctest -R "TwoTrackRecordingHarness|MultiTrackRecorderTest|RecordRingBufferTest|RecordClipTest|RecordingCrashLossTest|ArmedTrackRecordClipTest" --output-on-failure` — EXIT=0, 6/6 passed (`logs/test-6-family.log`). (An earlier attempt, `logs/test-5-family.log` EXIT=8, was "Not Run" because those binaries had not been built in this worktree yet — not a test failure; fixed by building them.)
- Procedure 4b (patch = the harness diff): `git diff -- tests/src/core/TwoTrackRecordingHarness.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (`logs/build-5-reverted.log`); stalled run of the reverted harness — EXIT=1, overflow=18688 (`logs/test-7-reverted-RED-stalled.log`); `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (`logs/build-6-restored.log`); `ctest -R TwoTrackRecordingHarness --output-on-failure` — EXIT=0 (`logs/test-8-restored-GREEN.log`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — EXIT=0, RESULT: PASS, all 8 gates PASS (`logs/gates-1.log`)

## Self-check

- Verdict evidence: REAL test defect, proven by reproduction — the old harness
  under an injected stall fails with ring overflow (19200 frames dropped,
  `logs/test-3-red-old-stalled-0.log`) while passing alone; the product's
  drop-newest overflow is the specified behaviour
  (`include/RecordRingBuffer.h:56-58`, `docs/specs/SPEC-two-track-recording.md` §4.4),
  so the fix belongs in the harness. Not ALREADY-FIXED: the `sleep_until`
  pacing was still present on this branch (`git log -S sleep_until` shows it
  arrived in `dcf39d8fc6` and was never changed; the per-run output-directory
  fix `dd121d6067` addressed a different flake — shared `/tmp` paths under
  concurrency — which this fix does not disturb).
- Regression test fails without the fix and passes with it: same injected-stall
  procedure both ways — reverted harness EXIT=1 (`logs/test-7-reverted-RED-stalled.log`,
  overflow=18688), restored harness EXIT=0 (`logs/test-8-restored-GREEN.log`);
  and the un-stalled `ctest -R TwoTrackRecordingHarness` passes with the fix
  (EXIT=0) plus the new anti-vacuity check (lag 5120 > 0) that does not exist
  in the old harness at all.
- Deterministic: no wall-clock timing, sleeps or races remain in the capture
  path. Synchronisation is a latch on the recorder's own atomic counters
  (`framesRecorded == framesPushed` for both routes after each block). The
  producer can be descheduled arbitrarily long without changing any asserted
  state — at most one 512-frame block is ever outstanding, the writers drain
  concurrently, and the sampled journal lag is bounded by the writers' commit
  cadence in program order. Verified under 12-way parallel load (12/12 EXIT=0,
  lag exactly 5120 each). Local TSan does not run on this box; the only
  cross-thread state read is the existing atomics, unchanged in kind.
- Fix at the cause and complete: the cause was the harness's absolute-deadline
  pacing converting stalls into bursts. Every sibling checked:
  the unavailable-route second capture in the same file is a single
  `processInputInterleaved` call with no pacing (unaffected);
  `RecordingCrashLossTest` already uses the recording latch (the pattern
  copied); `RecordRingBufferTest` proves overflow deterministically
  single-threaded. `LinkAudioStreamTestParts1.h`'s `sleep_until` models an
  external link clock, not ring backpressure — different contract, untouched.
- No collateral damage: zero product files changed (`git diff` touches only
  `tests/src/core/TwoTrackRecordingHarness.cpp`); old projects/saves, file
  formats and realtime behaviour are byte-identical. No check was skipped,
  deleted, loosened or retried; no timeout or tolerance widened — the exact
  frame-count, zero-overflow, per-sample and digest assertions are verbatim.
  One check was *added* (anti-vacuity lag > 0), which strengthens the test.
- Realtime/undo/commands: nothing new on the audio thread (no product change
  at all); no control commands added (the ControlCommandsSnapshot canary is
  untouched); no undo surface. Registration: no new files; the changed file
  was already registered (`tests/CMakeLists.txt` lists
  `src/core/TwoTrackRecordingHarness.cpp`); gates pass (`logs/gates-1.log`).
- Completion check: `python3 .../qwen/submit_check.py <worktree> testfix-TwoTrackRecordingHarness`
  — EXIT=0, `RESULT: PASS - submit`, no FAILs (`logs/submit-check-1.log`); its
  five ASK items are the five bullets above, each answered with the cited log
  evidence (test-only fix: product behaviour is proven unchanged by the 6/6
  family run, since every product binary in the family was rebuilt from
  unmodified sources and passed).

## Other findings

- None in product code. Note for the train: this harness previously also
  flaked from a shared fixed `/tmp` output path under concurrency; that was
  fixed separately (`dd121d6067`, per-run directory) and remains in place.
  The two causes were independent — this fix addresses the pacing/overflow
  one; neither masks the other (the stall reproduction uses a fresh per-run
  directory and still overflowed).

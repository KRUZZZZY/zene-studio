FIXED

Cluster: testfix-MixerMeteringTest — MixerMeteringTest flaky under load (3/40 trains), passes alone.

## Verdict evidence

Two tests fed the engine's `MasterLoudnessTap` directly from the GUI/test
thread while the audio device was still running, and ignored the result of
`setEnabled(true)`:

- `include/MasterLoudnessTap.h` (contract) — "The audio thread is the ONLY
  writer of the meter's state"; `setEnabled()` waits, bounded (250 ms,
  `QuietWaitMs`), for `m_inFlight` to fall to zero and returns false on
  expiry. The test-side use also violated the first half: the audio thread
  and the test thread both called `feed()`.
- `src/core/MasterLoudnessTap.cpp` — an enabled feed calls
  `LufsMeter::processBlock`; `src/core/LufsMeter.cpp:155-234` mutates plain
  (non-atomic) state: filter state, `m_pendingSum`, `m_framesInSubBlock`,
  the ring and `m_subBlocksClosed`. Two concurrent writers corrupt sub-block
  accounting, so the 3 s short-term window may never close and
  `shortTermLufs` stays at `LufsMeter::MinusInfinity` (-inf, not finite).
- Production callers honour the contract: `src/core/AudioEngine.cpp:1206-1209`
  is the only production `feed()` call (audio thread), and
  `src/core/ControlCommandsMeter.cpp:196-201` turns a failed `setEnabled`
  into a typed Busy refusal.

Reproduction (round 1, before any edit, 8-way parallel runs): 7 of 40 runs
exited 1, all at `'std::isfinite(expectedLufs)' returned FALSE` —
`speakMeterReportsTheFocusedChannelAndMasterLufs` (6 runs) and
`theMeterSentenceIsShownBesideTheMixer` (1 run). A single run passed,
matching "fails in the bar under load, passes alone".

Round 1 stopped the device before feeding in the test, which removed the
race from those tests but (reviewer, round 2) proved nothing
deterministically: reversing a test-only change fails only intermittently.
Round 2 therefore also fixes the product side at the cause, with a
deterministic negative control (below).

## The fix

Product — `src/core/MasterLoudnessTap.cpp`, `include/MasterLoudnessTap.h`:

- Single-writer guard in `feed()`: after the enabled check, one atomic
  exchange claims the meter (`m_writing`, `MasterLoudnessTap.cpp:162`,
  released at `:179`). A feed that arrives while another feed is inside
  the meter is dropped before touching the meter — the same idiom
  `PhaseScopeTap::push` already uses (`src/core/PhaseScopeTap.cpp:57`).
  One exchange on the enabled path only; no lock, wait, allocation or log,
  so the audio thread stays realtime-safe, and the sole production writer
  always wins it uncontended.
- Test seam (permanent test infrastructure, the `InputMeter` peak-hook
  precedent at `include/InputMeter.h:61-74`): `setMasterLoudnessTapFeedHookForTesting`
  (`MasterLoudnessTap.h:267`, `MasterLoudnessTap.cpp:59`) — a hook called
  inside `feed()` after the claim and before measuring, so a test can hold
  one feed in flight on a latch while a second feed arrives. Null in
  production; the guard is the fix, the seam only makes the interleaving
  exact.

Test — `tests/src/gui/MixerMeteringTest.cpp`:

- Round 1 unchanged: `speakMeterReportsTheFocusedChannelAndMasterLufs` and
  `theMeterSentenceIsShownBesideTheMixer` stop the device first (which waits
  out open callbacks, `src/core/audio/AudioDevice.cpp:137-156`), check the
  arm with `QVERIFY(tap->setEnabled(true))`, and restart via `qScopeGuard`.
- New slot `aSecondConcurrentFeedIsDroppedBeforeItTouchesTheMeter` (:854):
  with the device stopped and the tap armed, a feeder thread's `feed()` is
  held inside the tap by the seam latch (`holdTheFirstFeedInsideTheTap`);
  the test thread then feeds a second block, releases the latch and joins.
  It asserts `framesFed == 512` (only the first block measured) and that a
  full 3 s tone window still reads finite LUFS afterwards — the same meter
  assertion as the original tests, now deterministic: no sleeps, no
  wall-clock, no timeouts. With the guard removed the second block is
  measured instead (`framesFed == 1024`) and the assertion fails, every run.

## Commands and EXIT codes (r2 logs in the run log folder)

- RED (seam + test, guard not yet added): `cmake --build build --target MixerMeteringTest -j4` → EXIT=0 (`build-1-red.log`); `./MixerMeteringTest aSecondConcurrentFeedIsDroppedBeforeItTouchesTheMeter` from `build/tests` → EXIT=1 (`test-1-red.log`: `Actual (tap->snapshot().framesFed): 1024, Expected: 512`).
- GREEN (guard added): `cmake --build build --target MixerMeteringTest zene -j4` → EXIT=0 (`build-2-green.log`); `ctest -R '^MixerMeteringTest$' --output-on-failure` → EXIT=0 (`test-2-green.log`).
- Negative control (4b): `git diff -- include/MasterLoudnessTap.h src/core/MasterLoudnessTap.cpp > logs/fix.patch` → EXIT=0. Removing only the guard claim/release (seam retained — the seam is test infrastructure, not the fix) and rebuilding → EXIT=0 (`build-3-negcontrol.log`); the same slot then failed on 6/6 runs (EXIT=1 each: `test-3-negcontrol-red.log`, `test-3-negcontrol-red-1..5.log`). Restoring the guard: `git diff` product patch is byte-identical to `fix.patch` (`diff` EXIT=0); rebuild `MixerMeteringTest zene` → EXIT=0 (`build-4-restored.log`); the slot passed 5/5 runs EXIT=0 (`test-4-restored-1..5.log`).
- Full suite: `ctest -R '^MixerMeteringTest$' --output-on-failure` → EXIT=0 (`test-5-final.log`); sibling `ctest -R '^MeterTapTest$'` → EXIT=0 (`test-6-metertap.log`, target built EXIT=0 `build-5-metertap.log`).
- Under load: 40 parallel `./MixerMeteringTest` runs ×8 → all exit 0 (`stress-1..40.log`), vs 8/80 failures pre-fix (round 1).
- Gates: `python3 …/feature_check.py <worktree>` → EXIT=0, all eight gates PASS (`feature-check-1.log`).

Realtime/undo: the only new audio-thread work is one `acq_rel` exchange and
one release store per enabled period (the disabled path is untouched, and
the existing seq_cst in-flight count was already paid per period); no
allocation, lock, wait or log. No control commands added; undo untouched.
`clearMeasurement()` needs no change: it runs only when quiet
(`m_inFlight == 0`), which implies `m_writing == false` (the claim is
released before the in-flight count drops). Local TSan does not run on this
box (per brief); the interleaving is instead made exact by the latch seam,
and both writer threads are joined before any assertion.

## Self-check

Answers to the five ASK items from `submit_check.py`:

1. Regression test fails without the fix, passes with it: deterministic
   negative control above — same test binary/source, guard removed → FAIL
   exit 1, 6/6 runs (`framesFed` 1024 vs 512); guard present → PASS exit 0,
   5/5 slot runs plus full `ctest -R '^MixerMeteringTest$'` EXIT=0. The
   original intermittent assertion failure (8/80 pre-fix) is preserved in
   the two stop-first tests and still passes.
2. Deterministic: synchronization is the feed-seam latch
   (`s_feedEntered`/`s_feedReleased` atomics, yield-spin until the feeder
   thread reaches the seam — a rendezvous, not a timing assumption) plus
   `AudioDevice::stopProcessing()` waiting out open callbacks. No sleeps,
   wall-clock reads, widened timeouts or tolerances anywhere in the new or
   changed test code.
3. At the cause and complete: the cause was two writers entering a
   single-writer meter; the guard now enforces one writer in the product
   for every caller, and the tests no longer rely on scheduling. All
   production callers checked (`AudioEngine` feed site,
   `ControlCommandsMeter` arm site, render path uses its own meter);
   siblings in the test file audited in round 1 (stop-first everywhere the
   tap is fed by hand; `inputmeter::measure` is concurrency-safe by design
   and untouched). The idiom matches the existing `PhaseScopeTap` guard.
4. No collateral damage: single-writer production behaviour is unchanged
   (the claim is uncontended there); saved data/projects untouched; the
   dropped-feed path only triggers for a second concurrent writer, which
   the documented contract already forbids, and it still contributes to the
   sample-peak scan before the claim. Gates PASS (above); `MeterTapTest`
   (the tap's own suite) passes unchanged.
5. Not ALREADY-FIXED / FALSE-POSITIVE: reproduced defect (8/80 intermittent
   failures round 1; deterministic 1024-vs-512 framesFed failure with the
   guard removed, round 2). Contract cited above
   (`include/MasterLoudnessTap.h` threading contract).

## Other findings

None. All pre-fix stress failures were the same LUFS assertion; no other
test in the file failed in 160+ stress runs across rounds 1-2.

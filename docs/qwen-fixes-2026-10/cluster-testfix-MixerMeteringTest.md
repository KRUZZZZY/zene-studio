FIXED

Cluster: testfix-MixerMeteringTest — MixerMeteringTest flaky under load (3/40 trains), passes alone.

## Verdict evidence

The test was wrong, the product was not. Two tests fed the engine's
`MasterLoudnessTap` directly from the GUI/test thread while the audio device
was still running, violating the tap's stated contract, and ignored the
result of `setEnabled(true)`:

- `include/MasterLoudnessTap.h:68-81` — "The audio thread is the ONLY writer
  of the meter's state"; `setEnabled()` "waits, bounded, for `m_inFlight` to
  fall to zero". Returns false on expiry (`include/MasterLoudnessTap.h:202`,
  `QuietWaitMs = 250`).
- `src/core/MasterLoudnessTap.cpp:155` — an enabled feed calls
  `LufsMeter::processBlock`; `src/core/LufsMeter.cpp:155-234` mutates plain
  (non-atomic) state: filter state, `m_pendingSum`, `m_framesInSubBlock`,
  the ring and `m_subBlocksClosed`. Two concurrent writers corrupt sub-block
  accounting, so the 3 s short-term window may never close and
  `shortTermLufs` stays at `LufsMeter::MinusInfinity` (-inf, not finite).
- The production caller honours the contract: `src/core/AudioEngine.cpp:1206-1209`
  is the only production `feed()` call (audio thread), and
  `src/core/ControlCommandsMeter.cpp:196-201` turns a failed `setEnabled`
  into a typed Busy refusal. So no product change was needed.

Reproduction (before any edit, 8-way parallel runs of the built test,
`./MixerMeteringTest` in `build/tests`): 7 of 40 runs exited 1, all at
`'std::isfinite(expectedLufs)' returned FALSE` —
`speakMeterReportsTheFocusedChannelAndMasterLufs` at
`tests/src/gui/MixerMeteringTest.cpp(651)` (6 runs) and
`theMeterSentenceIsShownBesideTheMixer` at line 902 (1 run).
Logs: `stress-1.log` … `stress-40.log` in the run log folder. A single run
passed (3.9 s), matching "fails in the bar under load, passes alone".

## The fix (test only, same assertions)

In `tests/src/gui/MixerMeteringTest.cpp`:

- `speakMeterReportsTheFocusedChannelAndMasterLufs` (now :639-651): stop the
  audio device before arming/feeding the tap. `AudioDevice::stopProcessing()`
  waits out open callbacks (`src/core/audio/AudioDevice.cpp:137-156`), so the
  test thread becomes the tap's only writer and the quiet wait cannot time
  out. `QVERIFY(tap->setEnabled(true))` now checks the arm. A `qScopeGuard`
  restarts the device on every exit path (previously a QVERIFY return left
  it stopped). The old mid-test `stopProcessing()` (after feeding) is gone;
  the manual mixer-processing part already ran with the device stopped and
  is unchanged.
- `theMeterSentenceIsShownBesideTheMixer` (now :909-916): same stop-first +
  guard + checked arm around `feedTheShortTermWindow(tap)`.
- Sibling `theRealMasterTapReArmsTheWatch` already stopped the device first;
  its `setEnabled(false)`/`reset()` results are now checked too, for the same
  pattern. No sibling fed the tap with the device running after this change
  (checked all `tap->feed` / `masterLoudness` uses in the file;
  `inputmeter::measure` in `anInfiniteInputFallsBackToSilence` is safe to
  call concurrently by design — CAS raise on atomics,
  `src/core/InputMeter.cpp:69-83` — and was left alone).

No timeouts/tolerances widened, nothing skipped or loosened, no wall-clock
waits added; the tests now prove the same property (finite short-term LUFS
after 3 s of tone, reported by `meter.speak` / shown beside the mixer)
deterministically with a single writer.

## Commands and EXIT codes (logs in the run log folder)

- `cmake --build build --target MixerMeteringTest -j4` → EXIT=0 (`build-1.log`); baseline `ctest -R MixerMeteringTest --output-on-failure` from `build/tests` → EXIT=0 (`test-1-baseline.log`).
- RED stress: 40 parallel runs ×8 → 7 exits 1 (`stress-*.log`).
- After the fix: build → EXIT=0 (`build-2.log`); `ctest -R MixerMeteringTest` → EXIT=0 (`test-2-green1.log`); 40 parallel runs → all exit 0 (`green-stress-*.log`).
- 4b reversal (the fix is test-only, so the reversed diff is the test file):
  `git diff -- tests/src/gui/MixerMeteringTest.cpp > …/logs/testfix.patch && git apply -R …/logs/testfix.patch` → EXIT=0; rebuild → EXIT=0 (`build-3-red.log`); 40 parallel runs → 1 exit 1 at the same line 651 assertion (`red-stress-40.log`), 39 exit 0. Combined pre-fix: 8 failures / 80 runs. Then `git apply …/logs/testfix.patch` → EXIT=0; rebuild → EXIT=0 (`build-4-green.log`); another 40 parallel runs → all exit 0 (`green2-stress-*.log`). Post-fix total: 0 failures / 80 runs.
- Final `ctest -R MixerMeteringTest --output-on-failure` → EXIT=0 (`test-3-final.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → EXIT=0, table PASS (`feature-check-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS.

Realtime/undo: no product code changed; no audio-thread, command or undo
surface touched. Local TSan does not run on this box (per brief); the race is
removed by construction — after `stopProcessing()` returns, no callback is
open, so the test thread is the tap's sole writer, exactly the documented
contract. Saved/project behaviour untouched (test-only diff).

## Self-check

To be completed after `submit_check.py` runs; see below for answers to its
items once reported there.

## Other findings

None. (All 8 pre-fix stress failures were the same LUFS assertion; no other
test in the file failed in 160 stress runs.)

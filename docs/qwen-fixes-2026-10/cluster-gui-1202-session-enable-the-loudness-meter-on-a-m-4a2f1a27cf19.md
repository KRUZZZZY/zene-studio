FIXED

# Cluster gui-1202-session-enable-the-loudness-meter-on-a-m-4a2f1a27cf19 — live loudness tap rescanned the gating histograms on every audio period

Finding: with the loudness meter armed, `MasterLoudnessTap::publish()` (cited `src/core/MasterLoudnessTap.cpp:170`, the `m_meter.read()` call) did deadline work on the render path each period; the sweep saw 2 extra late periods in 12 playing samples.

## Verdict: REAL (FIXED)

### Cause (code, before the fix)
- `src/core/MasterLoudnessTap.cpp:154-158` (pre-fix): `feed()` called `publish()` after every period.
- `publish()` ran `m_meter.read()` (`LufsMeter::gatedLoudness()`: two passes over 4701 bins, `src/core/LufsMeter.cpp` `gatedLoudness`), `loudnessRangeLu()` (`shortTermRelativeGate` + percentile scans over the same 4701 bins) and `peakToLoudnessRatioDb()` (a third `gatedLoudness()`): about 3 histogram scans per period, with a `log10` per occupied bin.
- Those histograms only change when a 100 ms sub-block closes (`LufsMeter::closeSubBlock` -> `addGatingBlock`; `include/LufsMeter.h:132` "the readings change at most once per sub-block"). At a 256-frame period that is ~19 of every 20 periods republishing identical numbers.
- Measured red: 1 s fed in 256-frame periods (188 periods, 10 sub-block closes) = **564 scans** (3 x 188).

### Fix
`src/core/MasterLoudnessTap.cpp` `publish()` / new `publishWindowedReadings()`, `include/MasterLoudnessTap.h`:
- the true peak (O(channels)) and the peak-to-loudness ratio (true peak minus the last published integrated loudness, same subtraction as `LufsMeter::peakToLoudnessRatioDb`) are still published every period;
- integrated, momentary, short-term, loudness range and the short-term max are published only when `m_framesFed / subBlockFrames()` has advanced, i.e. a sub-block closed. `m_framesFed` and the meter are zeroed together in `clearMeasurement()`, which also zeroes the new tap-owned `m_publishedSubBlocks` (audio thread writes it; control thread only with the tap quiet).
- Published values are identical to before (the test below compares them against a stand-alone meter after every period). No allocation, lock or log is added on the audio thread; it removes work. No control command added.

### Regression tests (`tests/src/core/MeterTapTest.cpp`)
- `aLivePeriodThatClosesNoSubBlockDoesNotRescanTheHistograms`: feeds 1 s in 256-frame periods through an armed tap and asserts the histogram scans stay <= 3 per closed sub-block (30). Counting is deterministic: no clock, sleep or threads.
- `publishingOnlyOnSubBlocksShowsTheSameReadings`: for periods 64/256/1000/4800/5000, after every fed period the tap snapshot equals a stand-alone `LufsMeter` fed the same blocks (guards "no collateral change").
- Test seam: `lmms::lufsMeterHistogramScansForTesting()` (`LMMS_TESTING` only; `include/LufsMeter.h`, `src/core/LufsMeter.cpp`), a counter in the two histogram-scan functions. It was committed together with the tests BEFORE the fix (commit 6efe8cc253), so the red run builds and fails on behaviour, not on a missing helper.

## Commands and EXIT codes (logs in the run's `logs/`)
| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (seam + tests, no fix) | `cmake --build build --target MeterTapTest -j4` | 0 | build-1.log |
| RED test | `cd build/tests && ctest -R MeterTap --output-on-failure` | **8**: `aLivePeriodThatClosesNoSubBlockDoesNotRescanTheHistograms ... returned FALSE. (564)`, 17 passed 1 failed | test-1.log |
| GREEN build | `cmake --build build --target MeterTapTest -j4`, then `--target zene -j4` | 0, 0 | build-2.log, build-3.log |
| GREEN test | `ctest -R MeterTap --output-on-failure` | 0, `Totals: 18 passed, 0 failed` | test-2.log |
| 4b revert | `git diff -- include/MasterLoudnessTap.h src/core/MasterLoudnessTap.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b rebuild + test, fix reverted | `cmake --build build --target MeterTapTest -j4` / `ctest -R MeterTap --output-on-failure` | 0 / **8** (564 scans) | build-5.log, test-4.log |
| 4b reapply | `git apply logs/fix.patch` | 0 | |
| 4b rebuild + test, fix applied | same two commands | 0 / 0 | build-6.log, test-5.log |
| Family build | `cmake --build build --target LufsMeterTest InputMeterTest StripMeterModeTest InputChannelMeterTest MixerMeteringTest audiofileprocessor zene -j4` | 0 | build-7.log |
| Family ctest | `ctest -R "Loudness\|Lufs\|Meter" --output-on-failure` | 0, 8 of 8 passed (LoudnessReportTest, LufsMeterTest, MeterTapTest, InputMeterTest, StripMeterModeTest, InputChannelMeterTest, MixerMeteringTest, ControlMeterCommands) | test-6.log |
| Gates | `python3 .../feature_check.py <worktree>` | 0, all 8 rows PASS | gates-1.log |

Not verified: the sweep's own late-period count (the GUI sweep was not re-run); the claim that the scans caused those misses rests on the removed work (564 -> <=30 scans per second of audio) and on the finding's root-cause statement. TSan does not run on this box: the only new shared state is `m_publishedSubBlocks`, a plain integer touched by the audio thread, and by the control thread only after `waitForQuiet()` (same protocol as `m_shortTermMax`).

## Test matrix
| Case | Covered by |
|---|---|
| normal path | both new tests; `anArmedTapReadsTheLevelItWasFed` unchanged and passing |
| period sizes that straddle a sub-block (64..5000, larger than a sub-block) | `publishingOnlyOnSubBlocksShowsTheSameReadings` |
| re-arm / reset (counter must restart) | existing `resetStartsANewMeasurementWhileStayingArmed`, `aLouderSignalReadsProportionallyHigher` (re-arm between measurements) pass |
| disarmed tap | untouched path (`aDisarmedTapMeasuresNothing` passes) |
| audio thread | nothing allocates/locks/logs; `feedingAnArmedTapAllocatesNothing` passes |
| platforms | plain C++20 integer/atomic code; no new platform API |

## Self-check
| ASK item | Answer |
|---|---|
| Test fails with the product change reverted, passes with it | Yes: EXIT 8 (564 scans) vs EXIT 0, commands above (test-4.log vs test-5.log). The test builds against the pre-fix product code because the seam is in an earlier commit. |
| Deterministic | Counter-based; fixed generated signal; no clocks, sleeps or threads. |
| Fix at the cause, siblings consistent | `publish()` has one caller (`feed()`); `clearMeasurement()` is the only reset path (via `setEnabled`/`reset`) and zeroes the new counter. Snapshot fields all still published. |
| No collateral damage | Published values compared to a stand-alone meter after every period; saved data/projects not involved. |
| Realtime / undo / commands | Less work on the audio thread, no allocation/lock/log added; no undo or control command touched. |

## Other findings
- `LufsMeter::peakToLoudnessRatioDb()` and `read()` each recompute integrated loudness (extra scans for non-tap callers such as the report path); not changed here.

Delegation: Haiku ran the red/green builds and tests, the 4b revert/reapply sequence and the family run (three starts); I checked the exit files, logs and git status myself. I designed and wrote the fix, tests and this report.

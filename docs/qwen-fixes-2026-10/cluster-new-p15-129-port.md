FIXED

# Port: Meter readings can be wrong during fader automation (new-p15-129-port)

## Verdict: REAL

With the channel fader automated sample-accurately (an `AutomationRamp` published by
`Song::processAutomations`, or any `setValue` move that fills the model's value buffer),
every post-fader meter reading was computed from the pre-fader buffer scaled by the single
block-end scalar `m_volumeModel.value()`:

- `src/core/Mixer.cpp:921-924` (pre-fix): `m_peakLeft/m_speechPeak* = max(|buffer|) * meterGain`
  where `meterGain` was `m_volumeModel.value()` on the non-baked path - the value at the
  block END. A fade 2.0 -> 0.1 over one block read a peak of 0.05 instead of 1.0.
- `src/core/MixerStrip.cpp:340-341` (pre-fix): RMS = `sqrt(sum/n) * volume` - the same scalar.
- `src/core/MixerStrip.cpp:342` (pre-fix): clip light `peak * volume >= 1` - the same scalar.
- `src/core/StripMeters.cpp` (`measure`/`StripLoudness::feed`): VU and LUFS fed with
  `buffer * gain` for one scalar gain per block.
- `mixerstrip::sendLevel` (`src/core/MixerStrip.cpp:167`): post-fader send meter =
  live peak * `m_volumeModel.value()` - the same scalar, read on the interface thread.
  Round 2 published the per-sample peak into `m_liveBakedPeak*` but left the validity flag
  storing only `baked` (`src/core/MixerStrip.cpp:377`), so `sendLevel` never took its
  direct-read branch for an automated non-baked channel and still used the scalar - the
  round-3 review point, fixed below and now covered by `sendMeterFollowsPerSampleFaderAutomation`.

The audio itself was correct: `MixerChannel::updatePostFaderBuffer` (`src/core/Mixer.cpp:747-763`)
applies `m_volumeModel.valueBuffer()` per sample, and the master mix multiplies by that buffer
(`src/core/Mixer.cpp:2679`). Only the meters disagreed with what was heard.

## Fix (at the cause, all siblings consistent)

The non-baked path now measures the post-fader signal sample by sample; the baked path
(post-fader inserts, buffer already carries the fader) is unchanged.

- `src/core/Mixer.cpp` `updateChannelMeters`: on the non-baked path the post-fader peak and
  speech peak are measured on `m_postFaderBuffer` - the exact snapshot the audio path mixed -
  and the fader's per-sample value buffer is passed to `updateMeters` (nullptr when the fader
  is not sample-exact this period, which keeps the scalar path bit-identical).
- `src/core/MixerStrip.cpp` `updateMeters` (+ new `measureBlock`/`publishRmsAndClip` helpers):
  with `gainValues` non-null, RMS and the clip light come from the per-sample post-fader sums,
  and `m_liveBakedPeak*` holds the true per-sample post-fader peak. Round 3: the validity flag
  (`m_livePostInsertsBaked`) now stores `baked || gainValues != nullptr`, so `sendLevel`'s
  existing direct-read branch (`m_liveBakedPeak* * amount`) is taken for an automated
  non-baked channel; a static fader (`gainValues == nullptr`) keeps the scalar branch and the
  baked path (`Mixer.cpp` passes no `gainValues` when baked) is bit-identical. The flag's
  comment in `include/Mixer.h:170` says so. Pre-fader readings (pre peak, pre meter, live
  peak, correlation, phase tap) are untouched.
- `src/core/StripMeters.cpp` `stripmeters::measure` / `StripLoudness::feed`: VU and LUFS scale
  sample by sample when `gainValues` is supplied.
- Headers `include/MixerStrip.h`, `include/StripMeters.h`: declarations updated with the new
  defaulted parameter (definition in the matching .cpp in the same commit).

Realtime: no allocation, lock, log or wait added on the audio path - one extra pass over the
block with plain arithmetic, and the value buffer read is the same render-owned buffer
`updatePostFaderBuffer` and the receivers already read (prepared once per period by
`AudioEngine::prepareAutomatableModelBuffers`). No control commands added. No save/load change:
nothing persisted, so old projects load and render exactly as before (a static fader has no
value buffer and takes the previous scalar path).

## Regression tests (tests/src/core/StripMeterModeTest.cpp)

Three deterministic tests drive the real worker path (`partd::PeriodHarness` ->
`masterMix` -> `doProcessing` -> `updateChannelMeters`/`updateMeters`) with a published
`AutomationRamp` (2.0 at frame 0 -> 0.1 at the block end) over a constant input, and assert the
master output really carried the ramp before comparing the meters to it:

- `metersFollowPerSampleFaderAutomation`: post-fader peak (want 1.0, scalar reads 0.05),
  speech peaks, RMS (from the per-sample sums) and the clip latch.
- `vuAndLufsFollowPerSampleFaderAutomation`: LUFS true peak (~0 dBTP from the per-sample
  gains; scalar reads -5.6 dBTP in the reverted run) and the VU needle on a second strip.
- `sendMeterFollowsPerSampleFaderAutomation` (round 3): `mixerstrip::sendLevel` on a
  post-fader route (amount 0.75, `!preFader()` asserted) reads {0.75, 0.6} (per-sample peak
  1.0/0.8 x amount); a pre-fader control route to a muted receiver reads {0.375, 0.3}
  (pre-fader peak x amount). Reverting only the validity-flag store makes the post-fader
  assertion fail at 0.375 while the channel-meter tests still pass.

No wall-clock, sleeps or races: the ramp is published synchronously for the rendered period.

## Evidence (commands and EXIT codes, logs in the run log folder)

| Step | Command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target StripMeterModeTest -- -j4 > logs/build-1.log 2>&1` | 0 |
| RED run | `ctest -R StripMeterModeTest --output-on-failure > logs/test-1.log 2>&1` (from build/tests) | 8 - `peak left 0.5, want per-sample 1`; true peak `-5.64 dBTP, want ~0` |
| GREEN build | `cmake --build build --target zene StripMeterModeTest MixerStripTest MixerMeteringTest -- -j4 > logs/build-25.log 2>&1` | 0 |
| GREEN run | `ctest -R 'StripMeterModeTest\|MixerStripTest\|MixerMeteringTest' --output-on-failure > logs/test-22.log 2>&1` | 0 |
| Neighbours | `ctest -R 'Meter' --output-on-failure > logs/test-18.log 2>&1` (10 tests incl. ControlMeterCommands) | 0 |
| 4b save patch | `git diff -- src/core/Mixer.cpp src/core/MixerStrip.cpp src/core/StripMeters.cpp include/MixerStrip.h include/StripMeters.h > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild reverted | `cmake --build build --target StripMeterModeTest -- -j4 > logs/build-24.log 2>&1` | 0 |
| 4b run reverted | `ctest -R StripMeterModeTest --output-on-failure > logs/test-21.log 2>&1` | 8 - both new tests FAIL (peak 0.5 vs 1.0; true peak -5.64 vs ~0) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild + run | `cmake --build build --target zene StripMeterModeTest MixerStripTest MixerMeteringTest -- -j4 > logs/build-25.log` then ctest (test-22.log) | 0 / 0 |
| Gates | `python3 feature_check.py <worktree> > logs/gates-4.log 2>&1` | 0 - all 8 rows PASS |

Early fixture iterations (logs build-2..build-19 / test-2..test-15) refined the harness setup
(fresh channel instead of the shared channel 3, which carried sends from earlier tests in the
file, and the VU needle's 300 ms integration bound); the final RED/GREEN above is the one
recorded in the table.

### Round 3 (send-meter consumer, r3 logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (test only, on round-2 code) | `cmake --build build --target StripMeterModeTest -- -j4 > logs/build-1.log 2>&1` | 0 |
| RED run | `ctest -R StripMeterModeTest --output-on-failure > logs/test-1.log 2>&1` | 8 - `post-fader send left 0.375, want 0.75`; all other tests pass |
| GREEN build | `cmake --build build --target zene StripMeterModeTest MixerStripTest MixerMeteringTest -- -j4 > logs/build-7.log 2>&1` | 0 |
| GREEN run | `ctest -R 'StripMeterModeTest\|MixerStripTest\|MixerMeteringTest' --output-on-failure > logs/test-7.log 2>&1` | 0 |
| Targeted revert (flag store only) | `git diff -- src/core/MixerStrip.cpp > logs/flag.patch` (0), `git apply -R logs/flag.patch` (0), rebuild (build-6.log, 0), `ctest -R StripMeterModeTest > logs/test-6.log` | 8 - only `sendMeterFollowsPerSampleFaderAutomation` fails (0.375); channel-meter tests pass |
| Restore | `git apply logs/flag.patch` (0), rebuild + ctest (build-7.log / test-7.log) | 0 / 0 |
| Gates | `python3 feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 - all 8 rows PASS |

Notes: `ctest -R Meter` (test-8.log, EXIT 8) failed only on `ControlMeterCommands`, whose zene
process segfaults on `project.open` of its fixture; with the round-3 flag reverted the same
test segfaults identically (test-9.log, EXIT 8), so it is pre-existing on this branch and not
caused by this fix. The other nine meter tests pass (test-10.log, EXIT 0).

## Self-check

- **Decision with evidence**: REAL - cited pre-fix lines above; the audio path
  (`updatePostFaderBuffer`, master mix) proves the intended per-sample contract the meters
  violated.
- **Regression test fails without / passes with**: _proven by the 4b cycle in the table_
  (EXIT 8 reverted on both new tests, EXIT 0 with the fix) and by the round-3 targeted revert
  (EXIT 8 on the send assertion only, EXIT 0 restored). Deterministic, no timing.
- **Cause and siblings**: peak, speech peak, RMS, clip light, VU, LUFS and the post-fader
  send meter all read the same scalar; all fixed, including the round-3 flag that gates the
  send meter's direct-read branch. Baked path, pre-fader readings, correlation and the phase
  tap untouched. The master channel goes through the same `doProcessing`/`updateChannelMeters`,
  so it is covered too.
- **No collateral**: with no sample-exact buffer (static fader - every older project) the code
  takes the previous scalar path bit for bit; nothing is saved or loaded differently.
- **Realtime/undo/commands**: no allocation/lock/log on the audio path (plain arithmetic over
  the block plus the existing prepared value buffer); no new control commands; undo untouched.
- **Registration/gates**: no new product files; changed inherited files already registered.
  `feature_check.py` all PASS (gates-4.log, EXIT 0) - including complexity after extracting
  `measureBlock`/`publishRmsAndClip` (CCN of `updateMeters` back under target) and file-length
  (the regression tests live in `StripMeterModeTest.cpp`, not the 500+ line `MixerStripTest.cpp`).
- **Local TSan**: does not run on this box; the new reads are of the same render-owned value
  buffer the audio path reads in the same period, and the published readings remain relaxed
  atomics / the same plain-float peak the GUI already consumed. No new cross-thread state.

## Other findings

- `ControlMeterCommands` segfaults in the zene process on `project.open` of its tone fixture
  on this branch (pre-existing: identical with the round-3 change reverted, test-9.log).
  Not caused by this unit; left for its owner.

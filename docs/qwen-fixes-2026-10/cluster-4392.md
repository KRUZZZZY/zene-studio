ALREADY-FIXED

# Cluster 4392 — RNNoise processes audio at unsupported project sample rates

## Verdict

ALREADY-FIXED on branch `bugs/qwen-4392`. Commit `4c0177671e` ("Fix RNNoise sample-rate handling
(new-p10-337)") is an ancestor of HEAD (`git merge-base --is-ancestor 4c0177671e HEAD` printed
`ANCESTOR`). It applies the finding's second suggested fix: the effect refuses to process at rates
the model does not support, and the plugin description states that it needs 48 kHz.

The finding's line numbers (40-44, 67-78) point at the file before that commit. The earlier
SKIPPED-SCOPE note quoted a loop with no rate check (lines 103-142). That code is no longer on
this branch.

## Evidence (file:line)

- `plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.h:68`: `static constexpr int RNNOISE_SAMPLE_RATE = 48000;`
- `plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:114-119`: `processImpl()` returns before it
  touches the buffer when `engine == nullptr || engine->baseSampleRate() != RNNOISE_SAMPLE_RATE`.
  The audio passes through unchanged and RNNoise is never called. The check is `!=`, so 44.1 kHz,
  96 kHz and every other non-48 kHz rate are all bypassed.
- `plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:100-108`: `latencyFrames()` reports 0 at
  those rates, so plugin-delay compensation stays consistent with the bypass.
- `plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:56-57`: the plugin-browser description says
  "...; requires 48 kHz processing". This is where the limit is visible to the user.
- The bypass is a branch plus a return. It adds no allocation, lock or logging on the audio thread.
- Regression tests that already exist: `tests/src/plugins/RnnoiseDenoiserEffectTest.cpp:156-166`
  (`unsupportedRatePassesAudioThrough`, at 44.1 kHz the output equals the input exactly),
  `:168-172` (`unsupportedRateAddsNoLatency`) and `:174-181` (`stateAt48kReportsRnnoiseLatency`, at
  48 kHz the processing path stays active).

No product code was changed, so this job has no red/green run of a new test. The existing tests
listed above already cover this case.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4392.r1/logs)

1. `cmake --build build --target zene RnnoiseDenoiserEffectTest -j4 > .../logs/01-build.log 2>&1; echo EXIT=$?`
   gave `EXIT=0` (log ends `[100%] Built target RnnoiseDenoiserEffectTest`).
2. `cd build/tests && ctest -R RnnoiseDenoiserEffectTest --output-on-failure -V > .../logs/02-test.log 2>&1; echo EXIT=$?`
   gave `EXIT=0`. From the log:
   - `PASS   : RnnoiseDenoiserEffectTest::unsupportedRatePassesAudioThrough()`
   - `PASS   : RnnoiseDenoiserEffectTest::unsupportedRateAddsNoLatency()`
   - `Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 938ms`
   - `100% tests passed out of 1`
3. Gates: see "Gates" below.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/03-gates.log 2>&1; echo EXIT=$?`
gave `EXIT=0`:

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

Delegation: Haiku ran the build and ctest commands (01-build.log, 02-test.log). I checked the
PASS, Totals and "Built target" lines in the logs myself. Sonnet was unavailable this session.
DeepSeek was not used because no edits were needed.

## Self-check

- **Red without the fix, green with it.** This job changed no product code, so there was nothing
  to revert and no red/green run here. The test that guards the fix came in with the fixing commit
  `4c0177671e`. That commit's report, `docs/qwen-fixes-2026-10/cluster-new-p10-337.md`, records
  RED `EXIT=8` ("output was 0 instead of 0.25; latency was 479 instead of 0") and GREEN `EXIT=0`
  for both the original and the reversed/reapplied patch. I did not re-run that red/green proof in
  this session. What I did see this session is GREEN on HEAD: `ctest -R RnnoiseDenoiserEffectTest`
  gave `EXIT=0` with `Totals: 10 passed, 0 failed` (logs/02-test.log).
- **Deterministic.** The test uses no clock, sleep or thread. It sets the engine rate through
  `ConfigManager` `audioengine/samplerate` and restarts the engine (`Engine48kScope::restart`,
  `RnnoiseDenoiserEffectTest.cpp:131-136`). It then runs `processAudioBuffer` once on a fixed
  constant block (`TestSample`, `TestFrames`) and compares exact values.
- **At the cause and complete.** The rate check sits in the one RNNoise entry point,
  `RnnoiseDenoiserEffect::processImpl` (`RnnoiseDenoiserEffect.cpp:114-119`), before any call to
  `rnnoise_process_frame`. The related method `latencyFrames()` (`:100-108`) uses the same condition
  (`baseSampleRate() == RNNOISE_SAMPLE_RATE`), so the reported latency matches the bypass at every
  rate. `rnnoise_process_frame` has no other callers in the plugin.
- **No collateral damage.** This job changed no product code. The existing behaviour at 48 kHz is
  unchanged (`stateAt48kReportsRnnoiseLatency` PASS). The plugin saves no new state, so old
  projects load as before. The bypass adds no allocation, lock or logging on the audio thread.
- **ALREADY-FIXED evidence.** `plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:116`
  (`engine->baseSampleRate() != RNNOISE_SAMPLE_RATE` leads to a bypass), `RnnoiseDenoiserEffect.h:68`
  (`RNNOISE_SAMPLE_RATE = 48000`), `RnnoiseDenoiserEffect.cpp:57` (the description says "requires
  48 kHz processing"). `git merge-base --is-ancestor 4c0177671e HEAD` printed `ANCESTOR`.

## Other findings

- At rates other than 48 kHz, the only place the 48 kHz requirement shows is the plugin-browser
  description. The effect bypasses without any indicator in its control dialog
  (`RnnoiseDenoiserControlDialog.cpp`, "Future: add an on/off bypass toggle and activity
  indicator"). Showing a warning in the UI, or resampling so the effect works at other rates, would
  be a feature. I did not do either in this job.

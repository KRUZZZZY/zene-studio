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

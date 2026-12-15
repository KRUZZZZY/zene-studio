FIXED

# cluster new-p17-45: normalising a very quiet, short impulse produced infinite samples

## Verdict: REAL

`plugins/ConvolutionReverb/ConvolutionReverb.cpp` `normalise()` (was line 95) computed the unit-energy gain
and narrowed it to `float` (`static_cast<float>(1.0 / sqrt(energy / 2.0))`) before applying it. For a one-frame
float impulse of 1e-40 (a denormal float) the energy is 2e-80, so the gain is about 1e40, above FLT_MAX
(3.4e38): the float gain became infinity and every kernel sample became inf/NaN. A NaN/inf sample in a
decoded impulse also made `energy` NaN, so `energy > 0.0` was false and the NaN stayed in the kernel.

## Fix (`plugins/ConvolutionReverb/ConvolutionReverb.cpp`, `normalise` and new `dropNonFinite`)

- The gain stays `double`; each sample is multiplied in double and only the scaled result (back in range) is
  narrowed to `float`.
- Non-finite samples are replaced by 0 before the energy is measured (`dropNonFinite`).
- Nothing else changes: finite, normal-amplitude impulses scale exactly as before (same gain value, the
  product is just formed in double and rounded once). `normalise` runs on the control thread only (in
  `buildKernel`), so nothing changes on the audio thread. No header, no command, no registration change:
  the file is already in `tests/fork-sources.txt` (line 1548).

## Regression tests (`tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp`, existing ConvolutionReverb load-path test)

- `aVeryQuietImpulseNormalisesToAFiniteKernel`: one-frame 32-bit float stereo WAV at the engine rate with
  1e-40 in both channels; loads it into a `ConvolutionReverbEffect` in an `EffectChain` and runs 0.5 input
  through it; asserts the output is finite and `peak > 0.1`.
- `aNonFiniteImpulseSampleIsDropped`: float WAV frame (NaN, 0.5); same checks. The chain zeroes a corrupt
  block, so the test also asserts `peak > 0.1` (the finite sample must still sound).
- Deterministic: no timing, sleeps or threads; the WAV is written by the test.

## Evidence (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-45.r1/logs)

First green run, with the fix: `cmake --build build --target zene ConvolutionFftwPlanScopeTest -j4` EXIT=0
(`build-green-1.log`); `cd build/tests && ctest -R ConvolutionFftwPlanScope --output-on-failure` EXIT=0
(`test-green-1.log`).

Step 4b (final test, after the NaN test was strengthened with the `peak` check; `fix.patch` = the product diff):

| step | command | EXIT |
|---|---|---|
| patch | `git diff -- plugins/ConvolutionReverb/ConvolutionReverb.cpp > logs/fix.patch` | 0 |
| revert | `git apply -R logs/fix.patch` | 0 |
| RED build | `cmake --build build --target zene ConvolutionFftwPlanScopeTest -j4` (`build-red-2.log`) | 0 |
| RED test | `cd build/tests && ctest -R ConvolutionFftwPlanScope --output-on-failure` (`test-red-2.log`) | 8 (FAILED) |
| restore | `git apply logs/fix.patch` | 0 |
| GREEN build | same build (`build-green-3.log`) | 0 |
| GREEN test | same ctest (`test-green-3.log`) | 0 |

RED output (`test-red-2.log`): `aVeryQuietImpulseNormalisesToAFiniteKernel()` `'peak > 0.1f' returned FALSE`
(ConvolutionFftwPlanScopeTest.cpp:369) and `aNonFiniteImpulseSampleIsDropped()` `'peak > 0.1f' returned FALSE`
(ConvolutionFftwPlanScopeTest.cpp:391); 10 passed, 2 failed. GREEN: `100% tests passed, 0 tests failed out of 1`.
The other tests of the family (`ConvolutionFftwPlanScopeTest` is the only ctest entry matching
`ConvolutionFftwPlanScope`) pass in the green run. `DeviceDspTest` (which includes ConvolutionKernel.cpp and
loads the reverb through `plugin.impulse_load`) was not rebuilt or rerun: unverified, but `normalise` output for
ordinary impulses is unchanged.

Note: in the RED run the output was not seen as non-finite by the test, because the effect chain zeroes a
corrupt block; the observable symptom is a silent reverb (peak 0), which is what the `peak` assertions catch.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=1, BLOCKED: it
runs `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...` and the bunny-guard refuses it
("not allowed in a Bunny lane", log `gates-1.log`). I did not work around it. The gate table is therefore
not produced; new code is two small functions (CCN <= 3 each) and the test file grew by about 110 lines
(it was well under 500 before; not measured by the gate).

## Delegation

Haiku ran the green build/test, and twice the full revert/rebuild/test/restore sequence (steps 4b), each
reported with exit codes that I checked against the logs (`test-red-1.log`, `test-red-2.log`,
`test-green-2.log`). I wrote the fix, tests and this report.

## Other findings

- The first RED run showed that `aNonFiniteImpulseSampleIsDropped` with only a finiteness check passes without
  the fix (the chain sanitises output), so the finiteness check alone is a weak oracle for kernel bugs.

## Self-check

- Test fails reverted / passes fixed: reverted EXIT=8 (`test-red-2.log`, both new tests FAIL), fixed EXIT=0 (`test-green-3.log`); see the table above.
- Deterministic: the test writes its own one-frame float WAV (fixed values 1e-40 and NaN/0.5), loads it through `ConvolutionReverbEffect::loadImpulse`, and drives the chain synchronously on the test thread (`EffectChain::processAudioBuffer`) for a fixed number of periods; no timing, sleeps or threads.
- Cause and siblings: `normalise()` has a single caller, `buildKernel` (ConvolutionReverb.cpp, the `normalise(&left, &right)` call after `channelOf`), which serves both the file path and the rate-change rebuild; the generated hall (`generatedHall`) goes through the same function and is finite, so it is unchanged. The `ConvolutionKernel` constructor takes the already-normalised vectors and needed no change.
- No collateral damage: for finite, ordinary impulses the gain is the same double value, and each sample is now `float(x * gain)` instead of `x * float(gain)`, which differs at most by float rounding. No saved-data format, limit or check was added; the only behaviour change is that NaN/inf samples (previously poisoning the kernel) become 0. `normalise` runs on the control thread only; nothing changed on the audio thread.
- Not ALREADY-FIXED / FALSE-POSITIVE: verdict is FIXED.
- Gate: `feature_check.py` could not run (bunny-guard refuses its internal `git checkout --detach`, `gates-1.log`); reported above, not worked around.

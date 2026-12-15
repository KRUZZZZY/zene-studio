FIXED

# cluster new-p16-340 - external sidechain bypasses the mid/side detector conversion

## Verdict: REAL

`plugins/Compressor/Compressor.cpp` `processImpl()`: with Mid/Side on, the internal detector reads `s`, which is converted to mid/side (`(l+r)*0.5`, `l-r`) before the detector loop, and gain 0/1 is applied to the mid/side channels (then converted back). The external branch fed the detector `sc0[f]` / `sc1[f]` raw left/right instead (old lines 339-345). Detector 0/1 therefore were not the channels receiving gain 0/1: a dual-mono key (no side content) drove the side detector as loud as the mid one and compressed the side channel (and a side-only key compressed the mid channel).

## Fix (at the cause)

- `plugins/Compressor/Compressor.h`: declares `std::array<float, 2> externalKey(float left, float right, bool midside)`.
- `plugins/Compressor/Compressor.cpp`: `externalKey()` applies the per-channel tilt (same filter state as before; the tilt stays on left/right, before the transform, as for the internal signal) and then the same mid/side formula as the channel signal. `processImpl()` computes `key` once per frame and the detector loop reads `key[i]`. Left/right mode returns `{left, right}`: identical to the old behaviour. No allocation, lock or log on the audio thread (a `std::array` on the stack).
- Not changed (by design / outside the bug): the internal detector also applies Input Balance after the transform; the external key never did, and still does not.
- Siblings checked: only `Compressor.cpp` has this external-key branch. `plugins/Gate`, `Vocoder`, `Receiver` read `sidechainBuffer()` but have no mid/side mode. `tests/reference/Compressor/*` is a frozen upstream reference copy, not touched.

## Regression test

`tests/src/plugins/CompressorExternalSidechainMidSideTest.cpp` (new, registered in tests/CMakeLists.txt, not on Windows because it dlopen()s the compressor module, like PhaseDSidechainTest; no QSKIP). It loads the real compressor module, puts it in an `EffectChain`, hands the chain a sidechain buffer and runs constant signals with stereo link off, so it is exact and has no clock, sleep or thread:
- `aDualMonoKeyDoesNotCompressTheSideChannel`: program L=0.5/R=-0.5 (side only), key 0.5/0.5; expects left 0.4995 (uncompressed).
- `aSideOnlyKeyDoesNotCompressTheMidChannel`: program 0.5/0.5 (mid only), key 0.5/-0.5; expects left 0.4995.
- `leftRightModeStillKeysEachChannel`: Mid/Side off, dual-mono key still compresses (passes with and without the fix: guards the unchanged path).

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-340.r1/logs)

- RED (final test, fix absent): `cmake --build build --target CompressorExternalSidechainMidSideTest -j4` EXIT=0 (red-build-3.log); `cd build/tests && ctest -R CompressorExternalSidechainMidSideTest --output-on-failure` EXIT=8 (red-test-3.log): two FAIL! `left 0.108271, expected 0.4995`, guard test PASS.
  (Two earlier runs, red-test-1/2.log, were test-harness mistakes of mine - the effect was not processing, then a null interleaved buffer - fixed in the test before the fix existed.)
- GREEN: `cmake --build build --target compressor CompressorExternalSidechainMidSideTest CompressorVisualizerTest -j4` EXIT=0 (green-build-1.log); `ctest -R "CompressorExternalSidechainMidSideTest|CompressorVisualizerTest"` EXIT=0, 2/2 passed (green-test-2.log). (green-test-1.log used the pattern `Compressor`, which also matched SfzCompressorStereoLinkTest, a test whose binary is not built in this tree: "Not Run", EXIT=8, unrelated.)
- Family: `cmake --build build --target PhaseDSidechainTest -j4` EXIT=0; `ctest -R PhaseDSidechainTest` EXIT=0 (phased-build-1.log, phased-test-1.log): the sidechain tilt cases still pass.
- 4b: `git diff -- plugins/Compressor > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (rev-build-1.log); `ctest -R CompressorExternalSidechainMidSideTest` EXIT=8, same two FAIL! lines (rev-test-1.log). `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (reapply-build-1.log); ctest EXIT=0 (reapply-test-1.log).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0 (gates-2.log):
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item in your files), file-length (no new item in your files). RESULT: PASS. (gates-1.log failed fork-sources/all-sources-reproduce only because the new test was not yet staged.)
- `submit_check.py` EXIT=0, RESULT: PASS (submit-1.log).

## Realtime / save compatibility

No new audio-thread allocation, lock, wait or log. No saved parameter changes; old projects load as before (only the detector input of an external-sidechain compressor in Mid/Side mode changes, which is the bug).

## Self-check

- Red/green: with `fix.patch` (Compressor.cpp/.h) reverted, `ctest -R CompressorExternalSidechainMidSideTest` EXIT=8 with `left 0.108271, expected 0.4995` twice (rev-test-1.log); with it applied EXIT=0 (reapply-test-1.log). The red run is a behaviour failure, not a build break: the test only uses code present on the branch base (EffectChain, Effect::instantiate, restoreState XML).
- Deterministic: constant program and key signals, a fixed 12 blocks of 256 frames, stereo link off; no clock, sleep, thread or random input. The seam is the chain's own sidechain argument (`EffectChain::processAudioBuffer(buffer, &sidechain)`).
- Cause and completeness: the cause is the detector input of the external branch (Compressor.cpp `processImpl`), fixed in one place (`externalKey()`); left/right mode, the internal path, tilt filter state per channel and the key filter are unchanged. Siblings (Gate, Vocoder, Receiver) have no mid/side mode; `tests/reference/Compressor` is a frozen reference copy.
- Collateral: no saved parameter or file format touched; Mid/Side off gives the exact old detector input; the tilt is still applied once per channel before the key filter. No limit or check added.
- Verdict is FIXED, not ALREADY-FIXED / FALSE-POSITIVE.

## Other findings

- The internal detector applies Input Balance after the mid/side transform; the external key has never applied it (left as is: a separate behaviour, not in this finding).
- SfzCompressorStereoLinkTest is registered but its binary is not built in this tree (ctest "Not Run"); unrelated to this change.

Delegation: Haiku was unavailable (plan limit). DeepSeek was asked to build and run the RED test; it reported "No rule to make target" (the new test target was not configured yet; it correctly did not reconfigure) and could not write to the log folder, so I did all builds, runs and the fix myself.

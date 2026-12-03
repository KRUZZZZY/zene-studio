FIXED

# cluster 3145 - TPDF dither erased by the truncating quantizer

## Verdict: REAL, in one of two paths

The finding says the export adds sub-LSB dither and then a truncating quantizer discards it.

- **Stereo `AudioFileWave::writeBuffer`, 16-bit: already fixed on this branch.**
  `src/core/audio/AudioFileWave.cpp:63-95` (`sampleRoundedToS16`, `convertDitheredToS16`) rounds to
  nearest, and `writeBuffer` calls it for the dithered case (`AudioFileWave.cpp:221`). The documented
  reason is in the comment at `:63-73`. The 24-bit path goes through libsndfile's float to int
  conversion, which is not the truncating `convertToS16`.
- **Interleaved `AudioFileWave::writeInterleaved` (the surround / N-channel writer, `:262`): still buggy.**
  It dithers the whole interleaved array (`:269`) and then quantised with
  `static_cast<int_sample_t>(clip(x) * OUTPUT_SAMPLE_MULTIPLIER)`, which truncates toward zero.
  Evidence (RED log `test-7-red.log`): digital silence gave 0 non-zero samples out of 16384,
  and a constant +0.3 LSB input averaged 0.0444 LSB (truncation predicts P(d >= 0.7) = 0.045)
  instead of 0.3.

## Fix

`src/core/audio/AudioFileWave.cpp`: the unshaped interleaved 16-bit path now rounds (via the existing
`sampleRoundedToS16`) when a dither is applied, through a small helper `quantisePlain16`.
The undithered path keeps its truncation, so default exports stay byte-identical. The noise-shaped path
is untouched. No header changed, nothing on the audio thread (this is the offline export writer),
no control command added.

## Regression test

`tests/src/core/ExportWavDitherTest.cpp`, `theInterleavedWriterKeepsTheDitherAtSilenceAndSubLsbLevels`.
It writes 8192 stereo frames of silence and of +0.3 LSB through `writeInterleaved` with TPDF on, reads the
WAV back and requires: more than 1/8 of the silent samples non-zero (rounding gives about 25%), the silent
mean near 0, the +0.3 LSB mean within 0.05 of 0.3, and bytes identical to the `writeBuffer` path for the
same input (same seed, same draw order). Deterministic: fixed seed, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3145.r1/logs)

Final code (after the helper refactor); the red/green runs were executed by the Haiku assistant and I
checked the exit codes in its report and the evidence lines it quoted.

| Step | Command | EXIT |
|---|---|---|
| GREEN build | `cmake --build build --target zene ExportWavDitherTest ExportDitherTest ExportNoiseShaperTest ExportWavWriteErrorTest -j4 > build-6-green.log 2>&1` | 0 |
| GREEN family | `cd build/tests && ctest -R 'ExportWavDitherTest\|ExportDitherTest\|ExportNoiseShaperTest\|ExportWavWriteErrorTest' --output-on-failure > test-6-green.log 2>&1` | 0 (4/4 passed) |
| 4b revert fix | `git apply -R fix.patch` (fix.patch = `git diff -- src/core/audio/AudioFileWave.cpp`) | 0 |
| RED build | `cmake --build build --target zene ExportWavDitherTest -j4 > build-7-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R ExportWavDitherTest --output-on-failure > test-7-red.log 2>&1` | 8 (the new test fails: 0 non-zero at silence, mean 0.0444) |
| reapply | `git apply fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene ExportWavDitherTest -j4 > build-8-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R ExportWavDitherTest --output-on-failure > test-8-green.log 2>&1` | 0 |

Earlier, with the first form of the fix (inline branches, before the refactor to `quantisePlain16`), the new test
failed on its own threshold (`nonZero > size/4`, which equals the expected mean and so was a coin flip: 4053 vs 4096).
That was a wrong threshold in my new test, not a product failure; it is now `size/8`. No existing test was changed.

## Gates

`python3 .../feature_check.py <worktree>` could not run: its baseline step runs a `git checkout` that the
bunny-guard refuses (`feature-check` exit 1, `gate-1.log`). I did not work around it. I ran the gate scripts
directly instead (logs `gate-<name>.log`): fork-sources 0, all-sources-reproduce 0, no-upstream-regression 0,
check-namespace 0, no-tautology 0, doc-figures 0, file-length `--check` 0.
The complexity gate exited 2 because `lizard` is not installed on this machine (`gate-complexity.log`), so it is
**unverified**. By hand, the helper `quantisePlain16` has CCN 2, and the ternary in `writeInterleaved` replaces
a ternary, so that function's complexity did not grow. The base comparison for the two ratchet gates was not run.

Registration: `src/core/audio/AudioFileWave.cpp` is already in `tests/upstream-modifications.txt` (its entry covers
`writeInterleaved()`'s dither and 16-bit quantisation); `ExportWavDitherTest.cpp` is already registered. No new file.

## Not verified

- TSan does not run on this machine. The export writer runs offline on the render thread and the change adds no
  shared state.
- The surround (more than 2 channel) case was exercised only through a 2-channel device; the code path
  (`writeInterleaved`) is the same, and the sample loop does not depend on the channel count.

## Other findings

- `ExportNoiseShaper::quantise16` and `sampleRoundedToS16` round with `std::lround` (half away from zero), which is a
  slight asymmetry at exact halves; the finding's "symmetric round-to-nearest" is met, and I changed nothing there.
- `tests/src/core/ExportWavDitherTest.cpp` was already over 500 lines before this change.

Delegation: Haiku ran every build and ctest (RED, GREEN, the revert/reapply proof and the final rerun); I wrote the
test, the fix and this report, read the diffs and checked the exit codes and evidence lines it reported.

## Self-check

- **Red/green:** with `fix.patch` reverted the new test fails, `ctest -R ExportWavDitherTest` EXIT=8 (`test-7-red.log`: 0 non-zero
  samples at silence, +0.3 LSB mean 0.0444); with the fix applied EXIT=0 (`test-8-green.log`), and the 4-test export family EXIT=0 (`test-6-green.log`).
- **Deterministic:** fixed splitmix64 seed (`ExportDither::DefaultSeed`), constant inputs, a fresh device per write, no clock, sleep or thread.
  The expected statistics (25% non-zero, mean 0.3) have thresholds well clear of the measured values (4096 expected vs 4053 observed
  under the 1/8 threshold of 2048; mean 0.2994 vs a 0.05 tolerance).
- **Complete / siblings:** every 16-bit dither quantiser was checked. `writeBuffer` rounds (`AudioFileWave.cpp:63-95`, `:221`), the noise
  shaper rounds (`ExportNoiseShaper.cpp:78`), 24-bit goes through libsndfile's float path, and `writeInterleaved` was the only truncating
  dithered path; it now rounds, and the byte-for-byte equality with the `writeBuffer` path is asserted by the test. The undithered
  `convertToS16` and the undithered interleaved branch still truncate, on purpose (byte-identical default exports).
- **No collateral damage:** the change is reached only when a dither is requested (off by default) and the shaper is not in use. No saved
  data, project format, header, command or limit is touched.
- **Verdict type:** FIXED, not ALREADY-FIXED / FALSE-POSITIVE; the already-fixed `writeBuffer` part is cited above with file:line.
- **Open item:** `feature_check.py` cannot complete here (guard refuses its baseline `git checkout`; `lizard` missing for the complexity gate),
  so `submit_check`'s "gates" row is FAIL for that environmental reason. Individual gates run directly are listed under "Gates".

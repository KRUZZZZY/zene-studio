FIXED

# Cluster 1420: anti-phase stereo analysed as silence

## Decision: REAL

- `src/core/ImportDetection.cpp` (`monoMix`, before the fix) computed `0.5 * (left + right)` per frame. With
  `right = -left` that is exactly 0, so `estimateTempo` and `estimateKey` received silence and refused.
- Callers that share the function and get the fix with it: `ImportDetection.cpp` (`analyseAudioFile`),
  `BrowserFeatures.cpp`, `ClipTransients.cpp`, `ControlCommandsAudioAnalysis.cpp`, `ControlCommandsBrowserMedia.cpp`.

## Fix

`src/core/ImportDetection.cpp`: `monoMix` now asks `cancelsWhenAveraged()` once for the whole block. If the mid energy
`(L+R)^2` is under 1% of the side energy `(L-R)^2`, it mixes `0.5 * (L - R)` instead. The decision is per block, not per
frame, so two signals are never spliced. Tempo and key do not depend on polarity. In-phase, centre and one-sided stereo
keep `0.5 * (L + R)` exactly (mid is at least as large as side there), so ordinary files give the same numbers as before.
`include/ImportDetection.h`: doc comment only. No audio-thread code, no commands, no save-format change.

## Regression test

`tests/src/core/ImportDetectionTest.cpp`:
- `anAntiPhaseStereoFileIsNotAnalysedAsSilence`: a 128 BPM click track with `right = -left`, through `monoMix` and
  `estimateTempo`. It asserts a non-silent peak and a tempo within 0.5 BPM of 128.
- `ordinaryStereoKeepsTheAverageMix`: in-phase and one-sided frames still give `0.5 * (L + R)`.

Both use `monoMix`, which exists on the base, so the red run fails on its assertion and not on a build error.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/1420.r1/logs)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only, no fix) | `cmake --build build --target ImportDetectionTest -j4` | 0 | build-red.log |
| RED run | `ctest -R ImportDetectionTest --output-on-failure` (build/tests) | 8 | test-red.log: `FAIL! anAntiPhaseStereoFileIsNotAnalysedAsSilence 'peakOf(mono) > 0.1f' returned FALSE`, `Totals: 18 passed, 1 failed` |
| GREEN build | same target | 0 | build-green.log |
| GREEN run | same ctest | 0 | test-green.log |
| 4b revert | `git diff -- src/core/ImportDetection.cpp include/ImportDetection.h > .../fix.patch && git apply -R .../fix.patch` | 0 | fix.patch |
| 4b revert build | `cmake --build build --target ImportDetectionTest -j4` | 0 | build-revert.log |
| 4b revert run | `ctest -R ImportDetectionTest --output-on-failure` | 8 | test-revert.log: same slot fails, `Totals: 18 passed, 1 failed` |
| 4b re-apply | `git apply .../fix.patch` | 0 | |
| 4b re-apply build | same target | 0 | build-restore.log |
| 4b re-apply run | same ctest | 0 | test-restore.log |
| Callers' tests | `cmake --build build --target zene LoopImportWarpTest AudioAnalysisTest BrowserPreviewWindowTest BrowserFeaturesWindowTest SampleClipTransientRepeatTest SampleClipTransientRepeatSafetyTest SampleDecoderShortReadTest ImportDetectionTest -j4` | 0 | build-dep.log |
| Callers' tests | `ctest -R "^(LoopImportWarpTest\|AudioAnalysisTest\|BrowserPreviewWindowTest\|BrowserFeaturesWindowTest\|SampleClipTransientRepeatTest\|SampleClipTransientRepeatSafetyTest\|SampleDecoderShortReadTest\|ImportDetectionTest\|ControlDetectCommands\|ControlLoopImportWarp\|ControlTransientRepeatTranscript)$"` | 0 | test-dep.log: 100% passed out of 11 |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | gates-1.log: RESULT PASS (8 PASS) |

Gate table (gates-1.log): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity, file-length all PASS.

## Limits (unverified)

- The 1% threshold is a design choice, not measured on a music corpus. A near-anti-phase file between 1% and
  100% mid/side energy ratio still gets the plain average, which is the pre-existing behaviour.
- Partially anti-phase content inside an otherwise in-phase file is not rescued (the decision is per block).
- Local TSan does not run on this box; nothing here touches threads.

## Other findings

None.

Delegation: Haiku ran the red build/test, the green build/test with the revert-and-restore proof, and the build and
ctest run for the other callers' tests. I read the diffs and checked the logs and exit codes against the report.

## Self-check

- Red/green: with the product diff reverted (`git apply -R fix.patch`), `ctest -R ImportDetectionTest` exits 8 and
  fails `anAntiPhaseStereoFileIsNotAnalysedAsSilence` (test-revert.log); with the fix re-applied it exits 0
  (test-restore.log). The first red run, before the fix existed, also exited 8 (test-red.log).
- Deterministic: the input is a synthesised click track and fixed `SampleFrame` values fed to `monoMix` and
  `estimateTempo`. No clocks, sleeps, threads or files.
- Complete: all five `monoMix` callers (listed above) share the one function; their tests (LoopImportWarpTest,
  AudioAnalysisTest, BrowserPreviewWindowTest, BrowserFeaturesWindowTest, SampleClipTransientRepeat*Test,
  SampleDecoderShortReadTest, ControlDetectCommands, ControlLoopImportWarp, ControlTransientRepeatTranscript) pass
  (test-dep.log, 11 of 11).
- No collateral damage: nothing is saved or loaded by this function, and no limit was added. Files that are not
  anti-phase take the old arithmetic path and give identical values (`ordinaryStereoKeepsTheAverageMix`).
- Verdict is FIXED, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.

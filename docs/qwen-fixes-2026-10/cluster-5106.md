ALREADY-FIXED

# Cluster 5106: "Analysis allocates a mono copy of the entire decoded file"

## Verdict

The finding says `analyseAudioFile` mixes the whole decoded file to mono before the analysis
bound is applied. On this branch that is no longer true: the mono mix is limited to the
bound. No product code was changed.

## Evidence (file:line, read this session)

- `src/core/ImportDetection.cpp:140-142`: `bound` is clamped to [1, MaxAnalysisSeconds] before decoding.
- `src/core/ImportDetection.cpp:159-162`: `analysed = min(frames.size(), bound * sampleRate)`, then
  `monoMix(frames.data(), analysed)`. The comment there reads "Only the bounded prefix is mixed ... a copy of the
  whole file would scale with its length rather than with the bound". The mono vector is therefore sized by
  the bound, not by the file.
- `src/core/ImportDetection.cpp:103-108`: `monoMix` allocates exactly `count` floats, where `count` is `analysed`.
- `src/core/ImportDetection.cpp:85-93`: with `AnalysisDecode::PrefixOnly` (the import preflight path) the
  decode itself is `SampleDecoder::decodeLimited(path, bound)`, so no full buffer exists either.
- History: `git log -S"Only the bounded prefix is mixed" -- src/core/ImportDetection.cpp` finds commit
  57980beef4 ("0.5.0 round 6 ..."), which added the bound (and the `<cmath>` include for the NaN-safe clamp).
- Callers checked with fff (`analyseAudioFile`): ControlCommandsDetect.cpp:119, ControlCommandsDetectApply.cpp:114,
  LoopImportWarp.cpp:127 all go through the same function; the fix is in the one place.

No regression test was added or run: the finding is already fixed and I did not change product code, so there is
no red/green pair. I did not build or run tests for this verdict (unverified: runtime behaviour; the verdict
rests on reading the code above).

## Commands run

- `git log --oneline -S"Only the bounded prefix is mixed" -- src/core/ImportDetection.cpp` EXIT=0 (output: 57980beef4)

## Other findings

- With `AnalysisDecode::Whole` (the default), `decodeForAnalysis` calls `SampleDecoder::decode(path)`
  (ImportDetection.cpp:94), which still decodes the entire file into memory. That is the decoded buffer, not the mono
  copy this finding names, and I did not change it.

Delegation: none. Haiku was unavailable this session, and the verdict needed only a code read.

## Self-check

- Regression test fails without the fix / passes with it: not applicable. The verdict is ALREADY-FIXED; I changed no
  product code, so there is no revert to run and no exit-code pair. The proof is the code reference below.
- Determinism: no test added, so nothing timing-dependent.
- Fix at the cause and complete: the one mono mix is `src/core/ImportDetection.cpp:161-162`, bounded by `bound * sampleRate`.
  All three callers (ControlCommandsDetect.cpp:119, ControlCommandsDetectApply.cpp:114, LoopImportWarp.cpp:127)
  use `analyseAudioFile`, so they share it. `monoMix` (ImportDetection.cpp:103) has no other caller in the search I ran
  (`monoMix` matched only ImportDetection.cpp).
- Collateral damage: none, no change made.
- ALREADY-FIXED evidence: `src/core/ImportDetection.cpp:159-162` (`analysed = min(frames.size(), bound*sampleRate)`;
  `monoMix(frames.data(), analysed)`), added in commit 57980beef4.

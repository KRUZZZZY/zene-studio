FIXED

# cluster new-p14-270 - long Ogg files and the decoder's frame counts

## Verdict: REAL (the named `totalSamplesRead` is gone, but the narrowing remains)

Evidence, `src/core/SampleDecoder.cpp` before the fix:
- `totalSamplesRead` no longer exists (removed by cluster new-p14-269, which rebuilt the Ogg loop to
  push `SampleFrame`s into a `std::vector`), so the overflowing counter is already fixed.
- The same defect survived in the request: `decodeSampleOggVorbis` (line ~236) called
  `oggReadFloat(&vorbisFile, &output, static_cast<std::size_t>(numSamples))`, where `numSamples` is
  `ov_pcm_total()` (the WHOLE file's frame count, `ogg_int64_t`), and `oggReadFloat` (line ~109)
  forwarded it as `ov_read_float(file, output, length, nullptr)`. `ov_read_float`'s count is an `int`
  (`vorbisfile.h`: `long ov_read_float(OggVorbis_File *vf, float ***pcm_channels, int samples, ...)`),
  so a file with more than INT_MAX frames narrows to a wrong or negative request.

## Fix
`src/core/SampleDecoder.cpp`: `oggReadFloat` now takes a 64-bit `length` and clamps it to
`MaxOggReadFrames` (4096) before the `int` conversion, so every request is a bounded chunk. The loop
already accumulates into a `std::vector` and walks `long samplesRead` per call, so there is no
narrow counter left. libvorbisfile returns at most one decoded block per call, so decoded output is
unchanged for every file. `include/SampleDecoder.h` gets a LMMS_TESTING-only seam
(`resetOggLargestReadRequestForTesting` / `oggLargestReadRequestForTesting`) that records the largest
request. Both files were already listed in `tests/upstream-modifications.txt` (lines 951/5032/5033).
Not on the audio thread (sample loading); no commands added.

## Regression test
`tests/src/core/SampleDecoderOggChannelTest.cpp::oggReadRequestsAreBounded` (existing test target):
decodes a 2 s stereo Ogg and requires the largest `ov_read_float` request to be <= 4096 and the full
length to come back. A file over INT_MAX frames cannot be built in a test, so the test pins the
property that prevents the narrowing (request never scales with file length). Deterministic: no timing.
Unverified: no real >2^31-frame decode was run.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-270.r1/logs)
| Step | Command | EXIT |
|---|---|---|
| RED build (seam + test, no clamp) | `cmake --build build --target zene SampleDecoderOggChannelTest -j4` (build-1-red.log) | 0 |
| RED test | `cd build/tests && ctest -R '^SampleDecoderOggChannelTest$' --output-on-failure` (test-1-red.log) | 8 - `FAIL! oggReadRequestsAreBounded 'largest <= 4096' returned FALSE` |
| GREEN build | same build (build-2-green.log) | 0 |
| GREEN test | same ctest (test-2-green.log) | 0 - 100% passed |
| Reverse fix | `git diff -- src/core/SampleDecoder.cpp > fix.patch && git apply -R fix.patch` | 0 |
| Reversed build / test | build-3-reversed.log / test-3-reversed.log | 0 / 8 - same FAIL! line, 4 pass 1 fail |
| Re-apply | `git apply fix.patch` | 0 |
| Re-applied build / test | build-4-reapplied.log / test-4-reapplied.log | 0 / 0 - 100% passed |
| Family | `ctest -R 'SampleDecoder\|ImportDetection\|BrowserFeatures'` (test-5-family.log) | 8 - SampleDecoderOggChannelTest, SampleDecoderOggStateTest, SampleDecoderLimitTest Passed; ImportDetectionTest, BrowserFeaturesWindowTest, SampleDecoderShortReadTest "Not Run" (executables not built, not failures) |
| Gate | `python3 .../feature_check.py <worktree>` (gate-1.log) | 1 - BLOCKED, see below |

The red state is the committed test + seam (commit "red state"); the fix is the second commit, so
`fix.patch` is exactly the clamp.

## Gate: BLOCKED
`feature_check.py` exits 1 before printing a table: it runs `git -C .../gate-baselines/tree checkout
-q --detach 23cd3568d9...`, and the lane guard refuses it: `bunny-guard: 'git -C ... checkout -q --detach ...'
is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`. I did not work around it. Not verified:
complexity, file length (my change adds no function above CCN 10 and no new file), registration gate
(checked by hand: both changed files are already in upstream-modifications.txt).

## Other findings
- `decodeSampleSF` allocates `channels * frames` floats for the whole file (line ~144) and
  `src_short_to_float_array`/DS paths use `int` frame counts; not touched here.

Delegation: Haiku ran the RED build/test, and the GREEN, reversal (4b), re-apply and family runs.

## Self-check
- Red/green: with the clamp reverted (`git apply -R fix.patch`), `ctest -R '^SampleDecoderOggChannelTest$'` EXIT=8 (test-3-reversed.log, `FAIL! oggReadRequestsAreBounded`); with it, EXIT=0 (test-4-reapplied.log).
- Deterministic: no timing or threads. The test decodes a fixture it writes itself and reads the LMMS_TESTING seam `SampleDecoder::oggLargestReadRequestForTesting()`, a plain recorded maximum.
- Complete: `ov_read_float` is called from exactly one place in `src/` (`oggReadFloat`, found with an fff grep for `ov_read_float`; the other hits are the bundled Carla/JUCE copy, unrelated), and `oggReadFloat` has one caller (`decodeSampleOggVorbis`). `decodeLimited` goes through the same decoders. The result vector and `long samplesRead` were already wide, so no narrow counter remains. Gap: the gate run is blocked (see above) and no real >INT_MAX-frame file was decoded.
- No collateral damage: ov_read_float returns at most one block per call, so capping the request at 4096 frames changes neither the decoded frames nor the file formats read; no saved data or project format is involved, and no caller legitimately needs a larger request.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE: the named counter was already gone, the int narrowing was not (evidence above).

## Round 2 (reviewer: "WEAKENING ... added QSKIP")
`oggReadRequestsAreBounded` no longer skips: its fixture write is now
`QVERIFY2(writeStereoLevels(file, Ogg, Rate * 2), "the Ogg Vorbis fixture is written")`, so a
libsndfile that cannot write Ogg fails the test instead of skipping it. The two older tests in the
file keep their pre-existing QSKIP, untouched. Product code is unchanged since the round-1 fix commit.
Logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-270.r2/logs. Patch = `git diff bfd29d42d3 ee35ebab93 -- src/core/SampleDecoder.cpp` (the clamp only).

| Step | Command | EXIT |
|---|---|---|
| GREEN build | `cmake --build build --target zene SampleDecoderOggChannelTest -j4` (build-1-green.log) | 0 |
| GREEN test | `cd build/tests && ctest -R '^SampleDecoderOggChannelTest$' --output-on-failure` (test-1-green.log) | 0 |
| Reverse fix | `git apply -R fix.patch` | 0 |
| Reversed build / test | build-2-reversed.log / test-2-reversed.log | 0 / 8 - `FAIL! oggReadRequestsAreBounded 'largest <= 4096' returned FALSE`, `Totals: 4 passed, 1 failed, 0 skipped` |
| Re-apply | `git apply fix.patch` | 0 |
| Re-applied build / test | build-3-reapplied.log / test-3-reapplied.log | 0 / 0; `git status` clean afterwards |
| Gate | `feature_check.py <worktree>` (gate-1.log) | 1 - BLOCKED again by the same bunny-guard refusal of `git checkout --detach` in gate-baselines; not worked around |

Delegation (round 2): Haiku ran the green, reversal and re-apply builds and tests.

FIXED

Cluster 4149 — the 24-bit dither test hid the dither when reading the file back.

Verdict: REAL (test defect; product code was already correct). Fixed by reading the
24-bit files back at 24-bit precision.

Evidence
- Product path (correct, unchanged): `src/core/audio/AudioFileWave.cpp:51-61`
  `ditherBitsFor` returns 24 for `Depth24Bit`; `src/core/audio/AudioFileWave.cpp:185-203`
  applies `m_dither.ditherInterleaved(..., ditherBits)` to the float buffer before
  `sf_writef_float` quantises it to PCM_24. TPDF LSB at 24-bit is
  `1/8388607` (`src/core/ExportDither.cpp:76`), offset in [-1,+1) LSB
  (`src/core/ExportDither.cpp:88-97`).
- Buggy test (old `tests/src/core/ExportWavDitherTest.cpp:376-377`): compared
  `readWavS16(off) != readWavS16(on)` for 24-bit files. `readWavS16` uses
  `sf_read_short`, i.e. it converts 24-bit samples down to 16-bit first.
- Probe (run-2-probe.log, temporary diagnostics, same files/assertion): the signal
  `lowLevelSine(1024, 3.0, 0.4)` peaks at 0.4 of a 16-bit count ≈ 102 counts at
  24-bit (S32 off maxAbs 26368 = 103 LSB24 units), while the dither moves a sample
  by at most 1 LSB24. Read as shorts: only 1 of 2048 samples differs (the old
  assertion passed on this machine by that single borderline sample; a converter
  truncating toward zero reads both files as all zeros and fails spuriously).
  Read as ints (`sf_read_int`): 688 of 2048 samples differ, max |delta| 256
  (= exactly 1 LSB24 in the left-justified int domain).
- Fix: `tests/src/core/ExportWavDitherTest.cpp:380` now reads both 24-bit files
  with the new `readWavS32` helper (`:699`, `sf_read_int`), asserts the sizes,
  requires `differing > 0` and `maxDelta <= 512` (2 LSB24), and logs both via
  `evidence(...)`. The 32-bit-float half of the test is unchanged.
- Sibling checked and strengthened: `noiseShapedIsReproducibleDistinctAndFallsBackAt24Bit`
  (`:450`) already compared 24-bit renders as raw bytes, but its TPDF-vs-shaped
  equality could pass vacuously on two undithered files; it now also requires
  the 24-bit TPDF bytes to differ from an undithered 24-bit render (`:468-472`).
  Other `readWavS16` uses are at native 16-bit depth (16-bit WAV/FLAC tests) and
  `SurroundExportTest` checks header bits only, so no other site has this masking.

Commands and EXIT codes (logs in .../runs/4149.r1/logs/)
- `cmake --build build --target ExportWavDitherTest -j4` (original) EXIT=0 (build-1.log);
  `ctest -R ExportWavDitherTest --output-on-failure` from build/tests EXIT=0
  (test-1-red-original.log) — passed by the single borderline S16 sample probed below.
- Probe build EXIT=0 (build-2-probe.log); `./ExportWavDitherTest theDitherReachesThe24BitPathAndNotTheFloatPath`
  EXIT=0 (run-2-probe.log): S16 differing=1, S32 differing=688, S32 maxDelta=256.
- `cmake --build build --target ExportWavDitherTest -j4` EXIT=0 (build-3-green.log);
  `ctest -R ExportWavDitherTest --output-on-failure` EXIT=0 (test-3-green.log).
- RED (test catches a missing 24-bit dither): temporarily set
  `ditherBitsFor(Depth24Bit)` to 0 in AudioFileWave.cpp, saved as break24.patch
  (`git diff -- src/core/audio/AudioFileWave.cpp > .../logs/break24.patch` EXIT=0);
  rebuild EXIT=0 (build-4-red-broken24.log);
  `ctest -R ExportWavDitherTest --output-on-failure` EXIT=8 (test-4-red-broken24.log):
  "24-bit samples differing … 0", FAIL differing>0 and FAIL the new sibling
  TPDF-vs-undithered byte assertion. Restored with
  `git apply -R .../logs/break24.patch` EXIT=0 (product diff empty afterwards;
  only the test file differs).
- Restored build `cmake --build build --target ExportWavDitherTest zene -j4` EXIT=0
  (build-5-restored.log); `cmake --build build --target ExportDitherTest -j4` EXIT=0
  (build-6-dither.log); `ctest -R Dither --output-on-failure` EXIT=0, 2/2 passed
  (test-5-green-family.log).
- Final rebuild after a comment wording fix EXIT=0 (build-7-final.log);
  `ctest -R ExportWavDitherTest --output-on-failure` EXIT=0 (test-7-final-green.log).
- `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS
  (feature-check-1.log; re-run by submit_check).
- First committed version failed file-length (509 code lines, feature-check-2.log
  EXIT=1): the additions pushed this already-large test file over the 500-code-line
  ratchet. Compacted the new statements (no logic change, baseline untouched):
  `bash tests/file-length-gate.sh --check` EXIT=0 (filelength-1.log),
  rebuild EXIT=0 (build-8-compact.log), `ctest -R ExportWavDitherTest` EXIT=0
  (test-8-compact-green.log), and feature_check re-run EXIT=0 PASS
  (feature-check-3.log).

Note on RED semantics: this finding is a defect in the test, not in product code,
so there is no product hunk to revert. The regression proof is therefore the
broken-product run above: the fixed test fails (EXIT=8) when the 24-bit dither
does not reach the bytes, and passes (EXIT=0) when it does. The old assertion's
fragility is proven by the probe counts (1 vs 688 differing samples).

Test matrix
- Normal path: 24-bit off vs on read with sf_read_int — 688/2048 differ, max 1 LSB24 (pass).
- Failure path: 24-bit dither disabled in product (temporary break) — differing=0 (fail, EXIT=8).
- Exhaustion/reconfiguration: no limits added; size QCOMPAREs fail if a read returns
  empty/short; the 32-bit-float half still proves dither does not leak into float output.
- Audio-thread constraints: test-only change; no product, audio-thread, undo or command code touched.
- Platform: sf_read_int is the existing libsndfile read API used beside sf_read_short/
  sf_read_float in the same helper; no Qt-6-only or POSIX-only API added.

## Self-check
- Regression test FAILS with the product change reverted and PASSES with it (exit codes)?
  There is no product change to revert (product was correct); the equivalent proof was run:
  with 24-bit dither temporarily disabled (`ditherBitsFor` → 0, break24.patch) the fixed
  test FAILS, ctest EXIT=8 (test-4-red-broken24.log); restored, it PASSES, EXIT=0
  (test-5-green-family.log, test-7-final-green.log). The old S16 assertion is shown masking
  the effect by the probe: 1/2048 differing as shorts vs 688/2048 as ints (run-2-probe.log).
- Deterministic, no wall-clock/sleeps/races? Yes: fixed-seed splitmix64 dither
  (`include/ExportDither.h:80` DefaultSeed, `src/core/ExportDither.cpp:44-51`), fixed
  sine/LCG-free signal, synchronous file write/read in-process. No sleeps or timing.
- Fix at the cause and complete; every caller/sibling checked? Yes: cause was reading
  24-bit output through a 16-bit conversion. All `readWavS16`/`Depth24Bit` test sites were
  walked (multi_grep over tests/): native-16-bit uses are correct, the noise-shaped
  24-bit byte equality sibling was strengthened against an undithered render, and the
  float32 half is untouched.
- No collateral damage? Test-only diff (`git diff --stat`: 1 test file); no product,
  save-format, project-loading or limit changes, so old projects/render bytes are
  unaffected. The temporary product break used for RED was fully reverted
  (`git apply -R` EXIT=0) and `zene` was rebuilt from the restored tree (EXIT=0).
- ALREADY-FIXED/FALSE-POSITIVE evidence? Not applicable: verdict is FIXED (of the test).
  Product correctness is cited above (AudioFileWave.cpp:51-61,185-203).

## Other findings
- `src/core/audio/AudioFileFlac.cpp:101-121`: the FLAC 24-bit path writes floats with no
  dither at all. This is the documented limitation in `include/ExportDither.h:72-73`
  ("The other file formats (FLAC/OGG/MP3) do not take the dither yet"), not changed here.

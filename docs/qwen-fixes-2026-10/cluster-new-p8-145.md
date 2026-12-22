FIXED

Cluster new-p8-145: true-peak measurement missed the stream's final interpolated samples (`src/core/LufsMeter.cpp`, finding line 446 historically).

## Verdict evidence

REAL, reproduced before fixing. The BS.1770-4 Annex 2 interpolator in
`LufsMeter::updateTruePeak()` is causal: each fed sample reports the four FIR
phases from the twelve samples ending at it, and the phases' weight centres
sit several samples back (taps 5-6 of 12), so the interpolated values that
depend on the last real samples are only computed after later samples arrive.
No end-of-stream flush existed anywhere in the meter or its consumers (searched
`flush`/`finalize`/`flushTruePeak`: no such path in `LufsMeter`,
`LoudnessReport` or `MasteringChain`).

Numerical reproduction (Python simulation of the published coefficients,
float32 samples): 100 ms silence followed by one period `[s, s, -s, -s]`,
`s = sqrt(1/2)`, as the stream's final samples reads sample peak 0.707107
(-3.0103 dB) causally, and 0.950088 (-0.4447 dB) after 12 zero-padding samples
(24 padding samples give the identical value). The in-tree meter agreed:
without the fix `LoudnessReport::truePeakDbtp()` measured -3.0103 dBTP
(log `test-1.log`, line 15).

## Fix

- `include/LufsMeter.h:174` declares `void LufsMeter::flushTruePeak()`;
  `src/core/LufsMeter.cpp:505` implements it: per channel it runs the same FIR
  (`interpolatedPeak()`, extracted from `updateTruePeak()` unchanged in
  arithmetic) over `TruePeakTaps` (12) zero samples on a scratch copy of the
  delay line and folds the largest magnitude into `TruePeakState::flushedPeak`
  (`include/LufsMeter.h:246`), which `truePeakDbtp()` includes
  (`src/core/LufsMeter.cpp:375`). Twelve samples empty the line, so every
  phase still touching a real sample has been reported. Loudness state
  (K-weighting, sub-blocks, gating) is untouched.
- The flush is tentative: `updateTruePeak()` discards `flushedPeak` when the
  next real sample arrives and the delay line was never polluted by the
  virtual padding, so a stream that continues after a flush measures exactly
  as if no flush had happened. Idempotent; `reset()` clears it.
- Offline callers wired:
  - `LoudnessReport` (the render/file report object): its const readings
    `reading()` / `truePeakDbtp()` / `peakToLoudnessRatioDb()`
    (`include/LoudnessReport.h:144,156,158`, meter now `mutable` with the
    reason documented there) and `verdict()` (`src/core/LoudnessReport.cpp:150`)
    flush first. This covers every downstream reader with no change needed in
    them: `ProjectRenderer::reportLoudness()` (reportText/writeSidecar/summary)
    and `meter.measure_file` (verdict + readings).
  - `MasteringChain::feedSignal()` flushes before `meter.read()`
    (`src/core/MasteringChain.cpp:117`), covering `measure()`,
    `trimTruePeak()` (its limiter trim now sees the tail peak) and
    `MasteringJob` metrics.
- Deliberately not flushed: `MasterLoudnessTap`, the live streaming tap. It
  has no end-of-stream; flushing per period would publish a hypothetical
  "stream ended just now" tail (the coefficient simulation shows it
  oscillating by up to ~0.6 dB on a continuing 12 kHz sine). Its contract and
  readings are unchanged (`MeterTapTest` passes).

Realtime: the flush copies a fixed 12-float array on the stack and runs a
bounded loop - no allocation, lock, logging or Qt call. `LoudnessReport`'s
getters are not called on the audio thread in product code (`addBlock()` is,
and it does not flush). No control commands added; no saved/project data or
undo behaviour changes; loudness readings are bit-identical (only the
true-peak tail contribution is new).

## Regression tests (RED first, then GREEN)

New slots, all deterministic (no timing):

- `LoudnessReportTest::theFinalInterpolatedSamplesCountTowardsTruePeak`
  (`tests/src/core/LoudnessReportTest.cpp`): stereo burst above via
  `addBlock`/`reportText`, mono planar sibling via `addPlanarBlock`, and
  read-then-continue consistency against a one-shot report. Expects
  -0.44 dBTP +/- 0.1 (flushed), not the -3.01 dB sample peak.
- `LoudnessReportTest::theMasteringMeasurementCountsTheFinalInterpolatedPeak`:
  same burst through `MasteringChain::measure`.
- `LufsMeterTest::truePeakFlushCountsTheFinalInterpolatedSamples`: causal
  reading == sample peak, flushed == -0.44 dBTP, flush idempotent, one more
  real sample restores the causal reading, reset/empty flush == sentinel.
- `LufsMeterTest::flushingTheTruePeakAllocatesNothing`: allocation probe
  over 64 flush+read iterations == 0.

Commands and EXIT codes (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-145.r1/logs/`):

RED (before fix):
- `cmake --build build --target LoudnessReportTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R LoudnessReportTest --output-on-failure > .../test-1.log 2>&1` (from `build/tests`) -> EXIT=8;
  `theFinalInterpolatedSamplesCountTowardsTruePeak` FAILED: "true peak -3.0103 dBTP, expected about -0.44".

GREEN (after fix):
- `cmake --build build --target LoudnessReportTest LufsMeterTest MasteringTest zene -j4 > .../build-9.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^(LoudnessReportTest|LufsMeterTest|MasteringTest)$' --output-on-failure > .../test-15.log 2>&1` (from `build/tests`) -> EXIT=0 (all passed)
- Siblings, each EXIT=0: `MeterTapTest` (test-7.log), `ControlMeterCommands`
  (test-8.log, after building the `audiofileprocessor` module it requires),
  `MasteringTestSourceMix` (test-9.log).

4b proof (test catches the bug), exact commands:
- `git diff -- include/LufsMeter.h include/LoudnessReport.h src/core/LufsMeter.cpp src/core/LoudnessReport.cpp src/core/MasteringChain.cpp > .../logs/fix.patch` -> DIFF_EXIT=0
- `git apply -R .../logs/fix.patch` -> APPLY_REVERSE_EXIT=0;
  rebuild LoudnessReportTest (`build-8.log`, EXIT=0);
  `ctest -R '^LoudnessReportTest$' ... > .../test-14.log` -> EXIT=8, both new
  slots FAILED with measured -3.0103 dBTP.
- `git apply .../logs/fix.patch` -> APPLY_EXIT=0; rebuild (`build-9.log`,
  EXIT=0); `ctest -R '^LoudnessReportTest$' ... > .../test-11.log` -> EXIT=0,
  and the three-family run (test-15.log) -> EXIT=0.

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` -> EXIT=1:
  file-length FAIL "tests/src/core/MasteringTest.cpp (512)" - my mastering
  slot first lived there and pushed it over the 500-code-line ratchet. Moved
  the slot to `LoudnessReportTest.cpp` (MasteringTest.cpp is unchanged by
  this fix) and re-ran 4b with the moved slot (test-14/test-15 above).
- Same command `> .../gates-2.log` -> EXIT=0, RESULT: PASS (all 8 checks PASS).

## Self-check

- Real bug, not already-fixed/false-positive? REAL: pre-fix meter reported
  exactly the sample peak (-3.0103 dBTP, test-1.log/test-14.log) for a finite
  burst whose zero-padded true peak is -0.44 dBTP; the causal FIR at
  (pre-fix) `src/core/LufsMeter.cpp:471-494` has no flush path.
- Regression test fails without / passes with the fix? Yes: EXIT=8 without
  (test-14.log, both new LoudnessReportTest slots measured -3.0103 dBTP),
  EXIT=0 with (test-15.log); direct-meter slots in `LufsMeterTest` cover
  idempotence, invalidation, reset and zero allocations.
- Deterministic (no wall-clock timing, sleeps or races)? Yes: no seam is
  needed - the injected values are literal fixed sample arrays (4800 silence
  frames then `[s, s, -s, -s]`, `s = sqrt(1/2)`) fed synchronously through
  the public APIs on the test thread.
- Every caller/sibling checked? Offline whole-signal readers all flush:
  LoudnessReport-mediated render report and `meter.measure_file`, and
  `MasteringChain::measure`/`trimTruePeak`/`MasteringJob`. Streaming reader
  `MasterLoudnessTap` intentionally unchanged and still passing
  (`MeterTapTest`, test-7.log); `ControlMeterCommands` passes (test-8.log).
  Planar (mono) path covered by the new test; loudness values unchanged
  (existing EBU-case tests pass unchanged).
- Collateral damage? None found: `LufsMeterTest`, `LoudnessReportTest`,
  `MasteringTest`, `MasteringTestSourceMix` all pass; flush only adds the
  tail contribution, discarded if feeding resumes; silence/empty still read
  the -inf sentinel. No new limit or check was added (nothing can reject a
  legitimate caller), and no project/save/persistence format is touched, so
  old projects and saved data load exactly as before. No gate or test was
  weakened; the only test move was relocating the new slot out of
  `MasteringTest.cpp` to satisfy the file-length ratchet (gates-2.log PASS).
- ALREADY-FIXED/FALSE-POSITIVE evidence? Not applicable: the verdict is
  FIXED on a REAL bug - see "Verdict evidence" above (pre-fix measurement
  -3.0103 dBTP = sample peak only, test-1.log/test-14.log).
- Realtime/undo/commands? Flush is bounded fixed-size stack work, no
  allocation/lock/log (allocation-probe slot passes); no new control
  commands; no undo or persistence changes.
- Registration/gates? No new product files; changed files were already
  registered; `feature_check.py` RESULT: PASS, EXIT=0 (gates-2.log).

## Other findings

- None.

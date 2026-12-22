FIXED

Cluster: new-p14-115 — "The final onset-envelope frame cannot be reported as a transient"

## Verdict evidence (REAL, confirmed in this session)

- Pre-fix `src/core/ImportDetectionDsp.cpp:316` (finding line): the interior peak loop was
  `for (std::size_t i = 1; i + 1 < novelty.size(); ++i)`, and its test read
  `novelty[i + 1]`, so index `novelty.size() - 1` could never be tested or pushed.
- Frame 0 had a boundary special case (`hasIsolatedStartPeak`, pre-fix line 295, now
  `src/core/ImportDetectionDsp.cpp:295`), but there was no symmetric end-of-envelope case.
- `analyseOnsets()` sizes the envelope from complete windows only
  (`frameCountFor(limit, TempoFrameSize, TempoHopSize)`, now
  `src/core/ImportDetectionDsp.cpp:357`), and `detectOnsetFrames()` (now line 372) only maps
  `analyseOnsets().peaks` through `centreOf()`, so a final-frame peak never pushed by
  `transientPeaks()` was unreportable through every consumer.

## Fix

- `src/core/ImportDetectionDsp.cpp:304` — new `hasIsolatedEndPeak()`, the exact mirror of
  `hasIsolatedStartPeak()`: `novelty.size() > 1 && novelty.back() > floor &&
  novelty.back() >= novelty[novelty.size() - 2] && novelty[novelty.size() - 2] <= threshold`.
  The `size() > 1` guard prevents unsigned underflow on `size() - 2`. Requiring the preceding
  frame to stay at/below the same threshold is the guard against a crescendo/sustained signal
  already rising through the threshold at EOF being re-read as a fresh transient.
- `src/core/ImportDetectionDsp.cpp:343` — after the interior scan, push
  `novelty.size() - 1` when `hasIsolatedEndPeak()` holds. The interior scan's maximum index is
  `size() - 2`, so the final frame cannot be double-pushed. The interior scan was extracted
  unchanged into `collectInteriorPeaks()` (`src/core/ImportDetectionDsp.cpp:314`) because the
  added branch took `transientPeaks()` to CCN 11 (submit-check-1.log FAIL); behaviour identical.
- Fixing `transientPeaks()` (not just the `detectOnsetFrames()` wrapper) keeps both consumers
  consistent: `detectOnsetFrames()` and `estimateTempo()` (now line 382, onset count from
  `analyseOnsets().peaks` at line 389) share this path.
- Reported centre stays inside the analysed span: `centreOf(size()-1)` is
  `(frameCount-1)*TempoHopSize + TempoFrameSize/2 <= limit - TempoFrameSize/2 < limit`
  (from `frameCountFor` at line 357), so `clipTransientFrames()`
  (`src/core/ClipTransients.cpp:45`, which adds `window.sourceIn`) stays within the audible
  window.
- Offline/import-time only (`include/ImportDetectionDsp.h:209`): no new allocation beyond a
  `push_back` into the existing `peaks` vector (same kind the loop already does), no locks,
  logging, control commands, serialization or registration change. No header changed.

## Regression test (RED → GREEN)

`aTransientInTheFinalFrameIsFound()` at `tests/src/core/ImportDetectionTest.cpp:371`:
a silence buffer of exactly 8 complete windows (1024/512), with a single 256-sample decaying
1 kHz burst starting at the final window's centre — i.e. past the previous window's end, so
only the final frame sees it and its novelty peak is the final frame. Asserts exactly one
onset, at the final window centre (4096). Deterministic: no timing, sleeps or races.

Existing guards kept passing in the same run: start-of-file transient test
(`tests/src/core/ImportDetectionTest.cpp:354`) and steady-tone refusal
(`aFileWithNoTransientsIsRefused`).

## Commands and EXIT codes (logs in the run log folder)

Raw log folder prefix: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-115.r1/logs/`

- RED build: `cmake --build build --target ImportDetectionTest -j4 > .../build-1.log 2>&1` — EXIT=0
- RED run (from `build/tests`):
  `ctest -R ImportDetectionTest --output-on-failure > .../red-test-1.log 2>&1` — EXIT=8;
  log line 15-17: `FAIL! ImportDetectionTest::aTransientInTheFinalFrameIsFound()
  Actual (onsets.size()): 0, Expected: 1`, all other 19 tests passed.
- GREEN build: `cmake --build build --target ImportDetectionTest -j4 > .../build-2.log 2>&1` — EXIT=0
- GREEN run: `ctest -R ImportDetectionTest --output-on-failure > .../green-test-1.log 2>&1` — EXIT=0
- Sibling exact-count consumer: `cmake --build build --target WarpQuantizeTest -j4 > .../build-3.log 2>&1` — EXIT=0;
  `ctest -R WarpQuantizeTest --output-on-failure > .../warp-test-1.log 2>&1` — EXIT=0
  (its `theDetectorFindsEveryBurst()` still finds exactly 4 onsets).
- Main binary: `cmake --build build --target zene -j4 > .../build-4.log 2>&1` — EXIT=0
- Proof the test catches the bug (procedure 4b):
  - `git diff -- src/core/ImportDetectionDsp.cpp > .../fix.patch` — EXIT=0;
    `git apply -R .../fix.patch` — EXIT=0
  - rebuild without fix: `cmake --build build --target ImportDetectionTest -j4 > .../build-5.log 2>&1` — EXIT=0
  - run without fix: `ctest -R ImportDetectionTest --output-on-failure > .../red-test-2.log 2>&1` — EXIT=8
    (same `onsets.size(): 0 vs 1` failure at `ImportDetectionTest.cpp:393`)
  - `git apply .../fix.patch` — EXIT=0
  - rebuild with fix: `cmake --build build --target ImportDetectionTest -j4 > .../build-6.log 2>&1` — EXIT=0
  - run with fix: `ctest -R ImportDetectionTest --output-on-failure > .../green-test-2.log 2>&1` — EXIT=0
- Gates (first commit): `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-1.log 2>&1` — EXIT=0,
  table: all PASS, `RESULT: PASS`. The completion check then re-ran complexity on the committed
  tree and FAILed it: `transientPeaks` CCN 11 (`submit-check-1.log` line 6) — fixed by the
  `collectInteriorPeaks()` extraction above, after which the whole RED/GREEN proof was re-run
  against the base diff (`git diff f014192e80265f741c3e8866c32f07df4cacb274 -- src/core/ImportDetectionDsp.cpp > .../fix2.patch` — EXIT=0):
  - rebuild: `cmake --build build --target ImportDetectionTest WarpQuantizeTest -j4 > .../build-7.log 2>&1` — EXIT=0
  - `ctest -R ImportDetectionTest --output-on-failure > .../green-test-3.log 2>&1` — EXIT=0
  - `ctest -R WarpQuantizeTest --output-on-failure > .../warp-test-2.log 2>&1` — EXIT=0
  - `git apply -R .../fix2.patch` — EXIT=0; rebuild `.../build-8.log` — EXIT=0;
    run without fix `.../red-test-3.log` — EXIT=8 (same `onsets.size(): 0 vs 1` at line 393)
  - `git apply .../fix2.patch` — EXIT=0; rebuild `.../build-9.log` — EXIT=0;
    run with fix `.../green-test-4.log` — EXIT=0
  - `cmake --build build --target zene -j4 > .../build-10.log 2>&1` — EXIT=0

## Notes / unverified

- The `size() > 1` guard path is defensive: via the public API `analyseOnsets()` already
  returns early for `frameCount < 4` (`src/core/ImportDetectionDsp.cpp:358`), so the guard is
  not directly exercised by a test; it prevents underflow if `transientPeaks()` is ever called
  with a shorter envelope.
- A novelty peak in the final frame whose preceding frame is already above threshold (signal
  rising steadily into EOF) is deliberately not reported, mirroring the start-frame isolation
  rule; this is the stated guard against crescendo-at-EOF false positives.
- No TSan run (not available on this box); the change is pure arithmetic on a local envelope
  vector on the import thread, with no shared state.

## Self-check

Answers to the completion check's ASK items (`submit-check-1.log`), with evidence:

- "Test FAILS with product change reverted and PASSES with it": yes — with the full fix
  reverse-applied (`fix2.patch` vs base f014192e8) and rebuilt, `red-test-3.log` EXIT=8
  (`onsets.size(): 0 vs expected 1` at `ImportDetectionTest.cpp:393`, all other tests passed);
  re-applied and rebuilt, `green-test-4.log` EXIT=0. Same result in the first round
  (`red-test-2.log` EXIT=8, `green-test-2.log` EXIT=0).
- "Deterministic: no wall-clock timing, sleeps or races": yes — the test builds a fixed
  in-memory float buffer (8 windows, one 256-sample burst at a fixed sample offset) and calls
  `detection::detectOnsetFrames()` directly; no clock, sleep, thread or filesystem input.
- "Fix at the cause and complete; every caller/sibling checked": `transientPeaks()` is the
  single peak producer behind `analyseOnsets()`, shared by `detectOnsetFrames()` (line 372)
  and `estimateTempo()` (line 382, onset count line 389); fixing it there covers both.
  Frame-0 rule unchanged; interior scan extracted verbatim to `collectInteriorPeaks()`;
  final-frame centre proven inside the analysed span (see Fix), so `clipTransientFrames()`
  (`src/core/ClipTransients.cpp:45`) consumers (warp quantize, slice, beat map) receive a
  frame still inside the audible window.
- "No collateral damage": no header, serialization, registration or persisted-shape change —
  detection results are computed from audio at import/warp time, never stored, so old projects
  load identically. The only new guard is `size() > 1` inside `hasIsolatedEndPeak()`, which
  cannot reject any legitimately analysed span (`analyseOnsets()` already requires >= 4
  frames, line 358). Evidence: full `ImportDetectionTest` EXIT=0 (incl. steady-tone refusal
  and start-of-file transient) and `WarpQuantizeTest` EXIT=0 with its exact 4-onset count
  unchanged (`warp-test-2.log`).
- "ALREADY-FIXED/FALSE-POSITIVE evidence": not applicable — verdict is FIXED (bug REAL;
  evidence at top).

## Other findings

- None.

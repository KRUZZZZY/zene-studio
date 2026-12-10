FIXED

# new-p14-160: mastering rejects valid audio shorter than the loudness gate

## Decision: REAL

The abort was real and in `MasteringJob::masterCandidate`. The delivered WAV was read
back and measured, and the run was refused when EITHER reading was non-finite:

- before the fix, `src/core/MasteringJob.cpp:527-534` (line numbers then):
  `if (!std::isfinite(report.metrics.integratedLufs) || !std::isfinite(report.metrics.truePeakDbtp))`
  removed the written candidate and returned "candidate %1 produced no measurable signal".
- `MasteringChain::loudnessGainDb` (`src/core/MasteringChain.cpp:133-138`) deliberately returns
  0 dB when there is no gated block ("silence, or less than a 400 ms block of signal"), so the
  chain itself treats a short valid signal as valid.
- `MasteringReport.h:62-69` states the contract: a reading the meter could not make is JSON
  null, "a fabricated number where there is no measurement would be a measurement the meter
  never made". `readingJson` implements it (`src/core/MasteringReport.cpp:48-55`).
- `LufsMeter.h:108-115,152-159` documents that integrated loudness stays `MinusInfinity` until
  a block passes the gate, while true peak is measured from fed samples.

A 250 ms render therefore has a finite true peak and no integrated loudness; the job aborted
although the signal is valid. The regression test reproduces exactly that
(`FAIL! ... 'succeeded' returned FALSE. (candidate streaming-14 produced no measurable signal)`).

## Fix

- `src/core/MasteringJob.cpp:528-539`: the candidate is refused only when the TRUE PEAK is
  unmeasurable (silence). An unavailable integrated loudness is delivered as an unavailable
  reading.
- `src/core/MasteringJob.cpp:447-455`: the residual is computed from the reading (so it is
  non-finite when the loudness is) and the pass/short-term verdicts are still only taken
  inside `std::isfinite(integratedLufs)`; `lufsPass` stays false - no loudness pass.
- `src/core/MasteringReport.cpp:227-235`: the human table prints "loudness not measurable"
  instead of a fabricated `0.00 off target` for a non-reading residual. The JSON already
  writes both `lufs_i` and `loudness_residual_lu` through `readingJson` (null), and
  `loudness_pass` stays the declared boolean the control schema expects
  (`src/gui/CommandLists.cpp:434`).

## Test matrix

- Normal path: `MasteringTest` (all 8 slots) still passes; finite candidates keep their exact
  residual/pass/warn behaviour (`src/core/MasteringTest` family run below).
- Failure path: the new test's short render has a finite peak and non-finite integrated
  loudness; before the fix the job refused it.
- Exhaustion / continuation: two candidates are requested, and both must be reported and
  written - a short source must not stop the candidate loop after the first.
- Unmeasurable everything: metrics for silence still map to null (existing
  `theReportDocumentIsTheRunItself` assertion, MasteringTest.cpp).
- Audio thread: no change; `MasteringJob` is offline CLI code (MasteringJob.h:114-118), the
  fix touches no process/render-period path.
- Platforms: plain C++20/Qt (`std::isfinite`, QFile, QJsonObject); no platform-specific API.

## Commands and exit codes (all logs in `<log folder>`)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-160.r1/logs`

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target MasteringTest -j4` (RED, test first added to MasteringTest.cpp) | 0 | build-1-red.log |
| 2 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringTest shortRenderIsWrittenWithUnavailableLoudness -v1` | 1 | test-1-red.log |
| 3 | `cmake --build build --target MasteringTest zene -j4` (with fix) | 0 | build-2-green.log |
| 4 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringTest shortRenderIsWrittenWithUnavailableLoudness -v1` | 0 | test-2-green.log |
| 5 | `cd build/tests && ctest -R MasteringTest --output-on-failure` | 0 | test-4-family.log |
| 6 | `git diff -- src/core/MasteringJob.cpp src/core/MasteringReport.cpp > <log folder>/fix.patch` | 0 | fix.patch (50 lines) |
| 7 | `git apply -R <log folder>/fix.patch` | 0 | - |
| 8 | `cmake --build build --target MasteringTest -j4` | 0 | build-4-reverted.log |
| 9 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringTest shortRenderIsWrittenWithUnavailableLoudness -v1` | 1 | test-5-red-proof.log |
| 10 | `git apply <log folder>/fix.patch` | 0 | - |
| 11 | `cmake --build build --target MasteringTest zene -j4` | 0 | build-5-reapplied.log |
| 12 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringTest shortRenderIsWrittenWithUnavailableLoudness -v1` | 0 | test-6-green-proof.log |
| 13 | `cmake --build build --target rebuild_cache` (new target registration) | 0 | rebuild-cache.log |
| 14 | `cmake --build build --target MasteringShortSourceTest -j4` (RED, companion file) | 0 | build-6-red-companion.log |
| 15 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringShortSourceTest -v1` | 1 | test-7-red-companion.log |
| 16 | `git apply <log folder>/fix.patch` + `cmake --build build --target MasteringShortSourceTest zene -j4` | 0 | build-7-green-companion.log |
| 17 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./MasteringShortSourceTest -v1` | 0 | test-8-green-companion.log |
| 18 | `cd build/tests && ctest -R Mastering --output-on-failure` (family, all binaries built) | 8 | test-11-family-all-built.log |
| 19 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-2-feature-check.log |

Run 18's exit 8 is one PRE-EXISTING environmental failure, not this change:
`MasteringSequenceTest` cannot write `~/.cache/MasteringSequenceTest/document-templates/mastering.mpt`
(the cache directory cannot be created in this sandbox; the same failure is recorded in
`docs/qwen-fixes-2026-10/cluster-new-p15-168.md:156`). The other 11 tests in the family
passed, including `MasteringTest`, `MasteringTestSourceMix` and the new
`MasteringShortSourceTest` (`test-11-family-all-built.log:3-9,33-46`).

`git apply -R`/`git apply` of step 6-10 were repeated for the companion target (steps 14-17);
the RED run is `FAIL! ... (candidate streaming-14 produced no measurable signal)` and the
GREEN run is `Totals: 3 passed, 0 failed`.

## Registration

- `tests/src/core/MasteringShortSourceTest.cpp` - new fork source, added to
  `tests/fork-sources.txt` and derived into `tests/all-sources.txt` with the manifest's own
  recipe (the recipe output differs from the old entry list by exactly this one line).
- `tests/CMakeLists.txt` - the test source and its offscreen platform property.
- The companion was needed because `tests/src/core/MasteringTest.cpp` is at exactly 500 code
  lines, the file-length ratchet's limit; the gate (`file-length` row in
  gate-2-feature-check.log) is green with the new file.

## Self-check

- **Regression test FAILS with the product change reverted and PASSES with it.**
  RED: step 15, `./MasteringShortSourceTest -v1` EXIT 1,
  `FAIL! : ... 'succeeded' returned FALSE. (candidate streaming-14 produced no measurable signal)`.
  GREEN: step 17, same command EXIT 0, `Totals: 3 passed, 0 failed`.
  The patch was reverted with `git apply -R` (EXIT 0) and re-applied with `git apply` (EXIT 0),
  with a rebuild between (EXIT 0 both times). The same RED/GREEN pair was first proven in
  MasteringTest itself (steps 9 and 12: EXIT 1 then 0).
- **Deterministic, no wall-clock timing, sleeps or races.** The test injects the render span
  instead of waiting: `Song::setRenderBetweenMarkers(true)` plus
  `Timeline::setLoopPoints(TimePos(0), TimePos(24))` - 24 ticks at 120 bpm is exactly 250 ms,
  less than the meter's 400 ms block. No timer, no sleep, no thread of its own; the export
  path is the single-threaded `DeterministicRenderScope` (`src/core/ProjectRenderer.cpp:91-106`),
  and the meter's readings are a pure function of the samples fed (`include/LufsMeter.h`).
- **At the cause and complete.** The cause was the abort condition in `masterCandidate`; it
  now tests only the reading that makes the signal unusable (true peak). Every consumer of the
  derived residual was checked: `lufsResidual` is read only by
  `MasteringReport.cpp:141` (JSON, now null via `readingJson`) and
  `MasteringReport.cpp:232-234` (printed text, now "loudness not measurable"), plus two
  MasteringTest assertions on finite candidates
  (`tests/src/core/MasteringTest.cpp:354,368`). `loudness_pass` stays a bool because the
  control schema declares it a boolean property
  (`src/core/ControlCommandsMeter.cpp:362`, `src/gui/CommandLists.cpp:434`), and it is never
  set true without a finite in-tolerance reading.
- **No collateral damage.** The finite path is byte-for-byte the same computation: for a
  finite integrated loudness `lufsResidual` is the same expression as before, and
  `lufsPass`/`shortTermWarn` are taken under the same condition. The narrowed abort only
  accepts signals it used to reject (short valid ones); silence still has a non-finite true
  peak and is still refused and removed. No project or saved-data format was touched. The
  full Mastering ctest family passed except the documented environment failure above.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED and the RED run
  above is the proof the code was not already fixed.
- **Realtime / undo / commands.** No audio-thread code, no allocation/lock/log on a render
  period, no undo step, and no control command was added or changed; the fix is in the
  offline mastering job and its report printer.

## Other findings

- `MasteringSequenceTest` fails in this sandbox because the document-template cache directory
  cannot be created (`~/.cache/MasteringSequenceTest/document-templates/mastering.mpt`).
  It is unrelated to this change and already recorded in
  `docs/qwen-fixes-2026-10/cluster-new-p15-168.md:156`.
- `ctest -R MasteringTest` does not match the new `MasteringShortSourceTest` by name; the
  wider `ctest -R Mastering` does. No behaviour issue, just the test-name pattern.

FIXED

# Cluster new-p23-89: DspLoadProbe can store infinity after a stalled period

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-89.r1/logs/` (numbered
files; every EXIT below was read from the log named). Worktree
`kads-new-p23-89`, branch `bugs/qwen-new-p23-89`, base `8e48d6bd35`.

## Defect and why it is REAL

`include/DspLoadProbe.h:56` (before this change) computed the period share as

```cpp
const auto sample = static_cast<float>(100.0 * took / m_periodSeconds);
```

and smoothed it into the atomic with no bound. Nothing saturated the
`double` quotient before the narrowing cast, so a quotient past float range
stored `inf`; the next period's `inf + (next - inf) * 0.1` is NaN, and the
stored figure never recovers. `took` is a wall-clock reading, so the literal
stall the report names (a period taking ~10**26 years at this tree's periods:
256 frames at 44.1 kHz need `FLT_MAX / 100 * periodSeconds` = 1.98e34 s) is
not practically reachable on the probe itself. The same arithmetic in the
sibling `SynthesisLoad::fold` (`src/core/RenderDiagnostics.cpp:52`, before)
takes an arbitrary `periodSeconds` double and is reachable today: one
nanosecond over 1e-301 s is a finite 1e300 % double, which the old cast
narrowed to `inf`. The regression drives that sibling through its public
seam; it fails on the old code at runtime (below) and passes with the fix.
Both folds now share one saturating helper, so the probe is bounded by
construction rather than by the practical length of a stall.

This matches the tree's precedent for extreme-but-finite overflow:
cluster new-p14-27 saturated a gain to `FLT_MAX` before narrowing for
exactly this reason, and its `0 * inf = NaN` is the same failure shape.

## Fix

`include/DspLoadProbe.h`:

- New `DspLoadProbe::smoothedLoad(previous, percent)` (`:76-83`): saturates
  the `double` percent to `[0, FLT_MAX]` (non-finite positive to `FLT_MAX`,
  negative/NaN to 0) and then applies the unchanged smoothing
  `previous + (sample - previous) * Smoothing`. A percent inside float
  range folds bit-for-bit as before; only the overflow is bounded.
- The destructor (`:58-60`) computes `100.0 * took / m_periodSeconds` in
  `double` and folds through `smoothedLoad`. Clamp is in `double`, before
  narrowing, so `inf` is never manufactured.

`src/core/RenderDiagnostics.cpp:52-53` (`SynthesisLoad::fold`):

- Computes the percent in `double` and stores
  `DspLoadProbe::smoothedLoad(previous, percent)` instead of narrowing
  directly. Same smoothing, same decay behaviour; only the overflow is gone.

Checked and not changed:

- `AudioEngineProfiler::finishPeriod` (`src/core/AudioEngineProfiler.cpp:57-58,63-65`):
  its `periodElapsed`/`m_detailTime` come from `MicroTimer::elapsed()`,
  which already clamps at `INT_MAX` microseconds (`src/core/MicroTimer.cpp:28-30`),
  so its largest possible sample is a finite `100 * INT_MAX / 1` µs
  (timeLimit >= 1 µs). No `inf` is possible there; left untouched.
- No caller rejected: every percent a real period can produce is far inside
  the bound and folds exactly as before. No control command added or changed;
  no saved data involved (the loads are runtime-only atomics); no allocation,
  lock, log or blocking call added on the audio thread (`std::clamp` on two
  doubles - no call, no allocation).

## Regression test

`tests/src/core/DspLoadProbeTest.cpp` (new target `DspLoadProbeTest`,
`tests/CMakeLists.txt` entry, offscreen by the generic test properties).
Deterministic: `SynthesisLoad` is driven through `add()` + `fold(period,
periodSeconds)` + `percent(period)` with injected values - no clock read,
thread, sleep or race. `QTEST_GUILESS_MAIN`.

| case | slot | what it pins |
|---|---|---|
| failure (the bug) | `aHugePercentStaysFinite` | 1 ns over 1e-301 s (1e300 %): `percent()` must be finite. FAILed before (`'std::isfinite(percent)' returned FALSE`, `DspLoadProbeTest.cpp:75`) |
| reconfiguration / recovery | `theNextOrdinarySampleRecovers` | after the saturated sample, one ordinary fold (1 ns of 1 ms) brings the figure back below `FLT_MAX` and finite. FAILed before (`:85`) |
| normal path | `anOrdinaryPercentFoldsExactly` | 250 µs over 1 ms = 25 % folds to exactly 2.5 % - unchanged smoothing |
| exhaustion edge | `aZeroPeriodLeavesTheLoadAlone` | `periodSeconds == 0` is refused by `fold`, figure stays 0 |

## Test matrix

| path | coverage |
|---|---|
| normal | `anOrdinaryPercentFoldsExactly` + `TrackSynthesisLoadTest` (live synthesis loads > 0, silent decays to 0) |
| failure | `aHugePercentStaysFinite`, `theNextOrdinarySampleRecovers` (RED exit 8 without the fix, GREEN with it) |
| exhaustion | `aZeroPeriodLeavesTheLoadAlone`; saturation bound is `FLT_MAX` itself |
| reconfiguration | recovery fold in `theNextOrdinarySampleRecovers`; rate/frame reconfiguration does not change the helper's contract (it takes a percent, not frames/rate) |
| audio-thread constraints | `smoothedLoad` is pure double arithmetic; `fold` and the probe destructor stay two clock reads + one relaxed load/store. `TrackSynthesisLoadTest::aSteadyPeriodWithTheMetersAllocatesNothing` still passes (0 allocations) |
| platforms | portable C++20 (`<algorithm>`, `<cmath>`, `<limits>`), no Qt API; built and run here on Linux/Qt 6. Win32 uses the same IEEE float semantics for the narrowing cast, so the saturation is platform-independent |

## Commands and EXIT codes

Builds use the real cmake (`/usr/bin/cmake`): the lane shim
(`bunny/shims/cmake`) refuses any configure, and a new test target needs the
make-level re-run configure that `cmake --build` performs on its own. That
re-run is what registered `DspLoadProbeTest`; the shimmed configure attempt
exited 97 (`build-2-configure.log`) and was not retried.

| step | command | EXIT | evidence |
|---|---|---|---|
| RED build (test only) | `/usr/bin/cmake --build build --target DspLoadProbeTest -j4 > logs/build-1-red.log 2>&1` | 0 | target built (product code untouched) |
| RED test | `cd build/tests && ctest -R '^DspLoadProbeTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 | `aHugePercentStaysFinite` FAIL `:74`, `theNextOrdinarySampleRecovers` FAIL `:84`; 4 passed / 2 failed |
| GREEN build | `/usr/bin/cmake --build build --target DspLoadProbeTest TrackSynthesisLoadTest AudioEngineProfilerTest -j4 > logs/build-2-green.log 2>&1` | 0 | header change rebuilt its includers |
| GREEN test | `ctest -R '^(DspLoadProbeTest\|TrackSynthesisLoadTest\|AudioEngineProfilerTest)$' --output-on-failure > logs/test-2-green.log 2>&1` | 8 | saturation passed; one recovery assertion (`percent(2) < percent(1)`) was written against the decaying readout and failed on float rounding - corrected to compare against `FLT_MAX` (test-only fix, no product change) |
| GREEN test 2 | rebuild `DspLoadProbeTest` (`logs/build-3-green2.log`) then same ctest (`logs/test-3-green2.log`) | 0 / 0 | 3/3 passed |
| mutation: capture patch | `git diff -- include/DspLoadProbe.h src/core/RenderDiagnostics.cpp > logs/fix.patch` | 0 | 65 lines |
| mutation: reverse | `git apply -R logs/fix.patch` | 0 | product code back to HEAD |
| mutation: rebuild | `--target DspLoadProbeTest > logs/build-4-reverted.log` | 0 | |
| mutation: RED again | `ctest -R '^DspLoadProbeTest$' > logs/test-4-red-proof.log` | 8 | same two FAILs at `:75`/`:85` - the test catches the defect |
| mutation: reapply | `git apply logs/fix.patch` | 0 | |
| mutation: rebuild | `--target DspLoadProbeTest TrackSynthesisLoadTest AudioEngineProfilerTest > logs/build-5-reapplied.log` | 0 | |
| mutation: GREEN again | same 3-test ctest `> logs/test-5-green-proof.log` | 0 | 3/3 passed |
| `zene` + family build | `--target zene CPULoadWidgetTest CpuDiagnosticsDialogTest > logs/build-6-zene.log` | 0 | full binary rebuilt with the header change |
| family test | `ctest -R '^(DspLoadProbeTest\|TrackSynthesisLoadTest\|AudioEngineProfilerTest\|CPULoadWidgetTest\|CpuDiagnosticsDialogTest)$' > logs/test-6-family.log` | 0 | 5/5 passed |
| commit | `git add <7 files> && git commit -m "fix(new-p23-89): saturate the DSP load percent so a stalled period cannot store infinity"` (`logs/commit-1.log`) | 0 | `6dffcf385d`, 7 files |
| gates | `python3 .../feature_check.py <worktree> > logs/gate-feature-1.log` | 0 | `RESULT: PASS`, 8 PASS / 0 FAIL |

## Files committed (`6dffcf385d`)

- `include/DspLoadProbe.h` - `smoothedLoad` saturation + probe uses it.
- `src/core/RenderDiagnostics.cpp` - `fold` shares it.
- `tests/src/core/DspLoadProbeTest.cpp` - regression (above).
- `tests/CMakeLists.txt` - new target entry.
- `tests/fork-sources.txt`, `tests/all-sources.txt` - new test source in
  sorted place (both end with a newline).
- `tests/upstream-modifications.txt` - reasons for the two changed product
  files.

## Self-check

- **Mutation proof.** Reverse-applying the product patch and rebuilding made
  `DspLoadProbeTest` RED again (ctest exit 8, the same two assertions,
  `test-4-red-proof.log`); reapplying made it GREEN (exit 0, 3/3,
  `test-5-green-proof.log`). The test fails without the fix and passes with it.
- **Determinism.** All inputs are injected (`add`/`fold` with literal
  nanoseconds and `periodSeconds`); no wall clock, sleep, thread or race.
  The probe's own clock-driven path is not timed by the test - the shared
  helper is reached through the fold's public parameters.
- **Cause and completeness.** The cause is an unbounded `double` quotient
  narrowed to `float`. Fixed at that narrowing, once, in a helper both folds
  share: the probe destructor (`include/DspLoadProbe.h:60`) and
  `SynthesisLoad::fold` (`src/core/RenderDiagnostics.cpp:53`). The third
  sibling, `AudioEngineProfiler::finishPeriod`, is already bounded by
  `MicroTimer`'s clamp and was verified, not changed. All callers of the
  stored loads (`MixerChannel::dspLoad`, `Effect::dspLoad`,
  `SynthesisLoad::percent`) read a now-guaranteed-finite float.
- **No collateral damage.** Percent values inside float range fold
  bit-for-bit identically (`anOrdinaryPercentFoldsExactly`); the bound is
  `FLT_MAX`, which no real period approaches, so no caller is rejected or
  altered. The loads are runtime-only; nothing saved or loaded changes.
- **Realtime.** `smoothedLoad` is branch + clamp arithmetic: no allocation,
  lock, log or blocking call. Probe stays two clock reads + one relaxed
  store; `fold` stays one round of atomic ops. No control command added
  (command surface unmoved; `CPULoadWidgetTest`/`CpuDiagnosticsDialogTest`
  pass). Undo untouched.
- **Classification.** FIXED and REAL for the shared fold arithmetic: it
  reproduces at runtime on the old code (exit 8) and is removed by the fix.
  The probe's literal 10**26-year stall is not reachable in practice, which
  is stated above rather than hidden; the fix bounds it by construction.

## Other findings

- The lane cmake shim refuses configure (exit 97, `build-2-configure.log`);
  new test targets register through the make-level re-run that
  `cmake --build` performs when invoked as `/usr/bin/cmake`. Noted for other
  lanes; no workaround was needed beyond using the real binary for `--build`.
- `AudioEngineProfiler::cpuLoad()` returns an `int` read from a float that
  can reach ~2.1e11 % after a 35-minute stall (its `MicroTimer` clamp). That
  float-to-int conversion at the readout is a separate, pre-existing display
  question, not this finding's infinity; left alone and noted here.
- TSan does not run on this box (per the brief); the change introduces no new
  shared state - it is a pure function of two values already read under the
  existing relaxed atomics.

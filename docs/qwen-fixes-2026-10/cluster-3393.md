FIXED

# Cluster 3393 — NaN period inputs can reach an invalid floating-to-frame conversion

## Verdict

REAL, fixed at the cause in `include/PunchWindow.h:59-82` (the guard is now `:71-75`).

The defect is exactly where the finding put it. Before the change the guard read
(`include/PunchWindow.h:61`):

```cpp
if (!songPlaying || framesPerTick <= 0.0 || punchEnd <= punchBegin) { return {0, 0}; }
```

Every comparison with a NaN is false, so a NaN `framesPerTick` or `periodStartFrame` passed
the guard; `std::clamp` returns its input for a NaN (`!(v < lo) && !(v > hi)` holds), and
`static_cast<f_cnt_t>(NaN)` is undefined behaviour: the truncated value cannot be represented
in the destination type, and `f_cnt_t` is `std::uint64_t` (`include/LmmsTypes.h:43`). An
infinite `framesPerTick` passes `framesPerTick <= 0.0` as well, and `0 frames/tick * infinite
rate` is itself a NaN, so the punch-in at tick 0 reached the same cast.

Observed, not inferred: the regression run without the product change prints the value the
cast produced - `9223372036854775808` (2^63, x86-64's integer-indefinite result) - for both
the NaN tempo and the NaN position (`test-02.log`, `test-05-reverted.log`).

## Reachability

`punchFramesForPeriod()` has one production caller, `AudioEngine::punchWindow()`
(`src/core/AudioEngine.cpp:907-923`, the call at `:922`), reached from the wide recorder path
(`:1270`), the stereo recorder path (`:1279`) and the record-armed clip path
(`src/core/SampleRecordHandle.cpp:338`).

From today's caller the inputs are finite: `framesPerTick` comes from
`Engine::framesPerTick()` (`src/core/Engine.cpp:143-147`), which divides by
`Song::getTempo()` - an `IntModel` bounded to `MinTempo`..`MaxTempo` = 10..999
(`src/core/Song.cpp:123`, `include/Song.h:78-80`) - and `periodStartFrame` is
`double(song->getFrames())` plus a finite frame adjustment (`src/core/AudioEngine.cpp:919-921`).
So this fix is hardening at the cause rather than a crash a user can trigger today: the helper
must not convert a value whose conversion the standard leaves undefined, and the guard now
rejects the input domain the function's own comment documents as unusable. The only sibling,
`AudioEngine::punchCapturesTick()` (`include/AudioEngine.h:492-496`), is integer-only and
cannot reach a floating conversion.

## The fix

`include/PunchWindow.h:71-75` adds the finiteness of both floating-point inputs to the existing
guard, and the function's contract comment (`:52-54`) now says an unusable tempo or position
captures nothing:

```cpp
if (!songPlaying || !std::isfinite(periodStartFrame) || !std::isfinite(framesPerTick)
	|| framesPerTick <= 0.0 || punchEnd <= punchBegin)
{
	return {0, 0};
}
```

`{0, 0}` (a shut gate) is the answer the same guard already gives for a stopped transport, a
nonpositive tempo and an empty region: a punch must never record audio at a position it cannot
compute.

Only the inputs are rejected, deliberately. With both inputs finite the computed bounds can be
`+/-inf` (a region end beyond the range of a double, i.e. "past the end of this period") but
never a NaN - only `inf - inf` makes one - and `std::clamp` maps `+/-inf` to `frames`/`0`
correctly. Rejecting a non-finite bound would turn that legitimate overflow into "capture
nothing", which is why the check names the inputs and leaves the clamp alone.

Nothing else changed: no file format, command, undo step, GUI or project data. The helper is
header-only and already `noexcept`; the added work is one bit test per input on values already
in registers - no allocation, no lock, no I/O, no signal. `zene` and every test target that
includes the header in the punch/recording area were rebuilt.

## Regression test

`tests/src/core/PunchWindowTest.cpp` (the existing suite for this header), three new slots:

- `aNonFiniteTempoCapturesNothing` (`:139-154`) — NaN `framesPerTick` with the period inside the
  region, and `+inf` `framesPerTick` with the punch-in at tick 0 (`0 * inf`).
- `aNonFinitePeriodStartCapturesNothing` (`:157-169`) — NaN `periodStartFrame`, and a period
  that starts at `-inf` (both bounds `+inf` before the clamp).
- `aHugeFiniteTempoStillCutsTheRegion` (`:175-187`) — the no-over-rejection control: 1e9
  frames/tick still cuts the period exactly, and 1e308 frames/tick (region end overflows to
  `+inf`) still goes through the clamp to "nothing in this period", not through the new
  rejection.

The values are injected through `opaqueDouble()` (`:45-55`), a `volatile` load. The conversion
is undefined behaviour, so a build may fold a literal NaN to any value - the earlier attempt's
test passed because its GCC 13 build folded it to 0
(`docs/bunny-fixes-2026-10-05/core/batch-04.md:87-97`). This toolchain (GCC 16.2.1) yields
2^63 for both the literal and the volatile form (`probe-01.log`), and the volatile load keeps
the conversion a runtime one in any case, so the assertion is deterministic on every build: no
timing, no sleep, no thread, no random input.

### Test matrix

| path | case | test |
| --- | --- | --- |
| normal | no armed region; transport stopped; period inside; punch-in mid-period; punch-out mid-period; before/after the region; a region inside one period; a fractional tick rate over a whole pass | the eight existing slots |
| failure | NaN tempo; `+inf` tempo with punch-in at tick 0; NaN position; `-inf` position | the two new non-finite slots |
| exhaustion | 1e308 frames/tick (bound overflows to `+inf`); 1e9 frames/tick still exact | `aHugeFiniteTempoStillCutsTheRegion` |
| reconfiguration | armed and unarmed (`{0, frames}` vs the gate) across the same inputs | `noArmedRegionCapturesEverything` + the new slots |
| audio thread | `noexcept`, allocation-free, lock-free, log-free; only `std::isfinite` added | by inspection of the diff; the function is pure and has no state |
| platforms | `<cmath>` `std::isfinite`, ISO C++20, no Qt and no platform API | built here with GCC 16.2.1 / Qt 6.12; nothing platform-specific added |

## Commands and exit codes

Run from the worktree; ctest from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/3393.r1/logs/`.

| # | command | exit |
| --- | --- | --- |
| 1 | `cmake --build build --target PunchWindowTest -j4` (baseline) | 0 (`build-01.log`) |
| 2 | `ctest -R '^PunchWindowTest$' --output-on-failure` (baseline) | 0 (`test-01.log`) |
| 3 | `cmake --build build --target PunchWindowTest -j4` (tests added, product unchanged) | 0 (`build-02.log`) |
| 4 | `ctest -R '^PunchWindowTest$' --output-on-failure` **RED** | 8 — 2 failed (`test-02.log`) |
| 5 | `cmake --build build --target zene PunchWindowTest -j4` (with the fix) | 0 (`build-03.log`) |
| 6 | `ctest -R '^PunchWindowTest$' --output-on-failure` **GREEN** | 0 (`test-03.log`) |
| 7 | `cmake --build build --target PunchWindowTest MultiTrackRecorderTest RecordingRealtimeTest RecordingLatencyTest AudioEngineTeardownTest RecordingInputPathTest -j4` | 0 (`build-05-family.log`) |
| 8 | `ctest -R '^(PunchWindowTest\|MultiTrackRecorderTest\|RecordingRealtimeTest\|RecordingLatencyTest\|AudioEngineTeardownTest\|RecordingInputPathTest)$' --output-on-failure` | 0 — 6/6 (`test-04-family.log`) |
| 9 | `git diff -- include/PunchWindow.h > .../logs/fix.patch` | 0 (34 lines) |
| 10 | `git apply -R .../logs/fix.patch` | 0 |
| 11 | `cmake --build build --target PunchWindowTest -j4` (product reverted) | 0 (`build-06-reverted.log`) |
| 12 | `ctest -R '^PunchWindowTest$' --output-on-failure` **RED again** | 8 — 2 failed, `Actual (nanFpt.begin): 9223372036854775808` (`test-05-reverted.log`) |
| 13 | `git apply .../logs/fix.patch` | 0 |
| 14 | `cmake --build build --target PunchWindowTest -j4` (product restored) | 0 (`build-07-reapplied.log`) |
| 15 | `ctest -R '^PunchWindowTest$' --output-on-failure` **GREEN again** | 0 (`test-06-reapplied.log`) |
| 16 | `cmake --build build --target zene PunchWindowTest MultiTrackRecorderTest RecordingRealtimeTest RecordingLatencyTest AudioEngineTeardownTest RecordingInputPathTest -j4` (final state) | 0 (`build-08-final.log`) |
| 17 | the family `ctest -R` of step 8 (final state) | 0 — 6/6 (`test-07-final-family.log`) |
| 18 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 — all eight gates PASS (`gates-01.log`) |
| 19 | `c++ -O2 -g -DNDEBUG -std=gnu++20 nan-probe.cpp && ./nan-probe` (scratch probe; removed after) | 0 — `literal=9223372036854775808 runtime=9223372036854775808` (`probe-01.log`) |
| 20 | `cmake --build build --target PunchWindowTest -j4` (after the test comment was corrected to match the probe) | 0 (`build-09.log`) |
| 21 | the family `ctest -R` of step 8 (after that comment change) | 0 — 6/6 (`test-08-family.log`) |

`gates-01.log`:

```
feature-check kads-3393 (base 3436a808b, 2 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Steps
  9-12: `git apply -R fix.patch`, rebuild (exit 0), `ctest` exit **8** with
  `Actual (nanFpt.begin): 9223372036854775808`, `Expected (f_cnt_t{0}): 0` for both new
  non-finite slots. Steps 13-15: `git apply fix.patch`, rebuild (exit 0), `ctest` exit **0**.
  Same for the pre-fix RED run before any product change (step 4, exit 8).
- **The test is deterministic.** `punchFramesForPeriod()` is a pure function of its arguments;
  every value is injected (no clock, no sleep, no thread, no I/O). The only seam is
  `opaqueDouble()`'s `volatile` load, which keeps the undefined conversion at runtime instead
  of letting the compiler fold it; all assertions compare exact integers.
- **Cause and complete.** The one production caller and its three call sites are listed under
  Reachability; all receive their window through the fixed function, and the one sibling
  (`punchCapturesTick()`, integer-only) needs no change. The helper is header-only, so
  declaration and definition move together, and `zene` plus the six test targets of the
  punch/recording/engine area were rebuilt (steps 5, 7, 16, 20).
- **No collateral damage.** Finite inputs take the identical code path - the eight pre-existing
  slots still pass unchanged (steps 6, 15, 17, 21). No limit was added, and the only inputs the
  guard now refuses are non-finite ones, which no caller can produce from saved data (positions
  are integer frame counts, tempo is an `IntModel` bounded to 10..999). The overflow case with
  finite inputs is still handled by the clamp, proven by `aHugeFiniteTempoStillCutsTheRegion`.
  No project file, command, undo step, GUI or audio path changed.
- **Not an ALREADY-FIXED / FALSE-POSITIVE claim** - the verdict is FIXED; the pre-fix guard,
  the observed 2^63 and `std::uint64_t f_cnt_t` are cited at the top with file:line.
- **Full-build limitation, stated rather than hidden.** `cmake --build build` (no `--target`) is
  refused by the lane guard - `bunny-guard: build a named target`, exit 97
  (`build-04-full.log`). "Every target that includes the header" was therefore met by naming
  targets: `zene` and the six punch/recording/engine test binaries. The rest of this build
  tree's ~1057 ctest entries are largely not built at all (`ctest-list.log` shows ctest
  reporting missing executables such as `AllocationProbeTest`), so no stale binary of mine
  produced a result.

- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 3393`
  exits 0 with `RESULT: PASS - submit` and no FAIL item; its five ASK items are the five answers
  above (`submit-02.log`).

## Other findings

- `docs/bunny-fixes-2026-10-05/core/batch-04.md:87-97` records this cluster as REAL-UNTESTED
  because its regression test passed: that build folded the NaN conversion to 0. It is
  historical record and was left untouched; the probe in `probe-01.log` shows what this
  toolchain does instead.
- No other defect was found while checking the punch path.

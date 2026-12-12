FIXED

Cluster new-p16-182: "Count-in tick arithmetic can overflow" (`src/core/RecordOptions.cpp`, finding line 133).

## Verdict

FIXED. The finding's stated premise - a malformed project supplying a sufficiently large time
signature so `bars * ticksPerBar()` overflows `tick_t` - is blocked upstream (evidence below), so
that part is a false positive. Two residual defects on the same arithmetic are real and reachable,
and both are fixed here at the cause:

1. `beginPass`'s seek-back (`start - bars * ticksPerBar()`) is signed `int32` subtraction against
   an unclamped C++-level play position. `Song::setPlayPos` (`include/Song.h:372`) forwards to
   `Timeline::setTicks` (`include/Timeline.h:54`) with no clamp, and `TimePos::setTicks`
   (`include/TimePos.h:95`) stores any `tick_t`. A position at `INT_MIN` (or any negative value
   below `-(bars * ticksPerBar())`) makes the subtraction overflow: undefined behaviour, observed
   as a wrapped seek to 2147409920 in the RED run. No product path sets a negative position -
   `transport.seek`'s schema is `integerProperty(0, 0x7fffffff)`
   (`src/core/ControlCommandsTransport.cpp:217`) and `Timeline::loadSettings`
   (`src/core/Timeline.cpp:130`) never sets the play position at all - but the C++ API admits it,
   and `beginPass` is the sole product caller path (`Song::playAndRecord`,
   `src/core/Song.cpp:1151`).
2. `MeterModel::getDenominator()` was the plain `mapPropertyFromModel` cast
   (`(int) m_denominatorModel.value()`, `include/AutomatableModel.h:62-67`), unlike the guarded
   numerator (`include/MeterModel.h:45-49`). `fittedValue` does not clamp NaN
   (`std::clamp` passes it through - `src/core/AutomatableModel.cpp:639`), and
   `AutomatableModel::value<int>()` on the controller path returns
   `castValue<T>(controllerValue(...))` unclamped (`include/AutomatableModel.h:229`), so a NaN
   controller output (the exact route the numerator guard and `TapTempoTest` document) reaches
   the cast: undefined float-to-int conversion, observed as `INT_MIN` (-2147483648) in the RED
   run. That value then divides in `TimePos::ticksPerBar(sig)`
   (`include/TimePos.h:149`), giving 0 or a divide-by-zero, and flows into the same
   `bars * ticksPerBar()` product the finding names. Project loading cannot produce it:
   `LocaleHelper::toFloat` returns 0 for non-finite input (`include/LocaleHelper.h:58-67`), so
   the stored path is safe; the live controller path is not.

## Why the stated premise is a false positive

- Bars are clamped: `countInBars` 0..4 and `preRollBars` 0..8
  (`src/core/RecordOptions.cpp:77-78`), so `bars <= 12`.
- The meter is clamped: numerator and denominator are `IntModel(4, 1, 32, ...)`
  (`src/core/MeterModel.cpp:35-36`); every finite write passes `fittedValue`
  (`src/core/AutomatableModel.cpp:639`), and project load additionally sanitises non-finite
  text to 0 via `LocaleHelper` (`include/LocaleHelper.h:61-65`) before the clamp.
- `ticksPerBar(sig) = 192 * n / d` (`include/TimePos.h:149`, `DefaultTicksPerBar = 192` at
  `include/TimePos.h:39`) is therefore capped at 6144 ticks, and the count-in product at
  `12 * 6144 = 73728`, far inside `tick_t` (`std::int32_t`, `include/LmmsTypes.h:35`). For any
  seek-valid start in `[0, INT_MAX]` the int32 arithmetic cannot overflow - the RED/GREEN test
  pins the `INT_MAX` case explicitly and it passed before the fix as well as after.

## Fix

- `src/core/RecordOptions.cpp:224-230, 238-245` (`beginPass`): the seek-back and the
  count-in window end now compute in `std::int64_t` and clamp into `[0, start]`
  (`back = clamp(start - bars*ticksPerBar, 0, start)`; `until = min(back + countInBars*ticksPerBar, start)`).
  For every in-range input the result is bit-identical to before (verified: the `INT_MAX`,
  near-zero and existing `aCountInStartsEarlyAndClicksOnlyThroughIt` cases). Runs on the UI
  thread; the relaxed atomic stores to `s_countInFrom`/`s_countInUntil` are unchanged, so
  `countingIn()` on the render thread (`include/RecordOptions.h:63`) is untouched - no locks,
  no allocation added.
- `include/MeterModel.h:37-55`: `getDenominator()` now mirrors `getNumerator()`: a NaN
  denominator reads as 1, `+inf` reads as 32 (the model's own max, matching the finite clamp),
  finite values read exactly as before. `setDenominator` is unchanged (still writes through
  `fittedValue`). The 1..32 model range is not widened.

## Regression tests

- `tests/src/core/RecordingPassTest.cpp` - `aCountInSeekAtTheTickLimitsDoesNotOverflow`:
  meter 32/1 (6144 ticks), options 4+8 bars. At `INT_MAX`: `beginPass` returns `INT_MAX`, the
  play position is `INT_MAX - 73728`, clicking from there through the 4 count-in bars only.
  At `INT_MIN`: returns `INT_MIN`, play position clamps to 0, no count-in window (RED: wrapped
  to 2147409920). At tick 1000: clamps to 0, window `[0, 1000)`. Meter/options/position
  restored by a scope guard. Deterministic: direct calls, no sleeps, no audio path.
- `tests/src/core/MidiLearnTest.cpp` - `aNonFiniteDenominatorIsReadAsOne`: NaN denominator
  reads as 1 and `ticksPerBar(sig) >= 6`; `+inf` reads as 32 (RED: INT_MIN for NaN).

4b (procedure step 4b), re-run in round 2 against the committed fix: the product diff
`git diff be86a89e2f HEAD -- src/core/RecordOptions.cpp include/MeterModel.h` was saved to
`.../new-p16-182.r2/logs/fix.patch`, reverse-applied (`git apply -R`, exit 0), rebuilt, and both
new slots FAIL (exit 8; wrapped seek 2147409920 and denominator -2147483648); the patch was then
re-applied (`git apply`, exit 0), rebuilt, and the four-test family passes (exit 0). Logs:
`build-2-red.log`, `test-2-red.log`, `test-3-red.log`, `build-3-green.log`, `test-4-green.log`
in the r2 log folder. The same pair in round 1 (r1 logs `test-12-red-final.log`,
`test-13-red-final.log`, `test-14-green-final.log`) gave the identical results.

Round-2 manifest fix: the round-1 proof manifest named its log artifacts by bare filename, which
the checker resolved inside the worktree where they do not exist. Round 2 re-ran the whole
evidence chain into `.../new-p16-182.r2/logs` and the manifest names those files by absolute
path; no product or test code changed in round 2.

## Commands, logs and EXIT codes

Log folders: round 1 `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-182.r1/logs`; the
round-2 re-run below is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-182.r2/logs`
(same file names where noted).

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (tests only) | `cmake --build build --target RecordingPassTest MidiLearnTest -j4` | 0 | `build-1-red.log` |
| RED `RecordingPassTest` | `ctest -R '^RecordingPassTest$' --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log` |
| RED `MidiLearnTest` | `ctest -R '^MidiLearnTest$' --output-on-failure` (from `build/tests`) | 8 | `test-2-red.log` |
| GREEN build (tests + family) | `cmake --build build --target RecordingPassTest MidiLearnTest TimelineTest TapTempoTest -j4` | 0 | `build-3-green.log` (after a compile fix for the dependent-base template lookup, `build-2-green.log` exit 2) |
| GREEN family | `ctest -R '^(RecordingPassTest\|MidiLearnTest\|TimelineTest\|TapTempoTest)$' --output-on-failure` | 0 | `test-3-green.log` (4/4 passed) |
| Product build | `cmake --build build --target zene -j4` | 0 | `build-4-zene.log`, `build-12-green-final.log` |
| Round-2 evidence (r2 logs) | `cmake --build build --target RecordingPassTest MidiLearnTest TimelineTest TapTempoTest zene -j4` → `ctest -R '^(RecordingPassTest\|MidiLearnTest\|TimelineTest\|TapTempoTest)$' --output-on-failure` (from `build/tests`) | 0 / 0 (4/4 passed) | `build-1-green.log`, `test-1-green.log` |
| Round-2 4b: save patch | `git diff be86a89e2f HEAD -- src/core/RecordOptions.cpp include/MeterModel.h > .../new-p16-182.r2/logs/fix.patch` | 0 | `fix.patch` (73 lines) |
| Round-2 4b reverse-apply | `git apply -R .../new-p16-182.r2/logs/fix.patch` | 0 | (stdout only) |
| Round-2 4b RED build | `cmake --build build --target RecordingPassTest MidiLearnTest -j4` | 0 | `build-2-red.log` |
| Round-2 4b RED tests | `ctest -R '^RecordingPassTest$'` / `'^MidiLearnTest$'` | 8 / 8 | `test-2-red.log`, `test-3-red.log` |
| Round-2 4b re-apply + GREEN | `git apply .../fix.patch` (0); `cmake --build build --target RecordingPassTest MidiLearnTest TimelineTest TapTempoTest zene -j4` (0); `ctest -R '^(RecordingPassTest\|MidiLearnTest\|TimelineTest\|TapTempoTest)$' --output-on-failure` (0, 4/4) | 0 | `build-3-green.log`, `test-4-green.log` |
| Round-2 gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` (8/8 PASS, r2) |
| 4b reverse-apply no-fix | `git apply -R logs/fix.patch` | 0 | (stdout only) |
| 4b RED build | `cmake --build build --target RecordingPassTest MidiLearnTest -j4` | 0 | `build-11-red-final.log` |
| 4b RED tests | `ctest -R '^RecordingPassTest$'` / `'^MidiLearnTest$'` | 8 / 8 | `test-12-red-final.log`, `test-13-red-final.log` |
| 4b re-apply fix | `git apply logs/fix.patch` | 0 | (stdout only) |
| 4b GREEN build | `cmake --build build --target RecordingPassTest MidiLearnTest TimelineTest TapTempoTest zene -j4` | 0 | `build-12-green-final.log` |
| 4b GREEN tests | `ctest -R '^(RecordingPassTest\|MidiLearnTest\|TimelineTest\|TapTempoTest)$' --output-on-failure` | 0 | `test-14-green-final.log` (4/4 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-6.log` (8/8 PASS) |

Earlier gate runs (1-5, `feature-check-1.log` .. `feature-check-5.log`, exit 1) failed only the
`file-length` row: `RecordingPassTest.cpp` measured 513 code lines against the 500 limit (the
file already sat just under it). The new test slot was compressed to fit without dropping any
assertion (final metric 500 code lines, gate PASS). No gate limit or baseline was changed.

## Self-check

- **Regression test fails without / passes with the fix.** Proven by the 4b pairs: round 1
  (exit 8 in `test-12-red-final.log` / `test-13-red-final.log`, exit 0 in
  `test-14-green-final.log`) and re-proven in round 2 against the committed fix (exit 8 in
  r2 `test-2-red.log` / `test-3-red.log`, exit 0 in r2 `test-4-green.log`).
- **Deterministic.** Direct `beginPass`/`countingIn`/`getDenominator` calls at fixed tick
  extremes; no wall-clock, sleeps, devices or audio rendering (the metronome click is not built).
- **Fix at the cause, callers and siblings.** The seek-back cause is in `beginPass` itself (the
  only caller is `Song::playAndRecord`, `src/core/Song.cpp:1151`; `countingIn()` is the only
  reader of the window). The window-end sibling at the old line 232 is widened identically.
  The meter sibling `getDenominator()` now matches `getNumerator()`'s guard exactly, including
  the `+inf` cap at the model max. `TimePos::ticksPerBar(sig)` itself is left alone: with both
  getters in 1..32 it cannot divide by zero or exceed 6144, and widening it would change the
  persisted meter contract.
- **No collateral damage.** Finite meter values, finite play positions and saved projects are
  unaffected: `LocaleHelper` clamps non-finite project text to 0 before the model clamp, and
  every asserted in-range value (`INT_MAX` seek, tick-1000 clamp, the pre-existing
  `aCountInStartsEarlyAndClicksOnlyThroughIt`) is identical before and after. No control
  command added; undo untouched.
- **Realtime.** `beginPass` runs on the UI thread; its stores stay relaxed atomics. Nothing new
  allocates, locks or logs on any thread; `countingIn()` is unchanged.
- **Gates.** `feature_check.py` exit 0, 8/8 PASS (`feature-check-6.log`). Registration: the two
  changed product/test files are recorded in `tests/upstream-modifications.txt` in the same
  commit (see that file for the `new-p16-182` entries); no new product file, so
  `tests/fork-sources.txt` is unchanged.

Verified by running: both new slots RED then GREEN (above), the four-test family green, and
`zene` builds. Unverified: TSan (does not run on this box) - the change adds no shared state
and keeps the existing relaxed-atomic pattern, so no new race is possible by construction.

## Other findings

- `TimePos::ticksPerBar()` (the static, `include/TimePos.h:148`) and
  `TimePos::setTicksPerBar` (`include/TimePos.h:152`) are unchecked: `Song::setTimeSignature`
  mirrors `Song::ticksPerBar()` into the static (`src/core/Song.cpp:419`), which is safe only
  while `TimeSig(const MeterModel&)` reads guarded getters - which it now does on both sides.
  A future unguarded meter reader would re-open the divide-by-zero; not changed here.
- `Timeline::setTicks` (`include/Timeline.h:54`) computes
  `m_elapsedSeconds = ticks * framesPerTick / sampleRate` in float; at `INT_MIN` that is a large
  finite negative, not an overflow, so no change was needed there.
- Pre-existing, not touched: `Engine::audioEngine()->setPunchWindow(true, start, INT_MAX/2)` in
  `beginPass` with a negative `start` publishes a gate that never opens (`end > begin` fails),
  which is the correct fail-closed behaviour for an impossible position.

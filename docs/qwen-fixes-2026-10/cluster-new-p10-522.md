FIXED
# cluster new-p10-522: `Beats(double)` took `std::llround`'s unspecified result

Verdict: **REAL**. `Beats(const double)` converted with an unguarded
`std::llround(beats * 1e6)`. For NaN, either infinity, or any magnitude whose
microbeat count leaves `int64_t`, `std::llround`'s result is *unspecified* (C++
`[c.math.llround]`: the value is not representable as a `long long`), so the
stored count was whatever the hardware conversion left. Measured on this
machine: the unguarded header stores `-9223372036854775808` for `Beats{NaN}` and
`Beats{1e300}` (round 1, `new-p10-522.r1/logs/test-red-1.log`; re-measured this
round in `new-p10-522.r2/logs/test-red-3.log`).

## Round 2: the review point, and what changed

The review found that round 1 broke a value `std::llround` *can* represent:
exactly `-2^63` microbeats (`INT64_MIN`) was clamped to `-INT64_MAX`
(`Beats.hpp:133` in round 1 guarded with `<= -kInt64Bound`, and QA's follow-up
commit `3cb2d1f137` relaxed that to `<` but left the saturation target at
`-kMaxMicroBeats`). Either way a value below the minimum came out one microbeat
*above* the representable minimum, so the map was not monotone at the boundary:

| input (microbeats) | round 1 / QA result | correct result |
|---|---|---|
| `-2^63` exactly | `INT64_MIN` (QA) / `-INT64_MAX` (round 1) | `INT64_MIN` |
| below `-2^63` | `-INT64_MAX` | `INT64_MIN` |

Round 2 saturates to the **endpoints**: `<= -2^63` stores `INT64_MIN`
(`Beats.hpp:136-139`), which is exactly `llround`'s own result at `-2^63`, so the
representable boundary is preserved *and* the map is monotone. `-2^63` itself
keeps `INT64_MIN`; nothing inside the range moves.

Evidence for the review point (`~/.config/kads/zene/state/runs/new-p10-522.r2/logs/`):

- With the QA header in place and the new boundary assertions added, the focused
  test fails: `Actual (microBeatsOf(-std::numeric_limits<double>::infinity())): -9223372036854775807`,
  `Expected (kMinMicroBeats): -9223372036854775808` (`test-red-1.log`, `EXIT=8`).
- After the correction the same test passes (`test-green-1.log`, `EXIT=0`,
  `Totals: 10 passed, 0 failed`).
- The exact boundary is pinned from both sides in
  `beatsFromHugeDoublesSaturate()`: `9223372036854.775` beats is `2^63`
  microbeats (one above the maximum, so `INT64_MAX`) and `-9223372036854.775`
  beats is exactly `-2^63` (so `INT64_MIN`); QA's identical assertion in
  `beatsFromOrdinaryDoublesAreUnchanged()` still passes. A seven-value ordered
  sequence across the boundary must be non-decreasing - that assertion is what
  the QA header fails.

**Sign-flip trade-off, stated:** `INT64_MIN` has no negation in `int64_t`, so
`Beats::operator-()` (`Beats.hpp:50`) and the hidden friend `abs()`
(`Beats.hpp:52`) overflow for that one value. It was already reachable through
the `int64_t` constructor (`Beats{INT64_MIN}`) and through
`fromNetworkByteStream` (`Beats.hpp:101-107`) before this cluster, and no caller
in the vendored Link tree negates or takes `abs()` of a beat count (checked with
`grep` for `abs(Beats` and `-beats`: no product match). Choosing `-INT64_MAX`
instead would keep those two operators total at the cost of moving a
representable value and breaking monotonicity, which is the defect the review
reported. The regression test therefore asserts the sign flip only at the
maximum endpoint. Recorded again under Other findings.

## Defect and round-1 fix (still the cause)

`src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp:35-36` on the base
commit (`git show 34b5e30a24:src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp`):

```cpp
  explicit Beats(const double beats)
    : mValue(std::llround(beats * 1e6))
  {
  }
```

No check existed in this tree: the whole file was read, and `grep` for `isnan`
and `isfinite` over `src/3rdparty/ableton-link/link/` returns only the helper
this cluster adds. x86-64's `cvttsd2si` leaves `INT64_MIN` for NaN and for
out-of-range input; aarch64's `fcvtzs` saturates. Neither is a defined result.

The constructor is Link's conversion point for every floating-point beat count:

- `src/3rdparty/ableton-link/link/include/ableton/Link.ipp:215`, `:223` -
  `beatAtTime()` and `phaseAtTime()` wrap the caller's `double quantum` and the
  resulting beat count in `link::Beats{...}`.
- `Link.ipp:232` `timeAtBeat`, `:243` `requestBeatAtTime`, `:268`/`:275`
  `forceBeatAtTime` - same conversion on the caller's `double beat`/`quantum`.
- Zene's one translation unit that includes Link reaches those calls:
  `src/core/AbletonLinkSession.cpp:92-93` (`beatAtTime(at, quantum)` /
  `phaseAtTime(at, quantum)` in `pointOf`, shared by the audio and application
  paths) and `:114` (`setIsPlayingAndRequestBeatAtTime(..., change.requestBeat, quantum)`,
  where `requestBeat` comes from `src/core/LinkAudioFollower.cpp:293`).

## Fix (current state)

`Beats.hpp:36-39` delegates to a private static helper (`Beats.hpp:109-141`):

```cpp
  static std::int64_t microBeatsFromFloating(const double beats)
  {
    // 2^63: the first double above int64_t's maximum, and exactly -2^63.
    constexpr double kInt64Bound = 9223372036854775808.0;
    constexpr std::int64_t kMaxMicroBeats = (std::numeric_limits<std::int64_t>::max)();
    constexpr std::int64_t kMinMicroBeats = (std::numeric_limits<std::int64_t>::min)();
    const double microBeats = beats * 1e6;
    if (std::isnan(microBeats))
    {
      return 0;
    }
    if (microBeats >= kInt64Bound)
    {
      return kMaxMicroBeats;
    }
    if (microBeats <= -kInt64Bound)
    {
      return kMinMicroBeats;
    }
    return std::llround(microBeats);
  }
```

- NaN stores 0, the neutral beat origin; no ordering claim is possible for it.
- `+inf` and every value at or above `2^63` store `INT64_MAX`; `-inf` and every
  value at or below `-2^63` store `INT64_MIN`. Both endpoints are the nearest
  representable counts, so the stored value is finite, keeps its sign and is
  non-decreasing in the input.
- `-2^63` is representable, and saturating to `INT64_MIN` is the value
  `llround` returns for it, so the boundary does not move (the review point).
- Everything inside the range is bit-for-bit what it was: the last line is the
  same `std::llround` on the same product.
- `9223372036854775808.0` is exactly `2^63`, the first double above `INT64_MAX`;
  it is a power of two, so no literal warning. `(std::numeric_limits<...>::max)()`
  and `(std::numeric_limits<...>::min)()` are parenthesised so a Windows
  `min`/`max` macro cannot break the MSVC build. `#include <limits>` at
  `Beats.hpp:25`. Header-only, in-class: implicitly inline, no ODR/ABI change.

## Callers and siblings checked

- `explicit Beats(const std::int64_t)` (`Beats.hpp:41-44`) unchanged; the test
  pins both of its extremes.
- `operator-()`, `abs()`, `operator+`, `operator-`, `operator%`, `<`, `>`, `==`,
  `!=` untouched. The `INT64_MIN` sign-flip limit is the Round-2 trade-off above.
- `fromNetworkByteStream` (`Beats.hpp:101-107`) builds `Beats` from the wire
  `int64_t` and never went through the double constructor; unchanged.
- `Tempo::microsPerBeat()` (`src/3rdparty/ableton-link/link/include/ableton/link/Tempo.hpp:47-50`)
  has the same `std::llround` shape, but its argument is `60e6 / bpm` and every
  client timeline that reaches it passes through `clampTempo`
  (`ClientSessionTimelines.hpp:33-46`, cluster new-p16-329), which bounds the
  tempo to `[20, 999]`. Different conversion, different domain; Other findings.
- `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Beats.hpp` is
  Carla's own vendored copy of an older Link, built by Carla's Makefiles, not by
  a Zene CMake target; Other findings.

## Realtime

The conversion runs on the audio path (`AbletonLinkSession.cpp:92-93` is shared
with the audio thread's `pointOf`). The fix adds one `std::isnan` and two double
comparisons to a function that already multiplied and rounded: no allocation, no
free, no lock, no wait, no log, no exception.

## Collateral

- No project file, save/load format, control command or undo step is touched.
- In-range beats store exactly the previous value, so old and new projects load
  as before, and no legitimate caller is rejected: the largest in-range beat
  count is 9.22e12 beats (about 2.4e13 years at 120 BPM).
- The exact minimum is preserved (the review point); below it the count saturates
  to the minimum instead of wrapping.

## Regression test

`tests/src/core/AbletonLinkAllocatorTest.cpp` (the existing vendored-Link header
contract target; links `ableton_link`, already held the `clampTempo` contract).
Three slots:

- `beatsFromNonFiniteDoublesAreDefined`
- `beatsFromHugeDoublesSaturate`
- `beatsFromOrdinaryDoublesAreUnchanged`

| path | cases | expected |
|---|---|---|
| normal | `0`, `±3.5`, `1e9`, `6e-7`, `4e-7`, `-6e-7` beats | exactly `llround`'s value: `0`, `±3500000`, `1e15`, `1`, `0`, `-1` |
| normal (round trip) | `Beats{1234.5678}.floating()` | `1234.5678` |
| normal (other ctor/ops) | `Beats{INT64_MAX}`, `Beats{-INT64_MAX}`, `Beats{1.25}±Beats{0.5}` | `INT64_MAX`, `-INT64_MAX`, `1750000`, `750000` |
| minimum boundary | `-9223372036854.775` beats (`-2^63` microbeats) | `INT64_MIN`, llround's own result |
| maximum boundary | `9223372036854.775` beats (`2^63` microbeats) | `INT64_MAX` |
| failure (non-finite) | `NaN`, `+inf`, `-inf` | `0`, `INT64_MAX`, `INT64_MIN` |
| failure (sign flip) | `-Beats{+inf}`, `abs(Beats{+inf})` | `-INT64_MAX`, `INT64_MAX` |
| exhaustion | `1e300`, `-1e300`, `DBL_MAX`, `DBL_LOWEST`, `±9.3e12` beats | `INT64_MAX` / `INT64_MIN`, and `floating()` keeps the sign |
| monotonicity | `-1e300, -9223372036854.775, -3.5, 0, 3.5, 9223372036854.775, 1e300` | non-decreasing |
| reconfiguration | none: the constructor is a pure function of its argument; no session, cache or state | n/a |
| audio thread | reached from `pointOf`; the fix adds only comparisons and one `isnan` | reasoned above; `AbletonLinkSessionTest::audioPeriodDoesNotAllocate` cannot run on this host (pre-existing segfault, Other findings) |
| platform | header-only C++20, no Qt API, no platform `#if`, parenthesised `numeric_limits` and a power-of-two constant for MSVC/LLP64 | built here with GCC 16.2.1 / Qt 6.12.0 |

## Commands and exit codes (round 2)

All paths relative to the worktree; logs in
`~/.config/kads/zene/state/runs/new-p10-522.r2/logs/`.

| step | command | log | EXIT |
|---|---|---|---|
| RED (QA header, new boundary assertions) build | `cmake --build build --target AbletonLinkAllocatorTest -j4` | `build-1-red.log` | 0 |
| RED run | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure -V` | `test-red-1.log` | **8** |
| GREEN build (correction, plus `zene`) | `cmake --build build --target zene AbletonLinkAllocatorTest -j4` | `build-2-green.log` | 0 |
| GREEN run | `cd build/tests && ctest -R AbletonLinkAllocatorTest -V` | `test-green-1.log` | **0** |
| family run | `cd build/tests && ctest -R 'AbletonLink' --output-on-failure` | `test-family-green-2.log` | 8 - 5 of 6 pass, pre-existing `AbletonLinkSessionTest` SEGFAULT |
| gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | **0**, `RESULT: PASS` |

RED output (`test-red-1.log`), quoted:

```
FAIL!  : AbletonLinkAllocatorTest::beatsFromNonFiniteDoublesAreDefined() Compared values are not the same
   Actual   (microBeatsOf(-std::numeric_limits<double>::infinity())): -9223372036854775807
   Expected (kMinMicroBeats)                                        : -9223372036854775808
FAIL!  : AbletonLinkAllocatorTest::beatsFromHugeDoublesSaturate() Compared values are not the same
   Actual   (microBeatsOf(-1e300)): -9223372036854775807
   Expected (kMinMicroBeats)      : -9223372036854775808
Totals: 8 passed, 2 failed, 0 skipped, 0 blacklisted, 0ms
```

GREEN output (`test-green-1.log`, `test-green-2.log`):
`Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted`.

Gate table as printed (`feature-check-1.log`):

```
feature-check kads-new-p10-522 (base 34b5e30a2, 5 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Family run (`test-family-green-2.log`): `AbletonLinkAllocatorTest`,
`AbletonLinkInteropTest` (a real Link session against a peer built from Link's
own API), `AbletonLinkEsp32RunnerTest`, `AbletonLinkWorkDispatcherTest` and
`AbletonLinkContextStopTest` pass. `AbletonLinkSessionTest` stops with
`SKIP : ... this host did not deliver a multicast datagram on 224.76.78.75:20808`
then `Received signal 11 (SIGSEGV)` in `lmms::AbletonLinkSession::numPeers()` -
the pre-existing `QSKIP`-inside-the-helper `joinBoth()`
(`tests/src/core/AbletonLinkSessionTest.cpp:215`), documented in
`docs/qwen-fixes-2026-10/cluster-new-p10-26.md:290-295` and
`cluster-new-p14-150.md:164-168`. This cluster does not touch that file.

## The test catches the bug (step 4b, round 2)

| step | command | log | EXIT |
|---|---|---|---|
| round-2 patch out, reverse | `git diff -- src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp > logs/fix.patch && git apply -R logs/fix.patch` | `fix.patch` (43 lines) | 0 |
| rebuild | `cmake --build build --target AbletonLinkAllocatorTest -j4` | `build-3-redA.log` | 0 |
| run | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure -V` | `test-red-2.log` | **8** |
| whole cluster's header change out, reverse | `git diff 34b5e30a24 -- src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp > logs/fix-all.patch && git apply -R logs/fix-all.patch` | `fix-all.patch` (58 lines) | 0 |
| rebuild | `cmake --build build --target AbletonLinkAllocatorTest -j4` | `build-4-redB.log` | 0 |
| run against the original unguarded header | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure -V` | `test-red-3.log` | **8** |
| restore both patches | `git apply logs/fix-all.patch && git apply logs/fix.patch` | - | 0 and 0 |
| rebuild (fix, plus `zene`) | `cmake --build build --target zene AbletonLinkAllocatorTest -j4` | `build-5-green2.log` | 0 |
| run | `cd build/tests && ctest -R AbletonLinkAllocatorTest -V` | `test-green-2.log` | **0** |

`test-red-2.log` (round-2 change reversed) shows the QA-header values
`-9223372036854775807` where `INT64_MIN` is required; `test-red-3.log` (whole
header change reversed) shows the original defect,
`Actual (microBeatsOf(std::numeric_limits<double>::quiet_NaN())): -9223372036854775808`
against `Expected: 0` and `Actual (microBeatsOf(1e300)): -9223372036854775808`
against `Expected: 9223372036854775807`, `Totals: 8 passed, 2 failed`.
`test-green-2.log` shows `Totals: 10 passed, 0 failed`.

## Round 1 history (superseded evidence, kept for the record)

Round 1 proved the original defect the same way against the unguarded header:
`test-red-1.log` `EXIT=8` / `test-green-2.log` `EXIT=0`, the reverse/apply
cycle `EXIT=0/0/8/0/0/0`, and the same family result, all under
`~/.config/kads/zene/state/runs/new-p10-522.r1/logs/`. Round 1's guard
(`<=` to `-INT64_MAX`) is the one the review corrected; its logs are cited only
for the original defect, not for the current boundary behaviour.

## Registration

`tests/upstream-modifications.txt` declares
`src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp` with the current
reason (endpoint saturation, `-2^63` preserved, monotonicity) and the three
regression test names. The file still ends with a newline (`tail -c 1 | od -c`
shows `\n`). No new product file, so `tests/fork-sources.txt` is unchanged.

## Commit chain

On `bugs/qwen-new-p10-522`, oldest first for this cluster:

- `73bb452fcb` cluster new-p10-522: make Beats(double) saturate instead of taking
  llround's unspecified result (round 1: product fix, three regression slots,
  registration line, report)
- `409d4c8dd0`, `f02457bb2b`, `9ee2045bf0`, `541c1670bb`, `05bec3af78`,
  `63186b570d`, `3cb2d1f137` - report-only commits, plus the QA correction
  `3cb2d1f137 qa-fix(new-p10-522): preserve minimum representable beats`
  (relaxed the guard to `<`, added the boundary assertion)
- the round-2 fix commit named `cluster new-p10-522` (endpoint saturation,
  the monotonicity assertion, the registration reason, this report)

Every commit after the round-2 fix commit touches this report only, so `src`
and `tests` are identical to that commit; `git status --porcelain` is empty.

## Self-check

`submit_check.py <worktree> new-p10-522` printed `RESULT: PASS - submit` on every
run (`logs/submit-check-*.log`, all `EXIT=0`; round-1 runs are in the `r1` log
folder). It asks:

1. **The regression test fails with the product change reverted and passes with
   it.** Round 2, both ways: with the round-2 patch reversed the test is
   `EXIT=8` (`test-red-2.log`, `Actual ... : -9223372036854775807`,
   `Expected: -9223372036854775808`) and after restoring it `EXIT=0`
   (`test-green-2.log`, `Totals: 10 passed, 0 failed`); with the whole cluster's
   header change reversed the test is `EXIT=8` (`test-red-3.log`, the original
   NaN/`1e300` defect) and `EXIT=0` after restoration.
2. **The test is deterministic.** It constructs `Beats` from literal doubles and
   compares `microBeats()`: no clock, thread, timer, socket, file or `qWait`, and
   no seam is needed because `Beats(double)` is a pure function. Inputs are
   IEEE-754 constants (`NaN`, `±inf`, `DBL_MAX`, `DBL_LOWEST`, `1e300`, `±9.3e12`,
   `±9223372036854.775`, `±3.5`, `1e9`, `±6e-7`, `4e-7`) and every expected value
   is an exact integer; the two RED runs and the two GREEN runs report identical
   totals.
3. **The fix is at the cause and complete.** The only product line removed is the
   unguarded `std::llround`; the constructor delegates to one private helper in
   the same header and one `#include <limits>` was added. Siblings and callers
   are listed in "Callers and siblings checked", with `Link.ipp:215`, `:223`,
   `:232`, `:243`, `:268`, `:275` and `AbletonLinkSession.cpp:92-93`, `:114` as
   the paths into it; `Tempo::microsPerBeat()` is bounded by `clampTempo` and is
   a different conversion (Other findings).
4. **No collateral damage.** `beatsFromOrdinaryDoublesAreUnchanged` pins that
   every in-range value keeps exactly `llround`'s result and passed both with and
   without the product change (`test-red-3.log` and `test-green-2.log` both show
   it `PASS`). The minimum boundary the review named is preserved
   (`-9223372036854.775` beats to `INT64_MIN`, passing in both RED and GREEN
   runs). No project format, save path, control command, undo step or other
   registration line changed, and no legitimate caller is rejected: the largest
   in-range beat count is 9.22e12 beats.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
   FIXED. The evidence that it was real is `Beats.hpp:35-36` on the base commit,
   the measured `-9223372036854775808` the unguarded header stores for `NaN` and
   `1e300` (`test-red-3.log`), and C++ `[c.math.llround]`.

No test was skipped or weakened: no `QSKIP`/`QEXPECT_FAIL` is added anywhere, and
the diff adds assertions (endpoint values, the exact boundary from both sides,
monotonicity) rather than removing any.

## Other findings

* `src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp:50-52`:
  `operator-()` and `abs()` overflow for an `INT64_MIN` microbeat count. That
  value is reachable through the `int64_t` constructor and
  `fromNetworkByteStream` (pre-existing), and now also as the saturation of a
  below-range double. No caller in the vendored Link tree negates or takes
  `abs()` of a beat count (`grep` for `abs(Beats` and `-beats`: no product
  match). Fixing those operators is a separate change.
* `src/3rdparty/ableton-link/link/include/ableton/link/Tempo.hpp:47-50`:
  `microsPerBeat()` calls `std::llround(60. * 1e6 / bpm())`, the same unguarded
  shape. Not reachable from a session timeline (`clampTempo` bounds `bpm` to
  `[20, 999]` first); a `Tempo{0.}` would be a separate defect.
* `tests/src/core/AbletonLinkSessionTest.cpp:215`: `QSKIP` inside the helper
  `joinBoth()` lets the slot continue and dereference the never-created
  `m_a`/`m_b`, so the test SEGFAULTs on this host instead of skipping.
  Pre-existing (`cluster-new-p10-26.md:290-295`); repairing a test is not this
  job.
* `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Beats.hpp`
  carries the same unguarded `llround`. Carla's own vendored Link copy, built by
  Carla's Makefiles, outside this vendor tree; left untouched.
* `src/3rdparty/ableton-link/README.lmms:66` still says "Local modifications:
  three, deliberate" and `:83-84` "Every other file is a byte-identical copy",
  which stopped being true when cluster new-p16-329 patched
  `ClientSessionTimelines.hpp` and is now one file further out. `MANIFEST.tsv`
  intentionally still records the upstream blobs.

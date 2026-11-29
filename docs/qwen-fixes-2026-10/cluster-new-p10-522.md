FIXED
# cluster new-p10-522: `Beats(double)` took `std::llround`'s unspecified result

QA correction: exactly -2^63 microbeats is representable and is preserved;
only values below that boundary saturate to -INT64_MAX. The original fix
also clamped that boundary, so QA corrected the guard and added a test.
The historical evidence below describes the original submission.

Verdict: **REAL**. `Beats(const double)` converted the value with an unguarded
`std::llround(beats * 1e6)`. For NaN, either infinity, or any magnitude whose
microbeat count leaves `int64_t`, `std::llround`'s result is *unspecified* (C++
`[c.math.llround]`: the value is not representable as a `long long`), so the
stored microbeat count was whatever the hardware conversion happened to leave in
the register. This run measured it: with the pre-fix header the value was
`-9223372036854775808` for `Beats{NaN}` and for `Beats{1e300}`.

## Defect and before-fix code

`src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp:35-36` on the base commit
(`git show HEAD:src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp`). The
finding's line 32 points at the `{` that opens `struct Beats`; the constructor is
two lines below it, and this fix moves it to 36-39 by adding one include:

```cpp
  explicit Beats(const double beats)
    : mValue(std::llround(beats * 1e6))
  {
  }
```

No check existed in this tree: the whole file was read, and this session's
`grep` for `isnan` and for `isfinite` over `src/3rdparty/ableton-link/link/`
returns only the helper this fix adds (`Beats.hpp:125`).

x86-64's `cvttsd2si` returns the "integer indefinite" value `INT64_MIN` for NaN
and for out-of-range input, aarch64's `fcvtzs` saturates, and neither is a value
this type may claim. The constructor is Link's conversion point for every
floating-point beat count:

- `src/3rdparty/ableton-link/link/include/ableton/Link.ipp:215`, `:223` -
  `beatAtTime()` and `phaseAtTime()` wrap their caller's `double quantum` and
  the resulting beat count in `link::Beats{...}`.
- `Link.ipp:232` `timeAtBeat`, `:243` `requestBeatAtTime`, `:268`/`:275`
  `forceBeatAtTime` - same conversion on the caller's `double beat`/`double quantum`.
- Zene's one translation unit that includes Link reaches those calls:
  `src/core/AbletonLinkSession.cpp:92-93` (`beatAtTime(at, quantum)` /
  `phaseAtTime(at, quantum)` inside `pointOf`, which the audio path shares) and
  `:114` (`setIsPlayingAndRequestBeatAtTime(..., change.requestBeat, quantum)`,
  where `requestBeat` comes from `src/core/LinkAudioFollower.cpp:293`
  `playHeadBeats(...)`).

So the conversion is on the beat/phase path, and a non-finite or absurd beat
number became an arbitrary `int64_t` rather than a defined one.

## Fix

`src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp:36-39` now delegates to a private
static helper (`Beats.hpp:109-138`):

```cpp
  static std::int64_t microBeatsFromFloating(const double beats)
  {
    // 2^63: the first double above int64_t's maximum, and exactly -2^63.
    constexpr double kInt64Bound = 9223372036854775808.0;
    constexpr std::int64_t kMaxMicroBeats = (std::numeric_limits<std::int64_t>::max)();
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
      return -kMaxMicroBeats;
    }
    return std::llround(microBeats);
  }
```

Choices, and why each is safe:

- **NaN stores 0**, the neutral beat origin. No ordering claim is possible for NaN.
- **`+inf` / `-inf` saturate to `+INT64_MAX` / `-INT64_MAX`**, so ordering is
  preserved: `-inf < every finite value < +inf`.
- **Saturation is symmetric (`±INT64_MAX`, not `INT64_MIN`)** so that the two
  siblings that flip the sign of a stored value - `operator-()` (`Beats.hpp:50`)
  and the hidden friend `abs()` (`Beats.hpp:52`) - stay defined for a clamped
  value. Clamping the negative side to `INT64_MIN` would have handed those
  operators a value whose negation is signed overflow.
- **Every value inside the range is bit-for-bit what it was**: the last line is
  the same `std::llround` call on the same product, reached only when
  `|beats * 1e6| < 2^63`.
- `9223372036854775808.0` is exactly `2^63`, the first double above `INT64_MAX`;
  it is a power of two, so no rounding or literal warning (I deliberately do not
  write `-9223372036854775808.0`, which is not a representable *integer* literal
  form). `(std::numeric_limits<std::int64_t>::max)()` is parenthesised so a
  Windows `min`/`max` macro cannot break the MSVC build.
- `#include <limits>` added next to `<cmath>` (`Beats.hpp:25`). Header-only,
  in-class definition: implicitly inline, no ODR or ABI change.

## Callers and siblings checked

- `explicit Beats(const std::int64_t)` (`Beats.hpp:41-44`) is unchanged, and the
  regression test pins it at both extremes.
- `operator+`, `operator-`, `operator%`, `<`, `>`, `==`, `!=`, `abs`, unary `-`
  are untouched.
- `fromNetworkByteStream` (`Beats.hpp:101-107`) builds `Beats` from the wire
  `int64_t`, which never went through the double constructor; unchanged.
- `Tempo::microsPerBeat()` (`src/3rdparty/ableton-link/link/include/ableton/link/Tempo.hpp:47-50`)
  has the same `std::llround` shape, but its argument is `60e6 / bpm`, and every
  client timeline that reaches it passes through `clampTempo`
  (`ClientSessionTimelines.hpp:33-46`, cluster new-p16-329), which bounds the
  tempo to `[20, 999]`. It is a different conversion with a different domain, so
  it is not part of this fix; see Other findings.
- `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Beats.hpp` is
  Carla's own vendored copy of an older Link, built by Carla's Makefiles, not by
  any Zene CMake target. See Other findings.

## Realtime

The conversion runs on the audio path (`AbletonLinkSession.cpp:92-93` is shared
by the audio and application paths, and `pointOf` is called from
`LinkAudioFollower`). The fix adds one `std::isnan` and two double comparisons to
a function that already multiplied and rounded. Nothing allocates, frees, locks,
waits or logs; no exception is thrown; `<cmath>` and `<limits>` were already
compiled into this TU through the same header set.

## Collateral

- No project file, save/load format, control command or undo step is touched.
- In-range beats store exactly the previous value, so old and new projects load
  the same, and no legitimate caller is rejected: the largest possible in-range
  beat count is 9.22e12 beats (≈2.4e13 years at 120 BPM), far beyond any session.
- Behaviour outside the NaN/±inf/out-of-range cases is unchanged.

## Regression test

Test file: `tests/src/core/AbletonLinkAllocatorTest.cpp` (the existing
vendored-Link header contract target; it already links `ableton_link` and already
held the `clampTempo` contract from cluster new-p16-329). Three new slots:

- `beatsFromNonFiniteDoublesAreDefined`
- `beatsFromHugeDoublesSaturate`
- `beatsFromOrdinaryDoublesAreUnchanged`

Test matrix:

| path | cases | expected |
|---|---|---|
| normal | `0`, `±3.5`, `1e9`, `6e-7`, `4e-7`, `-6e-7` beats | exactly `llround`'s value: `0`, `±3500000`, `1e15`, `1`, `0`, `-1` |
| normal (round trip) | `Beats{1234.5678}.floating()` | `1234.5678` |
| normal (other ctor/ops) | `Beats{INT64_MAX}`, `Beats{-INT64_MAX}`, `Beats{1.25}±Beats{0.5}` | `INT64_MAX`, `-INT64_MAX`, `1750000`, `750000` |
| failure (non-finite) | `NaN`, `+inf`, `-inf` | `0`, `INT64_MAX`, `-INT64_MAX` |
| failure (sign flip) | `-Beats{-inf}`, `abs(Beats{-inf})` | `INT64_MAX` (no overflow) |
| exhaustion (out of `int64_t`) | `1e300`, `-1e300`, `DBL_MAX`, `DBL_LOWEST`, `±9.3e12` beats | `±INT64_MAX`, and `floating()` keeps the sign |
| reconfiguration | none: the constructor is a pure function of its argument, with no session, cache or state to reconfigure | n/a |
| audio thread | the conversion is reached from `pointOf`; the fix adds only two comparisons and one `isnan`, allocates/locks/logs nothing | reasoned above; `AbletonLinkSessionTest::audioPeriodDoesNotAllocate` cannot run on this host (pre-existing segfault, Other findings) |
| platform | header-only C++20, no Qt-6-only API, no platform `#if`; parenthesised `numeric_limits::max()` and a power-of-two double constant for MSVC/LLP64 | built here with GCC 16.2.1 / Qt 6.12.0 |

## Commands and exit codes

Every command below was run in this session; `EXIT=` is the value the shell
reported (or the last `EXIT=` line inside the named log in
`~/.config/kads/zene/state/runs/new-p10-522.r1/logs/`).

| step | command | log | EXIT |
|---|---|---|---|
| RED build (test added, product unpatched) | `cmake --build build --target AbletonLinkAllocatorTest -j4` | `build-2.log` | 0 |
| RED run | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure` | `test-red-1.log` | 8 |
| GREEN build (fix, plus `zene`) | `cmake --build build --target zene AbletonLinkAllocatorTest -j4` | `build-3.log` | 0 |
| GREEN run | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure` | `test-green-1.log` | 0 |
| GREEN run, slot list | `cd build/tests && ctest -R AbletonLinkAllocatorTest -V` | `test-green-verbose-1.log` | 0 |
| family build | `cmake --build build --target AbletonLinkContextStopTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkSessionTest AbletonLinkInteropTest -j4` | `build-family-1.log` | 0 |
| family run | `cd build/tests && ctest -R 'AbletonLink' --output-on-failure` | `test-family-green-1.log` | 8 (5 of 6 pass; `AbletonLinkSessionTest` SEGFAULT, pre-existing) |

RED output (`test-red-1.log`), quoted:

```
FAIL!  : AbletonLinkAllocatorTest::beatsFromNonFiniteDoublesAreDefined() Compared values are not the same
   Actual   (microBeatsOf(std::numeric_limits<double>::quiet_NaN())): -9223372036854775808
   Expected (qint64{0})                                             : 0
FAIL!  : AbletonLinkAllocatorTest::beatsFromHugeDoublesSaturate() Compared values are not the same
   Actual   (microBeatsOf(1e300)): -9223372036854775808
   Expected (kMaxMicroBeats)     : 9223372036854775807
Totals: 8 passed, 2 failed, 0 skipped, 0 blacklisted, 3ms
```

GREEN output (`test-green-verbose-1.log`, `test-green-2.log`):
`Totals: 10 passed, 0 failed, 0 skipped, 0 blacklisted`.

Family run (`test-family-green-1.log`): `Passed` for `AbletonLinkAllocatorTest`,
`AbletonLinkInteropTest` (a real Link session against a peer built from Link's
own API, 20.1 s), `AbletonLinkEsp32RunnerTest`, `AbletonLinkWorkDispatcherTest`,
`AbletonLinkContextStopTest`. `AbletonLinkSessionTest` stops with
`SKIP : ... this host did not deliver a multicast datagram on 224.76.78.75:20808`
then `Received signal 11 (SIGSEGV)` inside `lmms::AbletonLinkSession::numPeers()`.
That is the pre-existing `joinBoth()`-`QSKIP`-in-a-helper defect documented in
`docs/qwen-fixes-2026-10/cluster-new-p10-26.md:290-295` and
`docs/qwen-fixes-2026-10/cluster-new-p14-150.md:164-168`. This cluster does not
touch that test file (`git show --stat 73bb452fcb` lists `Beats.hpp`, the
allocator test, the registry line and this report), and the faulting instruction
is a load through a null `this` (`mov (%rdi),%rax`, "accessing address
0x0000000000000000").

## The test catches the bug (step 4b)

| step | command | log | EXIT |
|---|---|---|---|
| write the patch, reverse it | `git diff -- src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp > logs/fix.patch && git apply -R logs/fix.patch` | `fix.patch` (58 lines) | 0 |
| rebuild with the pre-fix header | `cmake --build build --target zene AbletonLinkAllocatorTest -j4` | `build-4-red.log` | 0 |
| run with the pre-fix header | `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure -V` | `test-red-2.log` | 8 |
| restore the fix | `git apply logs/fix.patch` | `fix.patch` | 0 |
| rebuild with the fix | `cmake --build build --target zene AbletonLinkAllocatorTest -j4` | `build-5-green.log` | 0 |
| run with the fix | `cd build/tests && ctest -R AbletonLinkAllocatorTest -V` | `test-green-2.log` | 0 |

`test-red-2.log` shows the same two failures (`Actual ... : -9223372036854775808`,
`Totals: 8 passed, 2 failed`); `test-green-2.log` shows
`Totals: 10 passed, 0 failed`.

## Gates

| gate | command | log | EXIT |
|---|---|---|---|
| feature_check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 |
| submit_check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-522` | `submit-check-1.log` .. `submit-check-4.log` | 0 on every run; each ends `RESULT: PASS - submit` |

Table as printed:

```
feature-check kads-new-p10-522 (base 34b5e30a2, 3 changed files; ...)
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

Registration: the changed inherited file is declared in
`tests/upstream-modifications.txt` (new final line, path
`src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp`, reason "cluster new-p10-522: local Zene patch
to Beats(double) ..." with the regression test names). The file still ends with a
newline (`tail -c 1 | od -c` → `\n`). No new product file was added, so
`tests/fork-sources.txt` is unchanged.

## Commit chain

On `bugs/qwen-new-p10-522`, oldest first:

- `73bb452fcb` `cluster new-p10-522: make Beats(double) saturate instead of
  taking llround's unspecified result` - the vendored-header fix, the three
  regression slots, the `tests/upstream-modifications.txt` line and this report
  (`git show --stat 73bb452fcb`: 4 files, 399 insertions, 3 deletions; the three
  deletions are two lines of the test file's own leading comment and the old
  `llround` line)
- `409d4c8dd0` `cluster new-p10-522: answer submit_check in the report` - this
  Self-check section and the evidence citations only; no product code
- `f02457bb2b` `cluster new-p10-522: cite the final submit_check run in the
  report` - the gates table's `submit_check` row and this section's opener; no
  product code
- `9ee2045bf0` `cluster new-p10-522: list the report-only commits`; no product
  code

Every commit after `73bb452fcb` touches this report only. `git diff --stat
73bb452fcb HEAD -- src tests` prints nothing (no product or test change after
the fix commit), and `git status --porcelain` is empty.


## Self-check

`submit_check.py <worktree> new-p10-522` printed `RESULT: PASS - submit` on
every run made this session (`logs/submit-check-1.log` .. `submit-check-4.log`,
all `EXIT=0`; the later runs are after this section was written) and asked five
questions. Answers, in the order it asked them:

1. **The regression test fails with the product change reverted and passes with
   it.** Reverted with `git diff -- src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp > logs/fix.patch && git apply -R logs/fix.patch`
   (`EXIT=0`), rebuilt (`build-4-red.log`, `EXIT=0`), ran
   `cd build/tests && ctest -R AbletonLinkAllocatorTest --output-on-failure -V`
   -> **`EXIT=8`**, `Totals: 8 passed, 2 failed`, `Actual (microBeatsOf(std::numeric_limits<double>::quiet_NaN())): -9223372036854775808`
   (`test-red-2.log`). Restored with `git apply logs/fix.patch` (`EXIT=0`),
   rebuilt (`build-5-green.log`, `EXIT=0`), ran the same ctest -> **`EXIT=0`**,
   `Totals: 10 passed, 0 failed` (`test-green-2.log`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It
   constructs `Beats` from literal doubles and compares `microBeats()`; there is
   no clock, thread, timer, socket, file or `qWait`, and no seam is needed
   because `Beats(double)` is a pure function of its argument. The inputs are
   IEEE-754 constants (`NaN`, `+/-inf`, `DBL_MAX`, `DBL_LOWEST`, `1e300`,
   `+/-9.3e12`, `+/-3.5`, `1e9`, `6e-7`, `4e-7`, `-6e-7`) and every expected value
   is an exact integer. The two pre-fix runs agree (`test-red-1.log`,
   `test-red-2.log`: same two slots, same actual values) and the three post-fix
   runs agree (`test-green-verbose-1.log` and `test-green-2.log`:
   `Totals: 10 passed, 0 failed`; `test-green-1.log`: `100% tests passed out
   of 1`).
3. **The fix is at the cause and complete.** The cause is the unguarded
   `std::llround` line (`Beats.hpp:36` at base), the only product line removed;
   the constructor now delegates to a new private helper in the same header and
   one `#include <limits>` was added there. Every other `Beats` member is
   untouched. Siblings checked: the `int64_t` constructor (`Beats.hpp:41-44`),
   `operator-()` / `abs()` (`:50`, `:52`), the arithmetic and comparison
   operators, and `fromNetworkByteStream` (`:101-107`). Callers checked:
   `Link.ipp:215`, `:223`, `:232`, `:243`, `:268`, `:275` and Zene's
   `AbletonLinkSession.cpp:92-93`, `:114`; `Tempo::microsPerBeat()`
   (`Tempo.hpp:47-50`) is the same shape but is bounded by `clampTempo`
   (`ClientSessionTimelines.hpp:33-46`) and is a different conversion, so it is
   reported under Other findings rather than changed here. The full list is the
   "Callers and siblings checked" section above.
4. **No collateral damage.** `beatsFromOrdinaryDoublesAreUnchanged` pins that
   every in-range value keeps exactly `llround`'s result, and it **passed with
   the pre-fix header too** (`test-red-1.log`: `PASS : ... beatsFromOrdinaryDoublesAreUnchanged()`),
   so the fix adds nothing but saturation. No project format, save path, control
   command, undo step or registration file other than the one
   `tests/upstream-modifications.txt` line changed; nothing rejects a legitimate
   value, since the largest in-range beat count is 9.22e12 beats (about 2.4e13
   years at 120 BPM). The vendored-Link family stays green except the
   pre-existing `AbletonLinkSessionTest` segfault (`test-family-green-1.log`):
   5 of 6 pass, including `AbletonLinkInteropTest`, which runs a real Link
   session against a peer built from Link's own API.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
   FIXED. The evidence that it was real is `Beats.hpp:35-36` on the base commit
   (unguarded `std::llround`), the measured `-9223372036854775808` the pre-fix
   header stores for `NaN` and `1e300`, and C++ `[c.math.llround]`: the result is
   unspecified when the value is not representable as `long long`.

No test was skipped or weakened: the regression file's diff deletes two lines of
its own leading comment and adds the three slots, the helper `microBeatsOf()`
and `kMaxMicroBeats`; every existing assertion is byte-identical
(`git show 73bb452fcb -- tests/src/core/AbletonLinkAllocatorTest.cpp`).

## Other findings

* `src/3rdparty/ableton-link/link/include/ableton/link/Tempo.hpp:47-50`:
  `microsPerBeat()` calls `std::llround(60. * 1e6 / bpm())`, the same
  unguarded shape. It is not reachable from a session timeline (`clampTempo`
  bounds `bpm` to `[20, 999]` first), and a `Tempo{0.}` would be a separate
  defect with a separate domain, so it is left as it is.
* `src/3rdparty/ableton-link/link/include/ableton/link/Beats.hpp:50-52`:
  `operator-()` and `abs()` overflow for the `INT64_MIN` microbeat count a
  caller can still pass to the `int64_t` constructor (or produce with
  `operator+`/`operator-` of large values). Pre-existing, a different entry
  point, not changed here; the double constructor no longer produces
  `INT64_MIN`.
* `tests/src/core/AbletonLinkSessionTest.cpp:215`: `QSKIP` inside the helper
  `joinBoth()` lets the slot continue and dereference the never-created
  `m_a`/`m_b`, so the test SEGFAULTs on this host instead of skipping. Pre-existing
  (documented in `docs/qwen-fixes-2026-10/cluster-new-p10-26.md:290-295`);
  repairing a test is not this job.
* `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Beats.hpp`
  carries the same unguarded `llround`. It is Carla's own vendored Link copy,
  built by Carla's Makefiles rather than by a Zene CMake target, and outside
  this vendor tree; left untouched.
* `src/3rdparty/ableton-link/README.lmms:66` still says "Local modifications:
  three, deliberate" and `:83-84` "Those three files therefore differ from their
  MANIFEST.tsv blobs ... Every other file is a byte-identical copy.",
  which stopped being true when cluster new-p16-329 patched
  `ClientSessionTimelines.hpp` and is now one file further out. Not changed
  here to keep the diff on the defect; `MANIFEST.tsv` intentionally still
  records the upstream blobs.

FIXED

Cluster new-p9-230 — "Float approximate equality is effectively exact at ordinary magnitudes" (`include/lmms_math.h`)

**Verdict: REAL and fixed.** `approximatelyEqual` compared two floats with an absolute threshold only. `F_EPSILON`
is `1.0e-10f` (`include/lmms_constants.h:35`), while one ULP at 1.0 is `1.1920929e-07` — 1192 times larger — so the
helper was plain `x == y` for every magnitude above about `1e-3`. The regression test is RED on the original code and
GREEN after the fix; the product change is one function in `include/lmms_math.h`, and `F_EPSILON` is untouched.

## The defect

Pre-fix `include/lmms_math.h:49-52`:

```cpp
inline bool approximatelyEqual(float x, float y) noexcept
{
	return x == y || std::abs(x - y) < F_EPSILON;
}
```

Measured on this machine (`probe-1.log`, a standalone compile of the current header text plus
`include/lmms_constants.h:35`):

```
F_EPSILON            = 1.00000001e-10
FLT_EPSILON (1 ULP@1)= 1.1920929e-07
next float after 1.0 = 1.00000012
diff                 = 1.1920929e-07 (x1192 F_EPSILON)
approximatelyEqual(1.0f, nextafter(1.0f)) = 0
approximatelyEqual(nextafter(1.0f), 1.0f) = 0
approximatelyEqual(1e6f, nextafter(1e6f)) = 0 (diff 0.0625)
```

The contract the helper is meant to honour is its name plus the pointer to it in
`include/lmms_constants.h:33-34` ("Prefer using `approximatelyEqual()` from lmms_math.h rather than using this
directly"). A tolerance helper that is exact above `1e-3` cannot serve that role. Every call site asks the same
"is this still the same value?" question:

| Call site | What the answer decides |
|---|---|
| `src/core/AutomatableModel.cpp:775` | whether a model whose step is 1 rounds a controller-driven value to whole units (`std::round`) |
| `src/core/NotePlayHandle.cpp:759` | whether to re-seat the note's base detuning and recompute frequency from automation |
| `src/core/Oscillator.cpp:551` | whether the phase offset really changed before re-seating `m_phase` |
| `src/gui/widgets/FloatModelEditorBase.cpp:471`, `:478` | whether a drag position snaps the model value, or accumulates in `m_leftOver` |
| `src/gui/widgets/Fader.cpp:839` | whether the 0 dB tick is drawn with the zero pen |
| `plugins/Eq/EqCurve.cpp:69` | whether a frequency is zero before `log10` |

## Fix

`include/lmms_math.h:48-65` (post-fix; the function body is lines 55-65):

```cpp
inline bool approximatelyEqual(float x, float y) noexcept
{
	if (x == y) { return true; }
	const float diff = std::abs(x - y);
	if (diff < F_EPSILON) { return true; }
	// Headroom for values that took different rounding paths, in ULPs at the larger magnitude.
	constexpr float ulps = 4.f;
	const float tolerance = ulps * std::numeric_limits<float>::epsilon() * std::max(std::abs(x), std::abs(y));
	// An infinite operand makes the tolerance infinite; that is not "near" a finite value.
	return std::isfinite(diff) && diff <= tolerance;
}
```

Choices, and why they are minimal:

- **The absolute floor keeps its exact old form.** `diff < F_EPSILON` is the same strict comparison the old second
  term used, so every pair that was approximately equal before still is, and the near-zero behaviour (where
  `F_EPSILON` is the meaningful scale) is unchanged. `approximatelyEqual(0.0f, 1.0e-11f)` is still true and
  `approximatelyEqual(0.0f, 1.0e-9f)` still false (pinned by `ApproximatelyEqualKeepsDistinctValuesTest`).
- **Four ULPs at the larger magnitude.** `epsilon * max(|x|, |y|)` is at least one ULP of the larger operand for
  every binade, so adjacent floats compare equal everywhere; four gives headroom for a couple of roundings, and is
  far below any real parameter granularity (a 0.001 Hz step at 440 Hz or a one-unit step at 1e6 stays distinct).
- **`F_EPSILON` itself is not changed.** `include/BasicFilters.h:222` and `:654` use it as a denormal/"too small to
  matter" floor for filter state, and `src/core/RackNodes.cpp:51` uses it to decide whether a block holds signal.
  Raising it would change filter output and silence detection — collateral damage the finding does not ask for.
- **Non-finite operands stay unequal.** `x == y` keeps `inf == inf` true and `NaN` false; the `std::isfinite(diff)`
  guard stops `inf` vs a finite operand comparing equal through an infinite tolerance (`ApproximatelyEqualNonFiniteValuesTest`).

Widening only: for `x != y`, the new code returns true exactly when the old code returned true (`diff < F_EPSILON`) or
when the two values are within four ULPs. No pair that compared equal before now compares unequal, so no caller's
existing "equal" decision changes.

### Siblings and callers checked

- **`roundAt` (`include/lmms_math.h:268-273`)** is the other tolerance helper in this header. Its threshold is
  `F_EPSILON * |stepSize|`, i.e. relative to the model's step, and its only caller is
  `AutomatableModel::fittedValue` (`src/core/AutomatableModel.cpp:646-648`), which snaps a value to `maxValue`,
  `minValue` and `0`. Widening it would change how every model's stored value snaps at those three points, which is
  outside this finding, so it is deliberately unchanged and no caller of it was touched.
- **`F_EPSILON`'s other users** (`include/BasicFilters.h:222`, `:654`, `src/core/RackNodes.cpp:51`) are denormal and
  silence thresholds, not equality tests; unchanged.
- **No duplicate helper** exists in the tree (a search for `isApproximately`, `nearlyEqual` and `nearly_equal`
  finds nothing outside vendored Carla/JUCE, which has its own separate `approximatelyEqual` in
  `plugins/CarlaBase/...juce_MathsFunctions.h` and is not on any LMMS path).
- **No `double` overload** is introduced: there is none today and no caller passes a `double` that is not already
  converted to `float` (`Fader.cpp:839` passes a `float` loop variable).

## Regression test

`tests/src/core/MathTest.cpp` (the existing test file for `lmms_math.h`), three slots:

| Test | Purpose | RED / GREEN |
|---|---|---|
| `ApproximatelyEqualAdjacentFloatsTest` (line 193) | the finding's case at 1e-4 … 1e6, both directions, positive and negative magnitudes | RED → GREEN |
| `ApproximatelyEqualKeepsDistinctValuesTest` (line 212) | 0.001 at 1.0, ~84 ULPs at 1.0, 0.001 Hz at 440 Hz, 16 ULPs at 1e6, 1e-9 vs 0 stay distinct; the `F_EPSILON` floor is kept | PASS both (no-collateral guard, not the proof) |
| `ApproximatelyEqualNonFiniteValuesTest` (line 236) | `±inf`, `NaN`, `FLT_MAX` and its neighbour, denormals | RED → GREEN |

RED output (`test-1-red.log`, and again in `test-3-proof-red.log` after the product change was reversed):

```
FAIL!  : MathTest::ApproximatelyEqualAdjacentFloatsTest() 'approximatelyEqual(value, up)' returned FALSE. (neighbour of 0.001000)
   Loc: [../../tests/src/core/MathTest.cpp(203)]
FAIL!  : MathTest::ApproximatelyEqualNonFiniteValuesTest() 'approximatelyEqual(max, std::nextafter(max, 0.0f))' returned FALSE. ()
   Loc: [../../tests/src/core/MathTest.cpp(252)]
Totals: 13 passed, 2 failed, 0 skipped, 0 blacklisted, 85ms
```

GREEN direct run (`test-6-direct.log`): `Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted`.

### Test matrix

| Path | Case | Covered by |
|---|---|---|
| Normal (finding) | 1.0f vs its next representable float | `ApproximatelyEqualAdjacentFloatsTest` (RED before the fix) |
| Normal, other magnitudes | 1e-3, 0.1, 0.5, 2, 3.5, 440, 48000, 1e6, -1, -440, both directions | same test |
| Failure (must stay distinct) | 0.001 at 1.0; 1e-5 at 1.0; 0.001 Hz at 440; 1.0 at 1e6; 1e-9 vs 0; 1 vs 2; -1 vs 1 | `ApproximatelyEqualKeepsDistinctValuesTest` |
| Exhaustion | `FLT_MAX` and its neighbour; denormals; `±inf`; `NaN` | `ApproximatelyEqualNonFiniteValuesTest` |
| Reconfiguration | not applicable: pure function, no state, no rate or config input | — |
| Audio thread | pure arithmetic, inline, no allocation/lock/log/signal; the two audio-path callers (`Oscillator::recalcPhase`, `NotePlayHandle::processTimePos`) call it unchanged, and `processTimePos` now takes the "equal" branch (which avoids a `setValue`) marginally more often | by reading |
| Platform | C++20 `<cmath>`/`<limits>` only; `std::numeric_limits<float>::epsilon()` is 1.19e-7 on every conforming target (IEEE-754 binary32), no Qt API added | by reading; builds with `-Wall -Werror` |

## Evidence (exact commands and EXIT codes)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-230.r1/logs/`. Builds ran with
`CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp` (the default ccache temp dir is not writable from this sandbox, as in
previous clusters).

| Step | Command | EXIT | Log |
|---|---|---|---|
| Reproduction | `g++ -std=c++20 -O2 -o probe probe.cpp && ./probe` (copy of the pre-fix header text) | 0 | `probe-1.log` |
| RED build (original header, new test) | `cmake --build build --target MathTest -j4` | 0 | `build-1.log` |
| RED run | `cd build/tests && ctest -R '^MathTest$' --output-on-failure` | 8 | `test-1-red.log`: 2 of 15 slots failed |
| GREEN build (fixed header) | `cmake --build build --target MathTest -j4` | 0 | `build-2.log` |
| GREEN run | `cd build/tests && ctest -R '^MathTest$' --output-on-failure` | 0 | `test-2-green.log`: 100% passed, 1 of 1 |
| Proof 1: save the product patch | `git diff -- include/lmms_math.h > .../logs/fix.patch` | 0 | `fix.patch` |
| Proof 2: revert it | `git apply -R .../logs/fix.patch` | 0 | — |
| Proof 3: RED with it reverted | `cmake --build build --target MathTest -j4`, then ctest as above | 0 then 8 | `build-3-revert.log`, `test-3-proof-red.log` (same two failures, `MathTest.cpp(203)`, `(252)`) |
| Proof 4: reapply it | `git apply .../logs/fix.patch` | 0 | — |
| Proof 5: GREEN with it restored | `cmake --build build --target MathTest -j4`, then ctest as above | 0 then 0 | `build-4-reapply.log`, `test-4-proof-green.log`: 100% passed, 1 of 1 |
| Direct GREEN run | `build/tests/MathTest` | 0 | `test-6-direct.log`: `Totals: 15 passed, 0 failed` |
| Rebuild every dependent target (header change) | `cmake --build build --target zene MathTest AutomatableModelTest NotePlaybackTest EqCurveTest EqFilterTest KnobKeyboardTest transientshaper vocoder watsyn waveshaper xpressive sid sfxr slewdistortion vibedstrings malletsstk eq -j4` | 0 | `build-6-dependents.log`: 79 objects recompiled, 20 targets linked, no error line |
| Caller family | `cd build/tests && ctest -R '^(MathTest\|AutomatableModelTest\|NotePlaybackTest\|EqCurveTest\|EqFilterTest\|KnobKeyboardTest)$' --output-on-failure` | 0 | `test-5-family.log`: 100% passed, 6 of 6 |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (with `FEATURE_CHECK_LOG_DIR` in the log folder) | 0 | `gates-1.log` |

`gates-1.log`:

```
feature-check kads-new-p9-230 (base 8e48d6bd3, 3 changed files; logs in .../logs/feature-check)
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

An unnamed full build was refused by the build guard, so the dependent rebuild names its targets (`build-5-full.log`,
EXIT=97: "bunny-guard: build a named target: cmake --build build --target <zene|SomeTest> (full builds are the
parent's job)"). That log is the guard's answer, not a build result; `build-6-dependents.log` is the real build.

The same gate table was reproduced **after** the commit, so `no-upstream-regression` sees the committed ledger
entries rather than only the working tree (`gates-2-postcommit.log`, 4 changed files, `RESULT: PASS`, EXIT=0), and
`submit_check.py` ran clean (`submit-check-1.log`, EXIT=0):

```
PRE-SUBMIT CHECK for new-p9-230
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p9-230.md
  PASS  tests added or changed - tests/src/core/MathTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

`tests/upstream-modifications.txt` gets one line for `include/lmms_math.h` (already listed twice for earlier
clusters) and one for `tests/src/core/MathTest.cpp`, both naming cluster new-p9-230.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, and I ran it both ways:
  `fix.patch` saved (EXIT 0), `git apply -R` (EXIT 0), rebuild (EXIT 0) and ctest EXIT **8** with the same two
  failures at `MathTest.cpp(203)` and `(252)` (`test-3-proof-red.log`); `git apply` (EXIT 0), rebuild (EXIT 0) and
  ctest EXIT **0** (`test-4-proof-green.log`), direct run `Totals: 15 passed, 0 failed` (`test-6-direct.log`).
- **The test is deterministic.** No clock, sleep, thread, network or randomness: it compares literal floats with
  `std::nextafter` in a fixed order. The two RED slots are the finding's arithmetic itself, so the failure does not
  depend on timing, locale or machine speed. (The existing `OneInZeroTest` spawns a child process; I did not touch it.)
- **The fix is at the cause and complete.** Every caller and sibling was checked (table above): six call sites, all
  "same value?" decisions; `roundAt` is the only sibling tolerance helper and is deliberately unchanged with the
  reason given; `F_EPSILON`'s three non-equality users are unchanged; no duplicate helper exists.
- **No collateral damage.** The change can only widen equality: for `x != y` the new predicate is the old one
  (`diff < F_EPSILON`) plus "within four ULPs", so every previously-equal pair stays equal and previously-distinct
  pairs stay distinct unless they are within four ULPs at the larger magnitude — below any representable parameter
  granularity in this code base (0.001 Hz at 440 Hz, 16 ULPs at 1e6 are pinned as still-distinct). No save/load code,
  XML attribute, wire format or command surface is touched, so old projects load exactly as before. `F_EPSILON` itself
  keeps its value, so the filter and rack silence thresholds do not move. Nothing on the audio thread gains an
  allocation, free, lock, wait or log: the helper is a handful of SSE compares, and the two audio-path callers are
  unchanged (one of them, `NotePlayHandle::processTimePos`, skips a `setValue` in a slightly wider band, which is
  less work, not more). Undo is untouched: no model setter, command or journal code changed, so no undo step is added
  or removed, and no control command was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence**: not applicable — the verdict is FIXED, and the pre-fix behaviour is
  reproduced above in `probe-1.log` and in the RED run.

## Other findings

- An unnamed `cmake --build build` is refused by the build guard (EXIT 97). Not a defect; recorded so the evidence
  table is unambiguous.
- `include/lmms_math.h:268-273` (`roundAt`) has the same "relative to a tiny epsilon" shape as the reported bug
  (`|value - where| < F_EPSILON * |step|` is effectively exact for ordinary steps). It is a different function with a
  different caller (`AutomatableModel::fittedValue`) and is out of this finding's scope; I left it unchanged.
- `tests/upstream-modifications.txt` already carried two entries for `include/lmms_math.h` from earlier clusters; this
  change adds a third rather than editing theirs.

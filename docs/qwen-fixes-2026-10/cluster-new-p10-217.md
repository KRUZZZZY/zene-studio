FIXED

# cluster new-p10-217 — `numDigitsAsInt()` overflows for extreme floats

Finding: `include/lmms_math.h` (historically line 333, today 393) converts a rounded float to
`int` without a range check and then negates negatives, so `INT_MIN` cannot be negated.

## Verdict: REAL

The code at the branch base (`34b5e30a24`) was:

```cpp
inline int numDigitsAsInt(float f)                      // include/lmms_math.h:390
{
	int asInt = static_cast<int>(std::round(f));         // :395  out-of-range float -> int is UB
	int digits = 1;
	if(asInt < 0)
	{
		++digits;
		asInt = -asInt;                                  // :400  -INT_MIN is signed-overflow UB
	}
	int power = 1;
	for (int i = 1; i < 10; ++i) { power *= 10; if (asInt >= power) { ++digits; } else { break; } }
	return digits;
}
```

Two real defects, both reached from outside the function:

1. `static_cast<int>(std::round(f))` is undefined for any `|f| >= 2^31` (and for `NaN`).
2. `asInt = -asInt` overflows when `f` rounds to `INT_MIN` (`-2147483648.0f` is exactly
   representable, so this needs no extreme float at all).

Reachable caller: `src/gui/Lv2ViewBase.cpp:80` —

```cpp
int numDigits = std::max(numDigitsAsInt(pMin), numDigitsAsInt(pMax));
```

`pMin`/`pMax` come from `port.min(sr)` / `port.max(sr)`, i.e. from LV2 plugin metadata
(`src/gui/Lv2ViewBase.cpp:78-79`), a third party's numbers. A plugin that declares
`-FLT_MAX` as "no minimum" makes the function read an undefined value and then hand the
LcdControl a two-digit width instead of the eleven the number needs.

## Fix

`include/lmms_math.h:393-405` — clamp to the range the loop can count before converting, so
the conversion and the negation are both in range; `NaN` is handled before `std::clamp`,
which is unordered with it and would pass it through:

```cpp
	constexpr float maxCounted = 1000000000.0f;                               // :401
	const float finite = std::isnan(f) ? 0.0f : std::clamp(f, -maxCounted, maxCounted); // :402
	int asInt = static_cast<int>(std::round(finite));                          // :403
```

`1e9` is the largest power the loop reaches (`i = 1..9`), so `|asInt| <= 1e9` afterwards and
`-asInt` cannot overflow. `std::clamp` (`<algorithm>`, already included at `lmms_math.h:29`)
maps both infinities to the bound, so no separate infinity case is needed.

No behaviour change for any input that was already defined: for `|f|` in `(1e9, 2^31]` the
old loop also stopped at `1e9` and returned 10 (positive) / 11 (negative). The RED run below
pins that with rows at `2e9`, just below `INT_MAX` and just above `INT_MIN`, which pass both
before and after the fix.

Every caller was checked (one): `src/gui/Lv2ViewBase.cpp:80` needs no change — it takes the
max of the two counts and only uses it as an LcdControl width, which is now bounded at 11
instead of undefined. The function has no sibling (`numDigitsAsInt` is the only digit-count
helper; `numDigits` elsewhere is a widget width field, `src/gui/widgets/LcdWidget.cpp:64`).

## Regression test

`tests/src/core/MathTest.cpp:106` — `NumDigitsAsIntExtremeFloat_data()` /
`NumDigitsAsIntExtremeFloat()` (line 138), 19 rows: the loop's saturation boundaries
(`1e9`, `-1e9`, `2^30`, `2e9`), int's edges (`just below INT_MAX` = 2147483520, `just above
INT_MIN`, `INT_MIN` exactly), `1e10`, `1e30`, `FLT_MAX`, both infinities and `NaN`. Pure
function of injected constants — no clock, no sleeps, nothing shared, so it is deterministic.
No skip, no `QEXPECT_FAIL`; the existing `NumDigitsTest` is untouched.

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-217.r1/logs`.

| step | command | EXIT | log |
|---|---|---|---|
| RED build | `cmake --build build --target MathTest -j4` | 0 | build-7-red.log |
| RED run | `ctest -R '^MathTest$' --output-on-failure` (from `build/tests`) | 8 | test-6-red.log |
| GREEN build | `cmake --build build --target MathTest zene -j4` | 0 | build-8-green.log |
| GREEN run | `ctest -R '^MathTest$' --output-on-failure` | 0 | test-7-green.log |
| 4b patch | `git diff -- include/lmms_math.h > …/logs/fix.patch` | 0 | — |
| 4b revert | `git apply -R …/logs/fix.patch` | 0 | revert-apply.log |
| 4b rebuild | `cmake --build build --target MathTest -j4` | 0 | build-9-reverted.log |
| 4b RED run | `ctest -R '^MathTest$' --output-on-failure` | 8 | test-8-red-reverted.log |
| 4b restore | `git apply …/logs/fix.patch` | 0 | reapply.log |
| 4b rebuild | `cmake --build build --target MathTest zene -j4` | 0 | build-10-restored.log |
| 4b GREEN run | `ctest -R '^MathTest$' --output-on-failure` | 0 | test-9-green-restored.log |

RED (`test-6-red.log`) failed on exactly the undefined inputs, e.g.:

```
FAIL!  : MathTest::NumDigitsAsIntExtremeFloat(INT_MIN) Compared values are not the same
   Actual   (lmms::numDigitsAsInt(input)): 2
   Expected (expected)                   : 11
FAIL!  : MathTest::NumDigitsAsIntExtremeFloat(1e10) ... Actual: 2  Expected: 10
```

and the in-range rows (`1e9`, `2e9`, `just below INT_MAX`, `just above INT_MIN`) passed in
that same run, which is the no-collateral-damage evidence. After the fix, `MathTest` is
`100% tests passed out of 1` with exit 0.

Header rebuild coverage: a whole-tree build is refused by the shared guard
(`cmake --build build` → `bunny-guard: build a named target`, EXIT=97, build-11-all-includers.log),
so the includers were rebuilt by name: `zene` (every product translation unit, including
`src/gui/Lv2ViewBase.cpp`) and `MathTest`. A fff `grep` for `lmms_math.h` over `tests/` shows
`tests/src/core/MathTest.cpp:35` is the only built test source that includes it (the other
hits are frozen `tests/reference/` copies, which are not compiled).

## Gates and completion check

| step | command | EXIT | log |
|---|---|---|---|
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-2.log |
| completion | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-217` | 0 | submit-1.log |

`gates-2.log` (commit `deda2988fa`, 4 changed files): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and
file-length "no new item in your files"; `RESULT: PASS`. `submit-1.log`: five checks PASS,
`RESULT: PASS - submit`.

Re-run at the final commit `dfd39d2dc9` (test-10-final.log `EXIT=0`, gates-3.log
`RESULT: PASS` / `EXIT=0`, submit-2.log `RESULT: PASS - submit` / `EXIT=0`): all eight gates
PASS, the completion check reports no FAIL, and the working tree is clean.

## Self-check

Answers to the five ASK items of `submit_check.py`, in order.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit
   codes).** Product hunks only (`git diff -- include/lmms_math.h` → logs/fix.patch)
   reverse-applied with `git apply -R` (EXIT=0), rebuilt (`cmake --build build --target
   MathTest -j4`, EXIT=0), run (`ctest -R '^MathTest$'`, **EXIT=8**): INT_MIN 2 != 11, 1e10
   2 != 10, -1e10, 1e30, -1e30, FLT_MAX, -FLT_MAX, +inf, -inf and NaN all wrong. Patch
   reapplied with `git apply` (EXIT=0), rebuilt (`... MathTest zene -j4`, EXIT=0), run:
   **EXIT=0**. Logs test-8-red-reverted.log and test-9-green-restored.log; the same test at
   the pre-fix tree is test-6-red.log (**EXIT=8**) and after the fix test-7-green.log
   (**EXIT=0**).
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
   injected values).** It injects its values as literal float constants — `1e9`, `2^30`,
   `2e9`, `2147483520.0f` (just below INT_MAX), `-2147483520.0f`, `-2147483648.0f` (INT_MIN),
   `1e10`, `1e30`, `FLT_MAX`, `+/-infinity`, `quiet_NaN` — and compares the returned `int`.
   The function under test is `inline`, stateless, takes no lock, allocates nothing and has no
   seam to fake; one `QCOMPARE` per data row, so no ordering between rows matters.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause is
   the unchecked narrowing at `include/lmms_math.h:403` plus the signed negation at `:408`;
   both are fixed inside the function, so no caller can pass a value it cannot count. The one
   caller, `src/gui/Lv2ViewBase.cpp:80`, takes `std::max` of the two counts and passes it to
   `LcdControl` as a width — it needs no change and is now bounded at 11 instead of undefined.
   Sibling check: fff `multi_grep` for `numDigits`, `numDigitsAsInt` and `DigitsAsInt` finds no
   second digit-count helper; the other `numDigits` hits are widget width fields
   (`src/gui/widgets/LcdWidget.cpp:64`, `src/gui/Controls.cpp:125`) that this function feeds,
   not copies of it. Both infinities are handled by the same `std::clamp`; NaN is handled
   before it because `clamp` is unordered with NaN.
4. **No collateral damage: old projects and saved data still load as before, and the limit
   does not hit other callers that legitimately exceed it.** The clamp is the identity for
   every value the old code handled correctly: the digit loop already stopped at `1e9`, so
   `|f| <= 1e9` and the `(1e9, 2^31]` band that still fit an int return the same count as
   before — pinned by rows `1e9`, `-1e9`, `2^30`, `2e9`, `just below INT_MAX`,
   `just above INT_MIN`, which PASS in the RED run at the pre-fix tree (test-6-red.log) and
   again after the fix. Only values that were undefined (`|f| >= 2^31`, NaN) change, and they
   now saturate instead of reading garbage. Nothing in save/load, the project schema, undo or
   the command surface is touched: the diff's only product file is an inline header function
   whose single caller uses its result as a widget width, so no project file, model value or
   wire format changes and no existing check rejects a caller.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract.**
   Not applicable — the verdict is FIXED. The pre-fix code and its two undefined operations are
   quoted at the top of this report (`include/lmms_math.h:395` and `:400` at base
   `34b5e30a24`), and the RED run shows the wrong value it actually returned.

Supplementary, beyond the ASK list: no audio-thread work — `numDigitsAsInt` is not on the
audio path (its only caller constructs an LV2 control on the GUI thread) and the change adds
two comparisons per call, no allocation, lock, I/O or signal; no undo involvement — no
command, model setter or undo step is added or changed, and the diff contains no `Song`,
`*Record*`, `*Undo*`, `*Transport*`, `*Take*` or `AudioEngine*` file. The report file is
committed with the fix.

## Other findings

- `include/lmms_math.h:411-412` — after 9 loop iterations `power` stops at `1e9`; a future
  `int64_t` caller wanting counts past 10 digits would need the loop bound raised together
  with `maxCounted`. Not changed here: raising it would change the function's contract and
  its existing pinned test values (`numDigitsAsInt(1000000000) == 10`).
- The shared build guard refuses whole-tree builds (`bunny-guard`, EXIT=97), so a header-only
  change cannot be proven to rebuild every test binary in one command in this session; only
  the named targets that include the header were rebuilt.

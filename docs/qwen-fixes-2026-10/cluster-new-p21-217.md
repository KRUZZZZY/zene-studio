FALSE-POSITIVE

# Cluster new-p21-217: `LufsMeter::binIndex` cannot return an overflow index

The finding claims that in `binIndex()`'s overflow branch `offset` is not clamped, that
floating-point rounding can yield `OverflowBinCount` (3200), and that this produces
`LastBinIndex + 1` and an out-of-bounds `m_gating` / `m_shortTerm` access from
`addGatingBlock()` when a block's loudness sits just below `OverflowBinLimitLu`.

That trigger cannot happen, and the index never leaves the array. The branch is bounded
twice: by the guard that returns `LastBinIndex` for every value at or above the limit, and
by the arithmetic itself, which is exact on this band.

## Evidence

### The code and the constants

- `src/core/LufsMeter.cpp:290-303`, the whole function:

  ```cpp
  int LufsMeter::binIndex(float lufs) const
  {
      if (!(lufs > AbsoluteGateLufs)) { return BelowGateBin; }        // :294  NaN, -inf, gate
      if (lufs >= OverflowBinMinimumLu)                               // :295
      {
          if (lufs >= OverflowBinLimitLu) { return LastBinIndex; }    // :297  +inf, FLT_MAX, >= +805
          const int offset = static_cast<int>((lufs - OverflowBinMinimumLu) / OverflowBinWidthLu); // :298
          return OverflowBinIndex + offset;                           // :299
      }
      const int index = 1 + static_cast<int>((lufs - AbsoluteGateLufs) / BinWidthLu);
      return std::min(index, BinCount - 1);                           // :302  clamped in the regular branch
  }
  ```

- `include/LufsMeter.h:198-203`: `OverflowBinWidthLu = 0.25f`, `OverflowBinCount = 3200`,
  `OverflowBinMinimumLu = AbsoluteGateLufs + 1500 * 0.05f`,
  `OverflowBinLimitLu = OverflowBinMinimumLu + 3200 * 0.25f`,
  `LastBinIndex = BinCount + OverflowBinCount - 1 = 4700`.

- `include/LufsMeter.h:275,280`: both histograms are `std::array<GatingBin, BinCount + OverflowBinCount>`,
  i.e. 4701 elements, valid indices 0..4700. `binIndex()`'s two callers are
  `src/core/LufsMeter.cpp:232` (`m_gating`) and `:244` (`m_shortTerm`); there is no third caller.

### Why the division cannot round up across the band boundary

The three constants are exact in binary floating point, which the probe below confirms by bit
pattern: `OverflowBinMinimumLu` = 5.0f (`0x40a00000`), `OverflowBinLimitLu` = 805.0f
(`0x44494000`), `OverflowBinWidthLu` = 0.25f (`0x3e800000`).

- 0.25 is a power of two, so `x / 0.25f` is exact: it is `4 * x`, with no rounding.
- Every float in [5, 805) is a multiple of 2^-14 (the ULP of [512, 1024)), and 5.0f is exact,
  so `lufs - OverflowBinMinimumLu` is exact as well: the difference is a multiple of 2^-14
  smaller than 1024, hence representable.
- The quotient is therefore exactly `4 * (lufs - 5)`, which is *strictly* below 3200 for every
  `lufs < 805.0f`. `static_cast<int>` truncates, so `offset <= 3199` and the index is at most
  `1501 + 3199 = 4700 = LastBinIndex`. Values at or above 805 are already answered by `:297`.

The finding's trigger ("just below OverflowBinLimitLu but rounds up across the bin boundary")
would need the division to round upward. It does not: there is no rounding step to cross the
boundary with. The same holds with extended-precision intermediates (x87) or a fast-math
rewrite to `lufs * 4 - 20`, because both are exact here.

### Exhaustive check against the compiled function

A probe built from the real `src/core/LufsMeter.cpp` (not a copy of the expression; it uses the
repository's `#define private public` test seam, as `tests/src/core/MathTest.cpp:38` does)
enumerates **every** float in the branch's domain by bit pattern, plus the values the guards
catch. Output (`logs/sweep_binindex.log`, EXIT=0):

```
OverflowBinMinimumLu = 5 (bits 0x40a00000)
OverflowBinLimitLu   = 805 (bits 0x44494000)
OverflowBinWidthLu   = 0.25 (bits 0x3e800000)
OverflowBinIndex = 1501, OverflowBinCount = 3200, LastBinIndex = 4700
swept 61423617 floats in [min, limit]: lowest index 1501 (at 5), highest index 4700 (at 804.75), out of range: 0
binIndex(limit - 1 ulp = 804.999939) = 4700
binIndex(limit           = 805) = 4700
binIndex(limit + 1 ulp   = 805.000061) = 4700
binIndex(NaN) = 0
binIndex(+inf) = 4700
binIndex(-inf) = 0
binIndex(FLT_MAX) = 4700
binIndex(min - 1 ulp) = 1500
binIndex(min) = 1501
binIndex(min - 1e-6f = 4.999999) = 1500 (regular branch, clamped to 1500)
loudest reachable loudness from sample_t = 779.219 LUFS -> binIndex = 4597
RESULT: every index in [0, LastBinIndex]
```

61,423,617 inputs, zero out-of-range indices, and the highest index reached is exactly
`LastBinIndex` (4700). `OverflowBinCount` (offset 3200) never occurs.

The proposed fix - clamping `offset` to `[0, OverflowBinCount - 1]` - would be dead code: it
cannot change any result, so no regression test could fail without it, and adding it would be an
unverifiable change to code that is already correct. I made no product change.

## Commands run this session

| Command | EXIT | Result |
|---|---:|---|
| `/usr/bin/c++ -std=gnu++20 -O2 -I include -I build -I build/src -I . logs/sweep_binindex.cpp src/core/LufsMeter.cpp -o logs/sweep_binindex > logs/build-sweep.log 2>&1` | 0 | probe built against the real `LufsMeter.cpp` |
| `logs/sweep_binindex > logs/sweep_binindex.log 2>&1` | 0 | sweep above: 61,423,617 floats, 0 out of range |
| `cmake --build build --target LufsMeterTest -j4 > logs/build-1.log 2>&1` | 0 | `[100%] Built target LufsMeterTest` |
| `ctest -R '^(LufsMeterTest)$' --output-on-failure > logs/test-1.log 2>&1` (from `build/tests`) | 0 | `100% tests passed out of 1`, `LufsMeterTest ... Passed 1.25 sec` |
| `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 | all eight gates PASS, `RESULT: PASS` |
| `python3 .../qwen/submit_check.py <worktree> new-p21-217 > logs/submit-1.log 2>&1` | 0 | `RESULT: PASS - submit`, no FAIL rows; the same run after this report's final commit is `logs/submit-2.log` |

All logs and the probe source and binary are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-217.r1/logs/`
(`sweep_binindex.cpp`, `sweep_binindex`, `sweep_binindex.log`, `build-sweep.log`, `build-1.log`,
`test-1.log`, `gates-1.log`). Nothing outside git's tracked tree was added to the repository.

## Self-check

- **Regression test fails with the product change reverted and passes with it (exit codes).**
  Not applicable: there is no product change, and no test can be written that fails, because the
  index the finding names never occurs. The evidence for "the defect does not exist" is the
  exhaustive probe above (EXIT=0, 0 out-of-range indices over the complete input domain of the
  branch), not a red/green pair.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe is a fixed
  enumeration of float bit patterns against a meter constructed with `LufsMeter meter(48000, 2)`;
  no clock, no threads, no sleeps, no signal. Re-running produces the same numbers.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was made.
  Completeness of the *analysis*: `binIndex()` has exactly two callers, `src/core/LufsMeter.cpp:232`
  and `:244`, and both index into arrays of `BinCount + OverflowBinCount` elements
  (`include/LufsMeter.h:275,280`) whose last valid index is `LastBinIndex`; every scan loop in
  `gatedLoudness`, `shortTermRelativeGate`, `shortTermSpreadAbove` and `shortTermBinAtCount` runs
  to `LastBinIndex`; `binLoudness()` handles `index >= OverflowBinIndex`. The regular branch is
  clamped on the statement that computes it (`:302`), and the special inputs are covered by `:294`
  (NaN, -inf, gate) and `:297` (+inf, `FLT_MAX`, anything at or above 805). Nothing is left
  unguarded.
- **No collateral damage.** No product, test or build file changed, so old projects, saved data and
  every other caller behave exactly as before. `LufsMeterTest` passes on the branch (EXIT=0).
- **FALSE-POSITIVE: the code (file:line) that shows it.** `src/core/LufsMeter.cpp:297` returns
  `LastBinIndex` for every value at or above `OverflowBinLimitLu`, and `:298` divides by the
  exact power of two `OverflowBinWidthLu = 0.25f` (`include/LufsMeter.h:198`) into a value that is
  exactly `4 * (lufs - 5)` and therefore always below `OverflowBinCount`; `offset <= OverflowBinCount - 1`
  follows directly. Array sizes at `include/LufsMeter.h:275,280` make `LastBinIndex` the last valid
  element. The probe confirms it over the whole domain.
- **Other ASK items** (undo, realtime, GUI, portability) do not apply: no code, command, undo
  action or GUI path changed, and the diff is a single report file.

## Other findings

- The loudest loudness any `sample_t` can produce is about +779 LUFS (six weighted channels at
  `FLT_MAX`), so the top ~26 LU of the overflow histogram (bands up to +804.875 LUFS) is
  unreachable from audio. That is harmless headroom and part of the fix for cluster new-p9-233
  (`docs/qwen-fixes-2026-10/cluster-new-p9-233.md`), not a defect, so it is not changed here.
- `docs/qwen-fixes-2026-10/cluster-5108.md` describes the same function for a different finding;
  its description of the overflow bands matches the code read this session, so it needs no change.

FIXED

# cluster new-p17-238: zero-millisecond smoothing still applies substantial smoothing

Latent defect in the shared header, fixed at the cause. `settleCoefficient(0, sampleRate)` returned `exp(-1) = 0.367879`, so an envelope with a 0 ms attack or release kept about 37 % of its previous value every sample instead of settling at once. No shipped caller passes a time of 0 today (evidence below), so no device's behaviour today changes; the function now honours its own contract for every caller.

## Evidence

- Defect (base `3436a808b6`), `include/BiquadDesign.h:122-125`:

  ```cpp
  inline float settleCoefficient(float ms, float sampleRate)
  {
      return static_cast<float>(std::exp(-1.0 / std::max(1.0, static_cast<double>(ms) * 0.001 * static_cast<double>(sampleRate))));
  }
  ```

  With `ms = 0` the product is 0, `std::max(1.0, 0)` is 1, and the result is `exp(-1)`. Measured this session by the regression test against the unmodified header: `FAIL! : BiquadSectionTest::zeroMillisecondsSettleAtOnce() 'instant == 0.f' returned FALSE. (0 ms settled with 0.367879, not 0)` (`logs/test-red-1.log`, exit 8).
- The contract the function breaks is its own comment, `include/BiquadDesign.h:120-121`: "The one-pole smoothing coefficient that settles in @a ms at @a sampleRate ... y = x + k (y - x)". A time of 0 settles in no time, so `k` must be 0. The clamp also floored every time shorter than one sample: 0.001 ms at 48 kHz is 0.048 samples, `exp(-20.8) = 9.2e-10`, but the clamp returned `exp(-1)` too.
- The tree already uses the intended convention elsewhere: `plugins/Compressor/Compressor.cpp:199` (`(rmsValue > 0) ? std::exp(...) : 0`) and `tests/reference/LOMM/LOMM.cpp:175` return 0 for a zero time constant.
- Shipped callers, none of which passes 0 today (so nothing shipped changes behaviour):
  - `plugins/TransientShaper/TransientShaper.cpp:98-101` - literals 0.5, 20, 20, 250 ms.
  - `plugins/DeEsser/DeEsser.cpp:113-114` - literals 1 and 60 ms.
  - `plugins/DynamicEq/DynamicEq.cpp:159-160` - literals 5 and 80 ms.
  - `plugins/Vocoder/Vocoder.cpp:132` with `m_releaseModel(40.f, 5.f, 500.f, 1.f, ...)` at `plugins/Vocoder/Vocoder.cpp:65`: the release model's minimum is 5 ms.
  - Every caller passes `Engine::audioEngine()->outputSampleRate()` for the rate, which is positive while a period renders.

## Fix

`include/BiquadDesign.h:120-128`:

```cpp
//! ... A time that is not positive settles at once, so k is 0; a time shorter than one sample is
//! not floored, so it settles as fast as the rate allows.
inline float settleCoefficient(float ms, float sampleRate)
{
    if (!(ms > 0.f)) { return 0.f; }
    return static_cast<float>(std::exp(-1.0 / (static_cast<double>(ms) * 0.001 * static_cast<double>(sampleRate))));
}
```

- The branch is written `!(ms > 0.f)` so a non-finite time takes the instant path too: a NaN coefficient would poison the envelope for the rest of the render, and `std::exp(-NaN)` is NaN.
- The clamp is gone, so a positive time shorter than one sample now settles as fast as the rate allows instead of being floored at `exp(-1)`. That is the same defect from the same clamp; both halves are covered by the test.
- No other line of the header changed. `std::max`/`std::clamp`/`std::fill` are still used by `designBiquad` and `BiquadSection`, so `<algorithm>` stays.
- Realtime: one comparison and a literal return, no call, allocation, free, lock, wait or log. `settleCoefficient` stays plain arithmetic and is unchanged in cost for the shipped callers.
- Sample rate precondition: `designBiquad` already clamps the cutoff into `[1.0, 0.45 * sampleRate]`, so the header already assumes a positive rate; the guard is about the time only.

## Test matrix

| Path | Case | Test | Result |
| --- | --- | --- | --- |
| normal | positive times keep the exponential formula (0.5, 5, 80, 250, 500 ms at 48 kHz) | `positiveMillisecondsKeepTheExponentialFormula` | passes before and after (the shipped callers are unchanged) |
| failure (the bug) | 0 ms and 0 ms at 192 kHz return 0, and one step of `y = x + k (y - x)` reaches the new level | `zeroMillisecondsSettleAtOnce` | FAILS on the old header (0.367879), passes after the fix |
| degraded input | negative time and NaN return 0 (no NaN coefficient in the envelope) | `zeroMillisecondsSettleAtOnce` | same |
| sub-sample time | 0.001 ms at 48 kHz is not floored to `exp(-1)` (< 1e-6) | `zeroMillisecondsSettleAtOnce` | same |
| exhaustion | a very long time (1e5 ms) approaches 1 without passing it | `positiveMillisecondsKeepTheExponentialFormula` | passes before and after |
| reconfiguration | the same time at 48 kHz and 96 kHz differs, and nothing is kept between calls | `positiveMillisecondsKeepTheExponentialFormula` | passes before and after |
| audio thread | the function allocates, frees, locks, waits, logs nothing | by construction: the diff adds a comparison and a literal; no call, member or state added (see the diff below) | n/a |
| platform | header-only, Qt-free, standard C++20 `<cmath>` only; no platform API, no Qt 6-only API | built here with GCC 16.2.1, RelWithDebInfo | build exit 0 |

The tests are deterministic: literal times and rates, a hand-computed `std::exp` for the expected value, and no clock, thread, sleep or race anywhere.

## Commands and exit codes

Worktree `kads-new-p17-238`, build tree `build/`, logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-238.r1/logs`. `CCACHE_TEMPDIR=$TMPDIR` on every build (the lane ccache temp under the write-jail is denied).

| Step | Command | Exit | Log |
| --- | --- | --- | --- |
| RED build (test added, old header) | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target BiquadSectionTest -j4` | 0 | build-1.log |
| **RED run (old header)** | `cd build/tests && ctest -R BiquadSectionTest --output-on-failure` | **8** (1 of 1 failed; `0.367879, not 0`) | test-red-1.log |
| GREEN build: `zene`, the 7 plugins that include the header, the 9-test family | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target zene compressor console convolutionreverb deesser dynamiceq transientshaper vocoder BiquadSectionTest DeviceDspTest CompressorVisualizerTest PhaseDSidechainTest RealtimeSnapshotTest DeviceToolsTest DeviceToolsChainTest ConsoleStripTest StripMeterModeTest -j4` | 0 | build-2.log |
| **GREEN run (fix)** | `cd build/tests && ctest -R BiquadSectionTest --output-on-failure` | **0** (1 of 1 passed) | test-green-1.log |
| Family run | `cd build/tests && ctest -R "BiquadSectionTest\|DeviceDspTest\|CompressorVisualizerTest\|PhaseDSidechainTest\|RealtimeSnapshotTest\|DeviceToolsTest\|DeviceToolsChainTest\|ConsoleStripTest\|StripMeterModeTest" --output-on-failure` | **0** (9 of 9 passed) | test-family-1.log |
| 4b: save the product fix | `git diff -- include/BiquadDesign.h > .../logs/fix.patch` | 0 | fix.patch |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | 0 | (header back to the clamp) |
| 4b: rebuild with the fix reversed | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target BiquadSectionTest -j4` | 0 | build-3-reverted.log |
| 4b: **must FAIL** | `cd build/tests && ctest -R BiquadSectionTest --output-on-failure` | **8** (`BiquadSectionTest.cpp:103`, 0.367879) | test-red-2.log |
| 4b: re-apply it | `git apply .../logs/fix.patch` | 0 | (header back to the guard) |
| 4b: rebuild with the fix | `CCACHE_TEMPDIR=$TMPDIR cmake --build build --target BiquadSectionTest -j4` | 0 | build-4-restored.log |
| 4b: **must PASS** | `cd build/tests && ctest -R BiquadSectionTest --output-on-failure` | **0** | test-green-2.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, `RESULT: PASS`, 8 rows PASS | feature-check-1.log |

`ctest` reports "Total Tests: 1" for `-R BiquadSectionTest` and "out of 9" for the family, so no run was empty.

## Completeness

- **Diff** (`git diff` of the product file, the only one changed):

  ```diff
  -	return static_cast<float>(std::exp(-1.0 / std::max(1.0, static_cast<double>(ms) * 0.001 * static_cast<double>(sampleRate))));
  +	if (!(ms > 0.f)) { return 0.f; }
  +	return static_cast<float>(std::exp(-1.0 / (static_cast<double>(ms) * 0.001 * static_cast<double>(sampleRate))));
  ```

- **Callers**: the four call sites above are the only uses of `settleCoefficient` in the tree (search: one term, worktree). All pass a positive time today and the positive branch is the same arithmetic as before, so their values are bit-identical; the formula test proves the positive path on both headers.
- **Siblings**: `src/core/MasteringChain.cpp:67-71` has its own `smoothingCoefficient` with a deliberate 0.5 ms floor and its own three callers (`:162`, `:163`, `:184`, mastering passes after the first gain). That is a different contract on a different value (`settings.dynamicsAttackMs`, `LimiterReleaseSeconds`), so it is left alone. No other copy of this helper exists (`std::max(1.0, ...)` in `include/`, `src/`, `plugins/` finds only this one in a DSP context). The `/tests/reference/` copies are reference material, not product code.
- **Registration**: `include/BiquadDesign.h` is already listed in `tests/fork-sources.txt:1044` and `tests/src/core/BiquadSectionTest.cpp` in `tests/fork-sources.txt:2750`; no new product file, so neither list changes. The gate `fork-sources` passes.
- **No collateral damage**: nothing persisted or commanded changed - no save format, XML element, command id or control-command surface. No limit or check was added, so no other caller can be rejected. The only behaviour change is for a time that is not positive (0.368 -> 0), which no shipped caller produces, and for a positive time shorter than one sample, which no shipped caller produces either (the shortest is 0.5 ms = 22 samples at 44.1 kHz).

## Self-check

1. **RED/GREEN.** Test reverted with the product fix reversed: `ctest -R BiquadSectionTest` exit **8** (`FAIL! ... 'instant == 0.f' returned FALSE. (0 ms settled with 0.367879, not 0)`, `BiquadSectionTest.cpp:103`). Restored: exit **0**. Done twice - the initial RED (build-1/test-red-1) and the `fix.patch` round trip in 4b (build-3-reverted/test-red-2, build-4-restored/test-green-2).
2. **Deterministic.** Literal times and sample rates; the expected value is computed with `std::exp` in the test, so no golden float is hard-coded; no clock, sleep, thread or race anywhere. The 0.001 ms case asserts `< 1e-6f` rather than an exact `exp(-20.8)` because that value is below float resolution near what the clamp produced.
3. **At the cause, every caller and sibling checked.** The cause is the clamp inside `settleCoefficient`; it is removed and replaced by the missing nonpositive branch. The four call sites and the one sibling helper are listed under Completeness, with why the sibling stays as it is. `BiquadSection::run` and `designBiquad` are untouched.
4. **No collateral damage.** No save, load, project format, command, undo or mixer state is touched. The positive branch is arithmetically identical to the old one for every time of one sample or more, which is every value the shipped devices can pass (shortest 0.5 ms). No new limit or check exists that another caller could trip.
5. **Verdict FIXED, not FALSE-POSITIVE.** The finding's "a device sets attack or release to 0 ms" is not reachable from a shipped control today (documented above), but the defect is real in the shared helper's own contract and it is reachable by any future control with a 0 minimum; the test shows the wrong value from the unmodified header.

## Other findings

- Noticed, not touched: `src/core/MasteringChain.cpp:67-71` floors its smoothing time at 0.5 ms. That is deliberate for its own passes (documented in the comment block at `:73-79`), but it means a mastering setting of 0 ms is not instant. Out of this cluster's scope.
- Noticed, not touched: `tests/src/core/BiquadSectionTest.cpp` is now 148 lines. Well under the 500-line ratchet; no action.

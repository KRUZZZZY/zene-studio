FIXED

# Cluster new-p10-125: `randv` normalizes against a negative denominator

## Verdict

REAL, and fixed at the cause on `bugs/qwen-new-p10-125`. `randv`/`randsv` divided the signed 32-bit hash by `1 << 31`, which the plug-in's C++20 build evaluates as `INT_MIN`, so every value the plug-in generated had the opposite sign of the documented normalization. The product now normalizes through `signedHashUnit()`, which spells out the hash-to-signed mapping and divides by the positive `2147483648.0`. A new regression in the existing `ExprSynthTest` fails without the product change (ctest exit 8) and passes with it (ctest exit 0).

The finding's line 330 is historical. Cluster new-p9-143 added the index/seed range checks above the return, so the line under this finding is `plugins/Xpressive/ExprSynth.cpp:341` before this fix.

## Evidence that the finding is real

| Location | Evidence |
| --- | --- |
| `plugins/Xpressive/ExprSynth.cpp:341` (pre-fix) | `return static_cast<int>(res) / (float)(1 << 31);` - `1` is `int`, and the translation unit is compiled as C++20 (`-std=gnu++20` for `plugins/Xpressive/ExprSynth.cpp` in `build/compile_commands.json`). C++20 [expr.shift] defines `1 << 31` as the unique value congruent to 2^31 modulo 2^32, i.e. `INT_MIN` = -2147483648 on a 32-bit `int`. The divisor is therefore negative. |
| `plugins/Xpressive/Xpressive.cpp:981` | The expression help documents `randv(x)`: "Each cell is reference by an integer index in the range [0,2^31]". |
| `plugins/Xpressive/Xpressive.cpp:987` | "Each random value is in the range [-1,1)." The hash ranges over the signed 32-bit interval [-2^31, 2^31); the order-preserving normalization of that interval is the signed hash over the positive 2^31. Dividing by `INT_MIN` returns the negation of that value. |
| `$L/14-randv-derivation.log` | Independent derivation from the product's own `random_data` table (script `$L/randv-derivation.py`, table size 257): index 0, seed 0 hashes to `0x732a8d4b` = 1932168523, so the documented value is `0.899736106` while the pre-fix expression returns `-0.899736106`. All six pairs checked show `old == -new` exactly. |
| `$L/02-test-red.log`, `$L/08-test-family-red.log` | In the product itself, before the fix: `randsv(65535,1) returned -0.97701, but the signed hash over the positive 2^31 is 0.97701`, and the same for the other 19 index/seed pairs. |

The sign inversion is exact, not a rounding artefact: `float(signed_hash)` is identical in both mappings and division by a power of two is exact, so `old == -new` for every non-zero hash (the derivation log checks this).

## The fix

| Location | Change |
| --- | --- |
| `plugins/Xpressive/ExprSynth.cpp:321-333` | New file-scope helper `inline float signedHashUnit(const unsigned int hash)`: maps the hash to its two's-complement signed value explicitly (`hash < 0x80000000u ? hash : hash - 4294967296.0`) and divides by the positive `2147483648.0`, returning `float`. CCN 1. |
| `plugins/Xpressive/ExprSynth.cpp:355` | `randv` returns `signedHashUnit(res);` instead of `static_cast<int>(res) / (float)(1 << 31)`. |
| `tests/upstream-modifications.txt:6272` | Registration line for the inherited product file, with the reason. |

Callers and siblings of the changed code, all checked:

- `RandomVectorSeedFunction::operator()` (`ExprSynth.cpp:358-367`) converts the seed and calls `randv` - it receives the fix through `randv`.
- `RandomVectorFunction::operator()` (`ExprSynth.cpp:382`) is the per-note seed vector behind `randv`; it calls `RandomVectorSeedFunction::randv` - covered by the second regression case.
- Registrations: `randv` at `ExprSynth.cpp:580` and `randsv` at `:581` both reach the same `randv`. `rand` at `:579` is the unrelated mt19937 `uniform_real_distribution` and is unchanged.
- `tests/reference/Xpressive/ExprSynth.cpp:330` is a frozen provenance copy with the old line; no CMake target compiles it (the `all-sources-reproduce` and `fork-sources` gates pass without it, as recorded for this file in `docs/qwen-fixes-2026-10/cluster-new-p10-124.md`). Left unchanged on purpose.

## The regression test

In the existing test for the area, `tests/src/plugins/ExprSynthTest.cpp` (which compiles `plugins/Xpressive/ExprSynth.cpp` into its translation unit at line 36, so the product functions under test are the shipping implementation):

| Location | Test |
| --- | --- |
| `tests/src/plugins/ExprSynthTest.cpp:112` | `randvHash()` - repeats the table mixing so the expectation comes from `random_data`, not from the normalization under test. |
| `tests/src/plugins/ExprSynthTest.cpp:131` | `randvUnit()` - the documented value: explicit signed mapping over the positive 2^31. |
| `tests/src/plugins/ExprSynthTest.cpp:140` | `verifyRandvUnit()` - asserts one index/seed pair, and reports both the expected value and the negated one on failure. |
| `tests/src/plugins/ExprSynthTest.cpp:377` | `randvNormalizesTheHashAgainstPositiveTwoPow31` - 5 indexes x 4 seeds = 20 pairs. |
| `tests/src/plugins/ExprSynthTest.cpp:393` | `randomVectorFunctionUsesThePositiveNormalization` - the per-note `RandomVectorFunction` sibling. |
| `tests/src/plugins/ExprSynthTest.cpp:406` | `randsvExpressionUsesThePositiveNormalization` - through `ExprFront("randsv(100000,3)")`, i.e. the registered expression function a saved expression uses. |

Deterministic: fixed index/seed pairs, no clocks, sleeps, threads or timing; the expectation is computed from the product's own constant table.

## Commands and exit codes

`L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-125.r1/logs`; every build and test command was run from the worktree, tests from `build/tests`. `CTEST_EXIT` lines are appended to their logs.

| # | Command | Log | EXIT | Result |
| --- | --- | --- | ---: | --- |
| 1 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ExprSynthTest -j4` | `01-build-red.log` | 0 | Test-only tree (new cases, old product) builds. |
| 2 | `ctest -R '^ExprSynthTest$' --output-on-failure` | `02-test-red.log` | 8 | RED: `9 passed, 3 failed`. The three new cases fail with the inverted values, e.g. `randsv(100000,3) returned 0.605747, expected -0.605747` (`ExprSynthTest.cpp:144, 400, 414`). |
| 3 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target zene xpressive ExprSynthTest -j4` | `03-build-green.log` | 0 | Product, plug-in and test rebuilt with the fix. |
| 4 | `ctest -R '^(ExprSynthTest\|ExprSynthAllocationTest\|PluginPortsMigrationTest\|XpressiveExpressionHandoffTest)$' --output-on-failure` | `04-test-green.log` | 8 | `ExprSynthTest` passes; the other three family binaries were not built in this tree yet (`Not Run`), see step 5. |
| 5 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ExprSynthAllocationTest PluginPortsMigrationTest XpressiveExpressionHandoffTest -j4` | `05-build-family.log` | 0 | Remaining family binaries built. |
| 6 | `ctest -R '<family>' --output-on-failure` | `06-test-family.log` | 8 | GREEN family: `ExprSynthTest`, `ExprSynthAllocationTest`, `XpressiveExpressionHandoffTest` pass. `PluginPortsMigrationTest`: 99 passed, 4 failed (3 Mallets/STK cases + the SWH Decimator fixture), 2 skipped. |
| 7 | `git diff -- plugins/Xpressive/ExprSynth.cpp > $L/fix.patch` | `fix.patch` | 0 | 34-line product-only patch. |
| 8 | `git apply -R $L/fix.patch` | - | 0 | Product change reverted; the test and its registration stayed. |
| 9 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target xpressive ExprSynthTest -j4` | `07-build-red-reverted.log` | 0 | Rebuilt on the reverted product. |
| 10 | `ctest -R '<family>' --output-on-failure` | `08-test-family-red.log` | 8 | RED: `ExprSynthTest` `9 passed, 3 failed` - all three new cases; `PluginPortsMigrationTest` `99 passed, 4 failed` with the same four case names as step 6. |
| 11 | `git apply $L/fix.patch` | - | 0 | Fix restored. |
| 12 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target zene xpressive ExprSynthTest -j4` | `09-build-restored.log` | 0 | Rebuilt with the fix. |
| 13 | `ctest -R '<family>' --output-on-failure` | `10-test-family-restored.log` | 8 | GREEN: `ExprSynthTest` passes; `PluginPortsMigrationTest` fails the same four unrelated cases as step 10. |
| 14 | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target decimator_1202 -j4` | `11-build-decimator-fixture.log` | 0 | Builds the missing `build/plugins/ladspa/decimator_1202.so` fixture. |
| 15 | `ctest -R '<family>' --output-on-failure` | `12-test-family-with-fixture.log` | 8 | `PluginPortsMigrationTest` `100 passed, 3 failed`: only the Mallets/STK cases are left. `ExprSynthTest` passes. |
| 16 | `FEATURE_CHECK_LOG_DIR=$L/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `13-feature-check.log` | 0 | `RESULT: PASS`, all 8 rows PASS, complexity and file-length "no new item in your files". |
| 17 | `python3 $L/randv-derivation.py` | `14-randv-derivation.log` | 0 | Independent derivation of six expected values; `old == -new` in every pair. |

RED/GREEN summary:

| Step | EXIT | Result |
| --- | ---: | --- |
| RED (product change reverted, step 10) | 8 | `ExprSynthTest`: 9 passed, 3 failed - the three new cases fail. |
| GREEN (fix present, step 13) | 8 | `ExprSynthTest`: passes. The exit 8 comes only from three Mallets cases that also fail in the RED run. |

The three remaining `PluginPortsMigrationTest` failures are `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange` and `slice8PluginsAreLiveAndExact` ("malletsstk rendered silence"), plus two SF2 skips ("SF2Player is not built in this configuration"). The same three cases fail identically at step 10, before the product change, and none of them touches Xpressive: they are a sample-data gap of the STK Mallets instrument in this build tree. The fourth failure in step 6 (`nonRealtimeLadspaEffectsAreInvalid`) was the missing decimator fixture and disappeared after step 14.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R` of `$L/fix.patch` (steps 7-8, EXIT 0), rebuild (step 9, EXIT 0), `ctest` (step 10, **EXIT 8**, `ExprSynthTest` 9 passed / 3 failed with all three new cases named in `08-test-family-red.log`). Restore (step 11, EXIT 0), rebuild (step 12, EXIT 0), `ctest` (step 13, where `ExprSynthTest` passes; the log's exit 8 is the three unrelated Mallets failures that are also present in the RED run). Step 2 is the same RED result on the test-only tree, `02-test-red.log`, EXIT 8.
2. **Deterministic.** The three cases use fixed index/seed pairs (indexes 0, 1, 2, 65535, 100000; seeds 0, 1, 3, 7; and the pairs 7/12345 and 100000/3). No wall-clock, sleeps, threads or timing; the expected values are computed from the product's constant table and the documented mapping (`ExprSynthTest.cpp:112-138`). `randsv` takes its seed from the expression, so no generator state is involved.
3. **Fix at the cause, callers consistent.** The normalization is now one function used by the single `randv` (`ExprSynth.cpp:355`). Its only callers (`RandomVectorSeedFunction::operator()` at `:358` and `RandomVectorFunction::operator()` at `:382`) and both registrations (`randv` `:580`, `randsv` `:581`) reach it; two of the three regression cases drive those sibling paths. `rand` (`:579`) is a different function and is untouched.
4. **No collateral damage.** No save/load code, no model, no command and no undo path changes: projects store expression text, not rendered samples, so old projects load exactly as before. No limit or check was added, so no other caller can be rejected by one. The only behaviour that changes is the sign of `randv`/`randsv` values, which is the reported defect: a `randv` wave now renders the documented sequence instead of its negation, with the same distribution.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed; the verdict is FIXED. The pre-fix line and the contract it violated are cited above (`ExprSynth.cpp:341` pre-fix, `Xpressive.cpp:981,987`).

Realtime: `signedHashUnit` is pure arithmetic on a `double` (`ExprSynth.cpp:328-333`); it allocates nothing, takes no lock, logs nothing and does no I/O, so the audio-thread expression path keeps its constraints. No control command was added and no undo step changed, so `commands_snapshot.json` is untouched.

## Other findings

- `plugins/Xpressive/ExprSynth.cpp:351` computes `data_size` as `sizeof(random_data)/sizeof(int)` for an array of `unsigned int`. Harmless on every supported platform (both are 4 bytes), but mixing the element type with `sizeof(int)` is brittle. Not changed here; it is outside this finding.
- `tests/reference/Xpressive/ExprSynth.cpp:330` still carries the old `1 << 31` divisor. It is a frozen provenance copy that no target compiles.
- `PluginPortsMigrationTest`'s three Mallets/STK cases fail in this build tree with or without this change (see above); the STK sample data is missing here.

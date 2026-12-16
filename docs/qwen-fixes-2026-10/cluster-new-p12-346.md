ALREADY-FIXED

# Cluster new-p12-346 - parameter normalization overflow for finite extreme ranges

new-p12-346: ALREADY-FIXED

No product code is changed in this cluster. The span guard that fixes the reported
defect already exists on this branch, together with its regression test, and
reverting the guard was verified here to make that test fail again (RED below).

## Verdict and evidence (this session)

Reported defect: finite descriptor bounds `[-1e308, 1e308]` give an infinite span
`maxValue - minValue`, so `normalize()` divides by `+inf` (max reads NaN) and the
inverse mapping in the normalized setter overflows to the default. Verified on
this worktree (branch `bugs/qwen-new-p12-346`, base `be86a89e2f`):

- `plugins/ClapEffect/ClapHostInternals.h:72-77` - `normalize()` is still the naive
  form `(value - minValue) / (maxValue - minValue)`, returning 0 for a degenerate
  range. The protection is the upstream invariant below, not local hardening.
- `plugins/ClapEffect/ClapHostParams.cpp:60-83` - `sanitizedRange()` rejects any
  range whose span is not finite: after ordering the endpoints (`:69-70`), the
  check at `:73` (`!std::isfinite(descriptor->maxValue - descriptor->minValue)`)
  replaces an overflowing pair with `0..1` (`:75-76`). `[-1e308, 1e308]` and
  `[-DBL_MAX, DBL_MAX]` both span-extend past `DBL_MAX` and take that fallback.
  The default is then kept finite and clamped into the sanitized range (`:79-82`),
  so `normalize(descriptor, defaultValue)` at `:101` only sees in-range values.
- Sole construction path: `descriptorOf()` (`ClapHostParams.cpp:85`, calling
  `sanitizedRange` at `:91`) is the only `ParamDescriptor` construction from
  plug-in data - `grep` finds exactly one call site, `readParams()` at `:125`.
  `scanParams()` (`:130-135`) and `refreshParamInfo()` (`:152-157`) both go
  through `readParams()`. `sameShape()` (`:107-111`) also compares
  `minValue`/`maxValue`, and `refreshParamInfo()` (`:158-166`) rejects a range
  change in place and takes the deactivated full rescan (`:164-165`), so no wide
  range can be smuggled past the sanitizer. Every stored descriptor therefore
  has finite endpoints, finite span, `min <= max`, and a clamped in-range
  default, and clamped in-range values cannot overflow `value - minValue`.
- Inverse mapping: `setParamNormalized()` (`ClapHostParams.cpp:253-261`) computes
  `minValue + normalized * range` over that finite stored span and routes through
  `setParamPlain()` (`:246`), whose `sanitizedValue()` (`ClapHostInternals.h:83-86`)
  falls back to the default only for a non-finite value. For an in-range
  `normalized` (`[0, 1]`) the product is bounded by the finite span, so no
  overflow and no default fallback occurs. Residual scope note: `normalized`
  outside `[0, 1]` (incl. NaN) still overflows/falls back; the function's product
  callers pass in-range values only - no product caller exists in `src/` or
  `plugins/ClapEffect/` today (`grep setParamNormalized` finds only the
  definition and tests: `ClapHostTest.cpp:340`, `:1103`, all in-range). This is
  the pre-existing contract, unchanged by the shipped span fix; hardening it
  would change collaborator-visible behaviour for a case the finding does not
  report, so this cluster does not touch it.
- Siblings reading the same span benefit from the invariant and needed no change:
  `normalize()` consumers `descriptor.defaultNormalized` (`ClapHostParams.cpp:101`)
  and `paramNormalized()` (`:223`, slot values are clamped on every write path:
  `:143`, `ClapHostInternals.h:488`, `:577-579`, `:246`); `stepOf()`
  (`ClapParameter.cpp:46-47`) and `pullValues()` (`ClapParameter.cpp:166`), both
  recomputing `maxValue - minValue` from a sanitized descriptor.

Regression coverage already on the branch:

- `tests/src/plugins/ClapHostTest.cpp:1080-1131` -
  `testAFiniteRangeWithAnInfiniteSpanIsRejected`: loads the `CLAP_TEST_GAIN_WIDE_RANGE`
  fixture (`tests/data/clap-test-plugin/clap-test-gain.c:142-147`, `-DBL_MAX..DBL_MAX`,
  span-equivalent to the reported `[-1e308, 1e308]`), asserts finite endpoints and
  finite span (`:1091-1096`), an in-range default (`:1097-1098`), and an exact
  normalized round trip for `0 / 0.25 / 0.5 / 1` (`:1101-1114`). The same test
  keeps a finite `0..DBL_MAX` range verbatim and normalizes its ends to 0 and 1
  (`:1117-1129`) - the not-over-broad guard.
- `docs/qwen-fixes-2026-10/cluster-new-p10-558.md:56-66,78-81` documents the
  identical defect (new-p16-319) and this fix the first time it shipped.

## RED / GREEN experiment (this session, logs in the run folder)

The span check was removed by exact edit (patch saved as `revert-span-check.patch`
in the run folder), rebuilt, and reverted with `git apply -R` (EXIT=0, restored
file byte-identical to the saved original, `git status` clean). `git apply`
without `-R` correctly refuses to apply an already-applied deletion (EXIT=1).

| Step | Command (workdir) | Exit | Observed |
| --- | --- | --- | --- |
| Baseline build | `cmake --build build --target ClapHostTest clap-test-gain -j4` (worktree) | 0 | `build-1.log` |
| Baseline test | `QT_QPA_PLATFORM=offscreen ctest -R '^ClapHostTest$' --output-on-failure` (`build/tests`) | 0 | `test-1.log`: Passed |
| RED build (span check removed) | same build command | 0 | `build-2-red.log` |
| RED test | same ctest command | 8 | `test-2-red.log`: `FAIL! testAFiniteRangeWithAnInfiniteSpanIsRejected() 'std::isfinite(gain.maxValue - gain.minValue)' returned FALSE. (the stored range still has an infinite span: -1.79769e+308 .. 1.79769e+308)` at `ClapHostTest.cpp(1094)`; 41 passed, 1 failed |
| Restore | `git apply -R .../revert-span-check.patch` (worktree) | 0 | `git status` clean; file identical to saved original |
| GREEN build | same build command | 0 | `build-3-green.log` |
| GREEN test | same ctest command | 0 | `test-3-green.log`: Passed |
| Family build | `cmake --build build --target ClapBusMapTest ClapNoteQueueTest ClapEffectIntegrationTest ClapInstrumentViewTest ClapLoaderErrorTest -j4` | 0 | `build-5-family.log` (an earlier attempt naming the nonexistent target `ClapTestInstrumentStateTest` stopped at EXIT=2 with `No rule to make target`, `build-4-family.log`; not a code failure) |
| Family test | `QT_QPA_PLATFORM=offscreen ctest -R '^(ClapHostTest\|ClapBusMapTest\|ClapNoteQueueTest\|ClapEffectIntegrationTest\|ClapInstrumentViewTest\|ClapLoaderErrorTest)$' --output-on-failure` (`build/tests`) | 0 | `test-5-family.log`: 6/6 passed. A first unfiltered `ctest -R 'Clap'` run (EXIT=8, `test-4-family.log`) only reported 8 not-yet-built executables as Not Run while `ClapHostTest` itself passed; after building them the filtered family run is clean |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check.log`: 8/8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity no new item, file-length no new item) |

Files changed by this cluster: only this report. (`cluster-new-p10-558.md` is
the prior record for the same defect; read, not modified.) No product file,
test file, or fixture is modified.

## Self-check

1. **Verdict backed by evidence.** ALREADY-FIXED: span validation at
   `ClapHostParams.cpp:73-77`, sole construction path `descriptorOf():85-91` /
   `readParams():125`, clamp on every write path (`:143`, `:246`,
   `ClapHostInternals.h:488`, `:577-579`), and the experiment above (RED EXIT=8
   without the check, GREEN EXIT=0 with it). No claim rests on a log not seen
   this session.
2. **Regression test fails without the fix.** The existing
   `testAFiniteRangeWithAnInfiniteSpanIsRejected` (`ClapHostTest.cpp:1080`)
   fails at line 1094 with the span check removed (RED EXIT=8) and passes with
   it (GREEN EXIT=0); the 4b revert/restore cycle was run (`git apply -R`
   EXIT=0, rebuild, `ctest` EXIT=0 green again). No test was added or weakened;
   no skip was introduced.
3. **Fix at the cause, complete.** The shipped fix sits at the single descriptor
   sanitizer fed by every construction path; all span consumers (`normalize()`,
   `setParamNormalized`, `stepOf`, `pullValues`, the FloatModel range) read the
   sanitized span. The `setParamNormalized` out-of-range input case is the
   documented residual contract above, deliberately left untouched.
4. **No collateral damage.** Zero product diff, so old projects and saved data
   load exactly as on the base: overflow-span ranges already collapse to `0..1`
   (saved plain values clamp into `0..1` on restore - shipped behaviour since
   new-p16-319, unchanged here); finite spans keep endpoints verbatim
   (`ClapHostTest.cpp:1117-1129`).
5. **Realtime / undo / commands.** Untouched: the audio-thread setters
   (`ClapHost.h:192-197`) allocate/lock/log nothing new; `descriptorOf`/
   `sanitizedRange` run on the main thread during scan. No control command
   added, no undo change.
6. **Deterministic.** The regression drives `CLAP_TEST_GAIN_WIDE_RANGE` /
   `CLAP_TEST_GAIN_HUGE_RANGE` env switches in the in-tree fixture and asserts
   bounds and round-trip values; no sleeps, wall-clock timing, or races.
   (`cleanup()` in the test class clears the switches - new-p10-558 self-check
   item 3.)
7. **Registration and gates.** No new or changed product/test file, so
   `tests/fork-sources.txt` / `tests/upstream-modifications.txt` are unchanged;
   `feature_check.py` reports 8/8 PASS, EXIT=0 (`feature-check.log`), run on the
   unmodified gate scripts (no limit or baseline touched).
8. **Logs.** Every build/test/gate log is a numbered file in
   `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-346.r1/logs/`
   (`build-1.log`, `test-1.log`, `build-2-red.log`, `test-2-red.log`,
   `revert-span-check.patch`, `build-3-green.log`, `test-3-green.log`,
   `build-5-family.log`, `test-5-family.log`, `feature-check.log`), and the
   experiment's unpiped exit codes are the ones quoted in the table above.

## Other findings

None. The out-of-range `setParamNormalized` input noted above is a pre-existing
contract question, not a new defect found here; it is recorded in the evidence
section for the queue's awareness.

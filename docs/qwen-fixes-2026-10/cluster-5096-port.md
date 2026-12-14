FIXED

5096-port — quiet true peaks were reported as negative infinity: `LoudnessReport::formatValue()` applied BS.1770's −70 LUFS *loudness* absolute gate to the true-peak field, so every finite peak at or below −70 dBTP printed `-inf`. The report now formats the true peak with the meter's sentinel check alone; the loudness fields keep the gate.

## Evidence (state before the fix)

- `src/core/LoudnessReport.cpp:237-245` (before): `formatValue()` returned `"-inf"` for `!std::isfinite(value) || value <= AbsoluteGateLufs`. `AbsoluteGateLufs = -70.0f` is defined at `src/core/LoudnessReport.cpp:44-47` as "BS.1770-4's absolute gate: a block at or below -70 LUFS is not measurable loudness at all".
- `src/core/LoudnessReport.cpp:171` (before, `summary()`) and `:194` (before, `reportText()`) passed `truePeakDbtp()` through that function. A −85 dBTP peak therefore read `-inf` in the summary line, in the report text and in the sidecar.
- `include/LoudnessReport.h:170-172` (before) documented the function as: "Formats a loudness/peak value for display: "n/a" for anything that is not finite (the meter's -inf sentinel), two decimals otherwise." The definition also swallowed finite values, so the declared contract and the code disagreed.
- The contract of the measurement itself: `include/LufsMeter.h:158-159` — `truePeakDbtp()` is "MinusInfinity until a block was fed", i.e. the sentinel means *no measurement*, not *quiet*. `LufsMeter.cpp:370-378` returns a finite dBTP for every non-zero peak, so a quiet render has a real, finite peak that the report threw away.
- Reproduced with the new test on the unmodified product code: a −85 dBFS 1 kHz stereo render measured `truePeakDbtp() = -84.9933` and `integratedLufs() = -inf`; the report field read `"-inf"` (log `test-02-red.log`, exit 8, `Loc: ../../tests/src/core/LoudnessReportTest.cpp(422)`).

## Fix (at the cause)

- `src/core/LoudnessReport.cpp:55-62`: new anonymous-namespace `formatPeak(float)` — `"-inf"` only for a non-finite value, two decimals otherwise.
- `src/core/LoudnessReport.cpp:180` (`summary()`) and `:203` (`reportText()`) now call `formatPeak(truePeakDbtp())`.
- `include/LoudnessReport.h:170-175`: `formatValue`'s doc now states the loudness floor it applies and that a true peak is not floored by it.
- Unchanged on purpose: `formatValue()` keeps `value <= AbsoluteGateLufs` and is still used for `integrated_lufs`, `short_term_max_lufs` and `momentary_lufs` (`LoudnessReport.cpp:177,179,200,201,202`). Only the two peak sites changed, so a sub-gate *loudness* still reads `-inf` while the sub-gate *peak* reads its measured dBTP.

## Callers and siblings checked

- `formatValue`'s only callers were the four fields above; the two peak call sites are the only ones moved to `formatPeak`.
- The other true-peak consumers already handle only the sentinel and needed no change: `ControlCommandsMeterFile.cpp:93-97` (`meterReadingJson`: JSON null only when `!std::isfinite`), `ControlCommandsMixerStrip.cpp:261`, `MasteringReport.cpp:48-55` (`readingJson`), `MixerViewOptions.cpp:106` (`std::isfinite` check), `MasteringReport.cpp:222,245` (`printf %8.2f`, finite values printed as numbers).
- Realtime: the changed code runs after the render on the renderer's thread (`ProjectRenderer.cpp:403` `reportText`, `:412` `summary`), not on the audio thread. `addBlock()`/`LufsMeter` are untouched; the allocation-probe case `thePerBlockPathAllocatesNothing` still passes.
- No control command was added; the ControlCommandsSnapshot canary is unchanged.

## Test matrix

| Path | Case | Assertion |
| --- | --- | --- |
| normal (above the gate) | −23 dBFS render, existing `aKnownLevelToneReportsThatLevel` and `theSidecarLandsBesideTheRender` | unchanged numbers, still green |
| bug path (quiet, below the gate) | −85 dBFS 1 kHz stereo, new `aQuietTruePeakReadsItsOwnLevel` | peak finite and ≤ −70; `true_peak_dbtp` == two-decimal value of the meter reading; `summary()` contains `true peak <value> dBTP` |
| sentinel (digital silence) | existing `silenceReportsTheSentinelAndNoVerdict` | `true_peak_dbtp` still `-inf` |
| loudness floor kept | new test, same quiet render | `integrated_lufs` and `short_term_max_lufs` still `-inf` |
| exhaustion / reconfiguration | no resource is acquired and the formatter is stateless; the render path builds one report per render | not applicable (nothing to exhaust, no state to reconfigure) |
| audio thread | formatting happens after `ProjectRenderer::run()` has finished feeding | `thePerBlockPathAllocatesNothing` (allocation probe) green |
| platforms | `std::isfinite` and `QString::number(double, char, int)` are Qt 5/6 and MSVC portable | no Qt-6-only API added |

## Regression test

`tests/src/core/LoudnessReportTest.cpp:162-164` (slot) and `:400-429` (body): `LoudnessReportTest::aQuietTruePeakReadsItsOwnLevel`. It feeds `makeSine(-85.0, 5.0)` in `BlockFrames` pieces through `feedInBlocks`, compares the printed field with `QString::number(report.truePeakDbtp(), 'f', 2)` and checks the summary clause and the two loudness fields. Deterministic: a fixed generated sine, a fixed block size, no clock, sleep, thread or race.

## Commands and exit codes

Build and test logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5096-port.r2/logs/`. ctest always runs from `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build, baseline | `cmake --build build --target LoudnessReportTest -j4` | 0 | `build-01-baseline.log` |
| Test, baseline (13th case not yet added) | `ctest -R '^LoudnessReportTest$' --output-on-failure` | 0 | `test-01-baseline.log` (1/1) |
| Build, RED | `cmake --build build --target LoudnessReportTest -j4` | 0 | `build-02-red.log` |
| Test, RED (test alone, product unmodified) | `ctest -R '^LoudnessReportTest$' --output-on-failure` | 8 | `test-02-red.log`: Actual `"-inf"`, Expected `"-84.99"`, `Loc: ../../tests/src/core/LoudnessReportTest.cpp(422)` |
| Build, GREEN (header changed, so `zene` rebuilt too) | `cmake --build build --target LoudnessReportTest zene -j4` | 0 | `build-03-green.log` |
| Test, GREEN | `ctest -R '^LoudnessReportTest$' --output-on-failure` | 0 | `test-03-green.log` (1/1) |
| Test binary directly | `./LoudnessReportTest` from `build/tests` | 0 | `run-03-direct.log`: `PASS ... aQuietTruePeakReadsItsOwnLevel`, `Totals: 13 passed, 0 failed, 0 skipped` |
| Build, ctest family | `cmake --build build --target LufsMeterTest MasteringTest MeterTapTest -j4` | 0 | `build-04-family.log` |
| Test, ctest family | `ctest -R '^(LoudnessReportTest\|LufsMeterTest\|MasteringTest\|MeterTapTest)$' --output-on-failure` | 0 | `test-04-family.log` (4/4) |
| 4b, product patch | `git diff -- src/core/LoudnessReport.cpp include/LoudnessReport.h > logs/fix.patch` | 0 | `step4b-patch.log` (reverse `git apply --check` also 0) |
| 4b, revert | `git apply -R logs/fix.patch` | 0 | `step4b-revert.log` |
| 4b, build without the fix | `cmake --build build --target LoudnessReportTest -j4` | 0 | `build-05-reverted.log` |
| 4b, test without the fix | `ctest -R '^LoudnessReportTest$' --output-on-failure` | 8 | `test-05-reverted.log`: Actual `"-inf"`, Expected `"-84.99"`, `Loc: ../../tests/src/core/LoudnessReportTest.cpp(422)` |
| 4b, restore | `git apply logs/fix.patch` | 0 | `step4b-restore.log` |
| 4b, build with the fix | `cmake --build build --target LoudnessReportTest zene -j4` | 0 | `build-06-restored.log` |
| 4b, test with the fix | `ctest -R '^LoudnessReportTest$' --output-on-failure` | 0 | `test-06-restored.log` (1/1) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-01.log`: 8/8 PASS, `RESULT: PASS` |

Gate table (`gates-01.log`, unpiped exit 0):

```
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

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Proven twice. First RED, before any product edit: `test-02-red.log` EXIT=8 (`Actual "-inf"`, `Expected "-84.99"`). Then step 4b: `git apply -R logs/fix.patch` EXIT=0 (`step4b-revert.log`), rebuild EXIT=0 (`build-05-reverted.log`), `ctest -R '^LoudnessReportTest$'` EXIT=8 (`test-05-reverted.log`, same two values), `git apply logs/fix.patch` EXIT=0 (`step4b-restore.log`), rebuild EXIT=0 (`build-06-restored.log`), `ctest -R '^LoudnessReportTest$'` EXIT=0 (`test-06-restored.log`, 1/1).
2. **Deterministic: no wall-clock timing, sleeps or races.** The test injects its own sample values: `makeSine(-85.0, 5.0)` (a generated 1 kHz sine, 48 kHz, peak −85 dBFS) fed in fixed `BlockFrames` (512) pieces by `feedInBlocks`, exactly as `ProjectRenderer::run()` feeds the report. It reads `report.truePeakDbtp()` from the same object it fed, and compares strings built from that same value; no threads, clocks, files or environment variables are involved. `LoudnessReportTest` runs without a GUI (`QTEST_GUILESS_MAIN`).
3. **The fix is at the cause and complete.** The cause is the single formatter that mixed the two units (`LoudnessReport.cpp:237-245` before). It is split: `formatPeak` for the peak (sentinel only) and `formatValue` for loudness (gate floor kept). Both peak call sites — `summary()` at `:180` and `reportText()` at `:203` — were changed; `reportText()` is also what `writeSidecar()` writes (`:226`) and what `ProjectRenderer.cpp:403` shows. All four `formatValue` callers are loudness fields and are unchanged. The sibling true-peak reporters listed above (`meterReadingJson`, `readingJson`, `MixerViewOptions::modeReading`, `printMasteringReport`) already map only non-finite values and stay consistent.
4. **No collateral damage.** No saved data, project file or persisted format is touched — the report is derived text written after a render. No limit or check was added or relaxed; `formatValue`'s loudness floor is untouched, and the new test asserts it still applies (`integrated_lufs` and `short_term_max_lufs` read `-inf` for the same quiet render). Digital silence still reads `-inf` (existing `silenceReportsTheSentinelAndNoVerdict`, green in `run-03-direct.log`). No control command, undo step or audio-thread work was added.
5. **Verdict is FIXED, so this item does not apply.** The code evidence for the defect (for a reviewer checking the decision) is `src/core/LoudnessReport.cpp:237-245` before the fix and `src/core/LoudnessReport.cpp:55-62,180,203` after it, with the header contract at `include/LoudnessReport.h:170-175`.

## Other findings

- `docs/TEST-HYGIENE.md:367` lists `LoudnessReportTest.cpp:217` for the `"/tmp/silent.wav"` display argument. That anchor was already stale on the base commit (the literal was at line 225 in `HEAD~1`) and is at line 229 after the new test slot. Not repaired here: it is a documentation anchor outside this finding, and no gate reads it.
- `LoudnessReport::formatValue()` keeps a deliberate floor for loudness (`value <= -70.0f` reads `-inf`), so `momentary_lufs` of a very quiet but non-silent render also reads `-inf`. That is the existing loudness contract this finding did not challenge; only the true-peak field was mixed into it.

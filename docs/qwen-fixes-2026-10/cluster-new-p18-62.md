FIXED

# cluster new-p18-62 - the NAM harness returned 0 after printing a failed CPU spec gate

## Verdict: FIXED (real defect)

The harness prints the CPU budget as a required check and documents exit 0 as "all checks passed",
but its return statement ignored the gate's verdict.

- `plugins/NeuralAmp/tests/nam_harness.cpp:11` (before this change): `Exit code 0 = all checks passed,
  1 = a check failed, 2 = usage/load error.`
- `plugins/NeuralAmp/tests/nam_harness.cpp:859` (before): `const bool specGate = cpuPercent < 5.0;
  // spec §7 T2: <5% single core` - and `:864` printed it as `(b) cpu spec gate (<5% of one core @ ... Hz):
  PASS|FAIL`, next to the `(a)` and `(c)` verdicts.
- `plugins/NeuralAmp/tests/nam_harness.cpp:881` (before): `return (finiteOk && nonZeroOk && coloursOk) ? 0 : 1;`
  - `specGate` is absent, so the printed verdict had no effect on the exit status.

Reproduction before any change, with the sources built unchanged
(`logs/0002-scratch-harness-compile.log`, `EXIT=0`) and a one-layer gain fixture:
`logs/0003-repro-bug.log` shows `(a) ... PASS`, `(c) ... PASS`, `(b) cpu spec gate ... FAIL (155.1562 %)`
and `EXIT=0`: the finding's exact scenario.

## The fix (at the cause)

`plugins/NeuralAmp/tests/nam_harness.cpp`:

- `:917` - the success return includes the gate: `return (finiteOk && nonZeroOk && coloursOk && specGate) ? 0 : 1;`
  The stretch target (`<1 %`) stays informational, as `docs/specs/NEURAL-AMP.md:314-316` states it is met by
  no implementation; only the spec gate is a required check.
- `:891` - the gate compares against the run's budget instead of a literal, `:896` prints the effective
  budget, so the line a reader sees and the exit status cannot disagree.
- `:62` - the budget defaults to the spec §7 T2 value (5 %); `:546` accepts `--cpu-gate PCT` so an automated
  caller can hold the run to its own budget. The default rendering of the line is unchanged
  (`--cpu-gate` absent -> `<5% of one core @ <rate> Hz`), so existing transcripts and the doc's figures
  still describe a default run.
- `:114` - `parseDoubleOption` rejects empty, malformed, non-finite and out-of-range text without throwing,
  so a bad `--cpu-gate` value is the documented usage error (exit 2), not an abort (the reason the integer
  options already have their own non-throwing parsers).
- `:131` in `usage()` (`:128`) documents `--cpu-gate PCT`; the header comment (`:6-13`) states that the CPU
  gate is part of the exit status.

## Regression test

`tests/src/plugins/NeuralAmpHarnessCpuGate.cpp` (new; CTest `NeuralAmpHarnessCpuGate`, registered at
`tests/CMakeLists.txt:10406`, `tests/fork-sources.txt:4369`, `tests/all-sources.txt:3760`). It drives the
real `nam_harness` binary, creates a gain-of-two model fixture (`head_scale` = the last weight = 2) so the
`(a)` and `(c)` checks PASS, and asserts on the exit code and the printed verdict:

| Case | Path covered | Assertion |
|---|---|---|
| `cpuSpecGateFailureFailsTheRun` (`:174`) | the reported scenario, spec-default budget | gate line `FAIL`, `(a)`/`(c)` PASS, exit 1 |
| `injectedBudgetFailureFailsTheRun` (`:190`) | failure with an unmet injected budget (`--cpu-gate 0`) | gate line `FAIL`, exit 1 |
| `metBudgetKeepsTheExitStatusClean` (`:204`) | normal path with a budget that is met | gate line `PASS`, exit 0 |
| `rejectsAMalformedBudget` (`:218`) | bad input: `half`, missing value | exit 2 + the validation message |
| `rejectsANegativeBudget` (`:225`) | bad input: `-1` | exit 2 + the validation message |
| `rejectsANonFiniteBudget` (`:231`) | bad input: `inf`, `nan` | exit 2 + the validation message |

Test matrix before editing: normal path (`metBudgetKeepsTheExitStatusClean`), failure
(`cpuSpecGateFailureFailsTheRun`, `injectedBudgetFailureFailsTheRun`), exhaustion (not applicable: this
change adds no buffer, queue or resource; the harness's block-count/sample limits and their exhaustion
paths stay covered by the neighbouring `NeuralAmpHarnessBlockCount`, green below), reconfiguration
(the budget is re-read per invocation and the default is restored when the option is absent - the
reported-scenario case runs without it), audio-thread constraints (not applicable: `nam_harness.cpp` is a
headless command-line tool, not linked into `zene` or any plugin, so nothing added here can run on the
audio thread), supported platforms (the test asserts only the option contract, `std::strtod`/`std::isfinite`
are C++20 and the test needs no POSIX API).

## Commands and exit codes (copied from the logs)

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-62.r1/logs/`.

RED, product unfixed:

| Command | Exit | Log |
|---|---|---|
| `cmake --build build --target NeuralAmpHarnessCpuGate` | 0 | `0004-build-red-cpu-gate-test.log` |
| `cd build/tests && ctest -R NeuralAmpHarnessCpuGate --output-on-failure` | **8** | `0005-test-red.log` |

`0005-test-red.log` failed `cpuSpecGateFailureFailsTheRun` with
`'result.exitCode == 1' returned FALSE. ((b) cpu spec gate (<5% of one core @ 1000000000 Hz): FAIL
(2294.8623 %))` - the harness printed the failed gate and exited 0.

GREEN, product fixed:

| Command | Exit | Log |
|---|---|---|
| `cmake --build build --target NeuralAmpHarnessCpuGate NeuralAmpHarnessBlockCount NeuralAmpWavInputTest` | 0 | `0006-build-green.log` |
| `cd build/tests && ctest -R NeuralAmp --output-on-failure` | 8 (three family binaries were not built in this tree: `Not Run`) | `0007-test-green-family.log` |
| `cmake --build build --target NeuralAmpModelLoadTest NeuralAmpProfileArgumentsTest NeuralAmpAllocProbeArgumentsTest` | 0 | `0008-build-family-targets.log` |
| `cd build/tests && ctest -R NeuralAmp --output-on-failure` | **0**, 9/9 passed | `0009-test-green-family.log` |

Reverse-patch proof (step 4b), product file only (`plugins/NeuralAmp/tests/nam_harness.cpp`):

| Command | Exit | Log |
|---|---|---|
| `git diff -- plugins/NeuralAmp/tests/nam_harness.cpp > logs/fix.patch` | 0 | `0010-fix-patch.log` |
| `git apply -R logs/fix.patch` | 0 | `0011-reverse-apply.log` |
| `cmake --build build --target NeuralAmpHarnessCpuGate` | 0 | `0012-build-reverted.log` |
| `cd build/tests && ctest -R NeuralAmpHarnessCpuGate --output-on-failure` | **8** (FAIL) | `0013-test-with-fix-reverted.log` |
| `git apply logs/fix.patch` | 0 | `0014-reapply.log` |
| `cmake --build build --target NeuralAmpHarnessCpuGate` | 0 | `0015-build-restored.log` |
| `cd build/tests && ctest -R NeuralAmpHarnessCpuGate --output-on-failure` | **0** (PASS) | `0016-test-restored.log` |

Gates:

| Command | Exit | Log |
|---|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `0017-feature-check.log` |

```
feature-check kads-new-p18-62 (base 8e48d6bd3, 6 changed files; logs in .../logs/feature-check)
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

Two build-setup steps are part of the record, not of the fix: `0001-build-red-harness-and-cpu-gate-test.log`
(`EXIT=2`, `No rule to make target 'NeuralAmpHarnessCpuGate'`: the lane tree had not been reconfigured
after `tests/CMakeLists.txt` gained the target) and `0003-rebuild-cache.log` (`EXIT=0`, which regenerated
the build system so the target exists).

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Reverted
   (`0011-reverse-apply.log`, exit 0) and rebuilt (`0012`, exit 0): `ctest -R NeuralAmpHarnessCpuGate`
   exit **8** (`0013-test-with-fix-reverted.log`; `cpuSpecGateFailureFailsTheRun` reports
   `gate ... FAIL (2238.7925 %)` with exit code 0, plus the `--cpu-gate` cases fail on the usage message).
   Restored (`0014`, exit 0), rebuilt (`0015`, exit 0): the same ctest exits **0**
   (`0016-test-restored.log`). The whole `ctest -R NeuralAmp` family is green (9/9, `0009`).
2. **The test is deterministic; it does not read a clock, sleep or race.** The failing cases inject the
   budget: `--cpu-gate 0` means `cpuPercent < 0` is false for every possible measurement, so the gate
   verdict is fixed by the input, and `--cpu-gate 1000000` likewise always passes. The reported scenario
   case gives the run 64 ns of audio per 64-frame block (1 GHz sample rate), so the spec budget could
   only be met by processing a block in under 3.2 ns - a factor of ~700 below what the fixture costs on
   this machine (1.47 us/block measured in `build/plugins/nam_harness`'s own output in
   `0005-test-red.log`'s scenario); it asserts the printed verdict as well as the exit code, so a
   hypothetical machine that met the budget would fail the case loudly rather than pass it silently.
   No QSKIP, QEXPECT_FAIL or other skip is used.
3. **Fix at the cause, every caller and sibling checked.** Callers/siblings of the changed code:
   `tests/src/plugins/NeuralAmpHarnessBlockCount.cpp:206-217` accepts exit 0 or 1 for its fixture run and
   still passes (`0009`); `tests/src/core/NeuralAmpWavInputTest.cpp` includes `nam_harness.cpp` for
   `readWav` - rebuilt (`0006`) and green (`0009`); `plugins/NeuralAmp/tests/nam_harness_rate_test.py`,
   `compare_rate_test.py`, `wav_run` sample-rate warning and `wav_write_failure_test.py` expect exit 2 for
   usage/write errors only, and their CTests are green (`0009`). Inside the harness the other paths are
   unchanged and print no CPU gate, so there is nothing to include there: the `--wav-run` path
   (`nam_harness.cpp:640`, `return 0` at `:733` after the optional reference comparison at `:731`), the
   `--compare-ref` verdict (`:729`), the `--test-loader-config` mode (`:500`) and the usage errors (exit 2).
   `nam_profile.cpp` is a separate binary and prints no gate.
4. **No collateral damage.** No project format, save path, model loader or WAV reader changed; the harness
   reads `.nam`/WAV files exactly as before. The limit I added (`--cpu-gate`) defaults to the spec's own
   5 %, so a caller that legitimately runs over 5 % on this box states its budget instead of being
   silently rejected, and a default run prints the identical line (`<5% of one core`) and measures the
   same numbers. Nothing in `src/`, `include/` or a plugin's audio path changed; the harness is not linked
   into `zene`.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED; the pre-fix line
   `plugins/NeuralAmp/tests/nam_harness.cpp:881` and the reproduction in `0003-repro-bug.log` show the bug.

## Other findings (not fixed here)

- `--sample-rate` is still parsed with `std::stod` (`nam_harness.cpp:543`), which throws on text such as
  `abc`; an exception escaping `main` aborts with a non-contract exit status instead of the promised 2.
  `nam_harness_rate_test.py` only covers numeric-but-invalid values, so it does not see this. My new
  option uses the non-throwing `parseDoubleOption` for exactly that reason; the same repair should be
  applied to `--sample-rate` in a separate job.
- The `<1 %` stretch target is printed as PASS/FAIL but is informational by design
  (`docs/specs/NEURAL-AMP.md:314-316`); left unchanged, as the finding is about the spec gate.
- `docs/specs/NEURAL-AMP.md` §4.2/§4.6 record historical sweeps where a model that failed the T2 gate
  exited 0. Those transcripts are dated records and were not rewritten, but a fresh run of such a model
  now exits 1.

FIXED

# cluster new-p18-62 - the NAM harness returned 0 after printing a failed CPU spec gate

## Verdict: FIXED (real defect), round 2: the regression is now purely injection-driven

Round 1 fixed the defect but proved it with a measured CPU cost; the reviewer re-ran the regression
with a zero-reading thread CPU clock and it went the wrong way (`ctest -R '^NeuralAmpHarnessCpuGate$'`
exited 8 because the gate read 0.0000 %). The harness now takes the per-block cost from
`--cpu-micros-per-block`, so both gate directions are arithmetic and the clock never decides a verdict.
Evidence for that, including a zero-reading clock build: `logs/0010-coarse-clock-evidence.log`.

## What the bug was

- `plugins/NeuralAmp/tests/nam_harness.cpp:11` (at 8e48d6bd35): `Exit code 0 = all checks passed,
  1 = a check failed, 2 = usage/load error.`
- `:859` (at 8e48d6bd35): `const bool specGate = cpuPercent < 5.0; // spec §7 T2: <5% single core`,
  printed at `:864` as `(b) cpu spec gate (<5% of one core @ ... Hz): PASS|FAIL` beside `(a)` and `(c)`.
- `:881` (at 8e48d6bd35): `return (finiteOk && nonZeroOk && coloursOk) ? 0 : 1;` - `specGate` absent, so
  the printed verdict could not change the exit status.

Reproduced this session from the pre-fix source (`git show 8e48d6bd35:...` compiled standalone,
`logs/0012-base-build.log` exit 0): `logs/0013-repro-base.log` shows `(a) ... PASS`, `(c) ... PASS`,
`(b) cpu spec gate ... FAIL (3355.4759 %)` and `EXIT=0`.

## The fix (at the cause)

`plugins/NeuralAmp/tests/nam_harness.cpp`:

- `:942` - the success return includes the gate: `return (finiteOk && nonZeroOk && coloursOk && specGate) ? 0 : 1;`
  The `<1 %` stretch target stays informational (`docs/specs/NEURAL-AMP.md:314-316`); only the spec gate is
  required.
- `:916` - the gate compares against the run's budget, `:921` prints the effective budget, so the line a
  reader sees and the exit status cannot disagree.
- `:65` - the budget defaults to the spec §7 T2 value (5 %); `:559` accepts `--cpu-gate PCT`. A default
  run prints the identical line as before (`<5% of one core @ <rate> Hz`).
- `:65`, `:807`, `:890-895` - **round 2, the determinism seam**: `--cpu-micros-per-block US` replaces the
  measured per-block cost with an injected one (`:559` parses it, `:807` uses it, `:890` prints
  `cpu timing: injected ... not measured`). Without the option the measured path is unchanged, byte for
  byte. With it, `cpuPercent = injectedUs / blockDuration` is arithmetic: 512 frames at 48 kHz is
  10666.67 us, so 1000 us/block is 9.375 % (over the budget -> FAIL) and 10 us/block is 0.09375 %
  (under it -> PASS) whatever the clock says. `:132-134` documents the option in `usage()` and `:7-9`,
  `:14-15` in the header.
- `:114` (`parseDoubleOption`) rejects empty, malformed, non-finite and out-of-range text without
  throwing, so both new options fail as the documented usage error (exit 2) instead of aborting.

## Regression test

`tests/src/plugins/NeuralAmpHarnessCpuGate.cpp` (CTest `NeuralAmpHarnessCpuGate`; registered at
`tests/CMakeLists.txt:10406`, `tests/fork-sources.txt:4369`, `tests/all-sources.txt:3760`). It drives the
real `nam_harness` binary with a gain-of-two fixture (`head_scale` = last weight = 2) so `(a)` and `(c)`
PASS and the gate is the only check that can decide the exit status.

| Case | Path covered | Assertion |
|---|---|---|
| `cpuSpecGateFailureFailsTheRun` (`:177`) | reported scenario, spec-default 5 % budget, injected 1000 us/block | gate `FAIL`, `(a)`/`(c)` PASS, exit 1 |
| `injectedBudgetFailureFailsTheRun` (`:193`) | unmet injected budget (`--cpu-gate 0`), injected 10 us/block | gate `FAIL`, exit 1 |
| `metBudgetKeepsTheExitStatusClean` (`:207`) | normal path, spec-default 5 % budget, injected 10 us/block | gate `PASS`, exit 0 |
| `rejectsAMalformedBudget` (`:222`) | bad `--cpu-gate`: `half`, missing value | exit 2 + the message |
| `rejectsANegativeBudget` (`:229`) | bad `--cpu-gate`: `-1` | exit 2 + the message |
| `rejectsANonFiniteBudget` (`:235`) | bad `--cpu-gate`: `inf`, `nan` | exit 2 + the message |
| `rejectsAMalformedCpuCost` (`:243`) | bad `--cpu-micros-per-block`: `fast`, `-1`, missing value | exit 2 + the message |

`expectChecksPassExceptTheGate` (`:147`) also asserts the run says `cpu timing: injected`, so a case can
only pass when its verdict came from the injected cost.

Test matrix: normal path = `metBudgetKeepsTheExitStatusClean`; failure = `cpuSpecGateFailureFailsTheRun`
and `injectedBudgetFailureFailsTheRun`; exhaustion = not applicable (this change adds no buffer, queue or
resource; the harness's block/sample limits stay covered by `NeuralAmpHarnessBlockCount`, green below);
reconfiguration = budget and cost are re-read per invocation and the defaults are restored when the
options are absent (the reported-scenario case passes neither `--cpu-gate` nor a budget); audio thread =
not applicable (`nam_harness.cpp` is a headless command-line tool, not linked into `zene` or a plugin);
platform = `std::strtod`/`std::isfinite`/`printf` only, no POSIX call, no clock in any verdict.

## Commands and exit codes (copied from the logs)

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-62.r2/logs/`.

| Command | Exit | Log |
|---|---|---|
| `cmake --build build --target NeuralAmpHarnessCpuGate NeuralAmpHarnessBlockCount NeuralAmpWavInputTest` | 0 | `0001-build-green.log` |
| `cd build/tests && ctest -R NeuralAmpHarnessCpuGate --output-on-failure` | **0** | `0002-test-green.log` |
| `git diff 8e48d6bd35 -- plugins/NeuralAmp/tests/nam_harness.cpp > logs/fix.patch` | 0 | `0003-fix-patch.log` |
| `git apply -R logs/fix.patch` | 0 | `0003-fix-patch.log` |
| `cmake --build build --target NeuralAmpHarnessCpuGate` (product reversed) | 0 | `0004-build-reverted.log` |
| `cd build/tests && ctest -R NeuralAmpHarnessCpuGate --output-on-failure` (reversed) | **8** | `0005-test-reverted.log` |
| `git apply logs/fix.patch` | 0 | `0006-reapply.log` |
| `cmake --build build --target NeuralAmpHarnessCpuGate NeuralAmpWavInputTest NeuralAmpHarnessBlockCount` | 0 | `0007-build-restored.log` |
| `cd build/tests && ctest -R NeuralAmp --output-on-failure` (restored) | **0**, 9/9 | `0008-test-restored-family.log` |
| `g++ ... nam_harness.cpp scratch/CoarseClockStub.cpp ...` (zero-reading clock build) | 0 | `0009-coarse-clock-compile.log` |
| zero clock, `--cpu-micros-per-block 1000` / `10` / none | **1** / **0** / 0 | `0010-coarse-clock-evidence.log` |
| `python3 .../feature_check.py <worktree>` | **0** | `0011-feature-check.log` |
| `git show 8e48d6bd35:...nam_harness.cpp` compiled standalone | 0 | `0012-base-build.log` |
| pre-fix harness on the gain fixture: gate `FAIL (3355.4759 %)` | **0** (the bug) | `0013-repro-base.log` |

`0005-test-reverted.log` failed every gate case (the base harness rejects both options with exit 2, and
its return statement ignores the gate). `0010-coarse-clock-evidence.log` is the reviewer's own
simulation: with a thread CPU clock that always reads 0, the injected 1000 us/block run still prints
`FAIL (9.3750 %)` and exits 1, the injected 10 us/block run still prints `PASS (0.0938 %)` and exits 0,
while the same binary with no injected cost reads `0.0000 %` and exits 0 - the exact shape that made
round 1's measured cases wrong.

```
feature-check kads-new-p18-62 (base 8e48d6bd3, 8 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures
  PASS  complexity   no new item in your files
  PASS  file-length  no new item in your files
RESULT: PASS            (exit 0, logs/0011-feature-check.log)
```

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** The patch spans both
   rounds (base 8e48d6bd35 -> working tree). Reverted (`0003-fix-patch.log`, reverse-apply exit 0),
   rebuilt (`0004`, exit 0): `ctest -R NeuralAmpHarnessCpuGate` exit **8**
   (`0005-test-reverted.log`). Re-applied (`0006-reapply.log`, exit 0), rebuilt (`0007`, exit 0): the same
   test exits **0** and the whole `ctest -R NeuralAmp` family is green, 9/9 (`0008`).
2. **The test is deterministic; no wall clock, sleep or race decides it.** Both directions inject the
   per-block cost with `--cpu-micros-per-block` (512-frame block at 48 kHz = 10666.67 us, so 1000 us is
   9.375 % and 10 us is 0.09375 % of one core) and one case injects the budget as well (`--cpu-gate 0`,
   which no cost can meet). The verdict is therefore arithmetic on the arguments. Demonstrated against a
   simulated coarse clock (`CoarseClockStub.cpp` returns 0 us for every reading): the same two runs still
   report `FAIL (9.3750 %)` exit 1 and `PASS (0.0938 %)` exit 0 (`0010-coarse-clock-evidence.log`). No
   `QSKIP`, `QEXPECT_FAIL` or other skip is used.
3. **Fix at the cause, every caller and sibling checked.** Inside the harness: the `--wav-run` path
   (`nam_harness.cpp:654`, `return 0` at `:747` after the reference comparison at `:745`), the
   `--compare-ref` verdict (`:743`), the `--test-loader-config` mode (`:503`) and the usage errors print no
   CPU gate, so there is nothing to include and they are unchanged. Callers: `NeuralAmpHarnessBlockCount`
   accepts exit 0 or 1 for its fixture run (`tests/src/plugins/NeuralAmpHarnessBlockCount.cpp:206-217`) and
   passes; `NeuralAmpWavInputTest` includes `nam_harness.cpp` for `readWav` - rebuilt (`0007`) and green
   (`0008`); `nam_harness_rate_test.py`, `compare_rate_test.py` and `wav_write_failure_test.py` expect exit
   2 for usage/write errors only and are green (`0008`). `nam_profile.cpp` is a separate binary.
4. **No collateral damage.** No project format, model loader, WAV reader or save path changed. Both new
   options default off: without them the measured path and the printed line are identical to before, so a
   normal run and the spec figures in `docs/specs/NEURAL-AMP.md` still describe it. A caller that
   legitimately exceeds 5 % on a loaded box states its budget with `--cpu-gate` instead of being silently
   rejected. Nothing in `src/`, `include/` or a plugin's audio path changed.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, shown by the
   pre-fix return at `nam_harness.cpp:881` (at 8e48d6bd35) and the reproduction in
   `0013-repro-base.log`.

## Other findings (not fixed here)

- `--sample-rate` is still parsed with `std::stod` (`nam_harness.cpp:543`), which throws on text such as
  `abc`; the exception escapes `main` and the harness then aborts instead of exiting 2. My two options use
  `parseDoubleOption` for that reason; the same repair belongs in a separate job.
- The `<1 %` stretch target is printed as PASS/FAIL but is informational by design
  (`docs/specs/NEURAL-AMP.md:314-316`); left unchanged.
- `docs/specs/NEURAL-AMP.md` §4.2/§4.6 record historical sweeps in which a T2-failing model exited 0. They
  are dated records and were not rewritten; a fresh run of such a model now exits 1.
- The untracked `Testing/` directory the reviewer saw is CTest's own scratch inside the build tree; this
  round neither created nor changed it (`git status` is clean).

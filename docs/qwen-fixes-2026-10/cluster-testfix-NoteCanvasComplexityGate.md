FALSE-POSITIVE

# Cluster testfix-NoteCanvasComplexityGate (round 2)

Finding: "train: test NoteCanvasComplexityGate fails on the train branch" (Luna's patrol, title
only, no line numbers).

The reported failure does not reproduce on the train branch. The train's own full-suite run passes
this test at the branch's tip, and the ratchet it runs reports zero regressions against the tree's
committed baseline; the test measures correctly and still fails on a real regression. Round 1 of
this lane answered the wrong question: it changed tests/complexity-gate.sh to return 77 so a host
without lizard would *skip* the ratchet, and the reviewer correctly sent that back as a weakened
check. That change is fully reverted here - `git diff 005dcb2171 -- tests/complexity-gate.sh` is
empty, so the gate is byte-identical to the train base - and the enforcement is now held by a test
instead of relaxed by one.

## Evidence that the train failure is not reproducible

- The train's own gate run at the branch tip, `~/.config/kads/zene/state/runs/train/20261201T023002090Z/gate-0-0.log:11751`:
  `921/1119 Test #921: NoteCanvasComplexityGate .... Passed 23.07 sec`; the run before it,
  `…/train/20261130T232951530Z/gate-0-0.log:11744`: `916/1114 Test #916: … Passed 23.18 sec`
  (both copied into `evidence-train-run.log`).
- The same test in this lane's build tree at the branch tip `005dcb2171`, from `build/tests`:
  `ctest -R '^(NoteCanvasComplexityGate|ComplexityGateMissingTool|complexity-regression-check)$' --output-on-failure`
  -> exit **0**, `1/3 Test #911: NoteCanvasComplexityGate ......... Passed 19.01 sec`, 3/3 passed
  (`test-4-family.log`).
- The gate itself, `bash tests/complexity-gate.sh --check` -> exit **0**,
  `29381 functions in the fork scope; 61 exceed CCN 10`, **0** `REGRESSION:` lines, every one of the
  61 grandfathered in `tests/complexity-baseline.tsv`, `PASS (check mode: no regressions; baseline
  not written)` (`gate-1-restored.log`).
- An independent code-only checkout of the same commit, made by another lane's `feature_check.py`
  on 2026-12-01 01:33, recorded the same answer:
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/005dcb217181ec30a774f9de43400a56337095b6.json`
  is `{"complexity": [], "file-length": []}` (`evidence-train-run.log`).
- The gate has no other failure path: it can leave `check` mode only through the regression loop
  (tests/complexity-gate.sh:208-217), the usage guards (lines 44-76, unreachable from the registered
  command) or the missing-tool guard at tests/complexity-gate.sh:78-81. A host *without* lizard
  therefore reports a failed test - which is the intended enforcement, not a skip:
  `PYTHONNOUSERSITE=1 ctest -R '^NoteCanvasComplexityGate$' --output-on-failure` -> exit **8**,
  `911 - NoteCanvasComplexityGate (Failed)` (`test-5-nolizard-fails.log`).

## What changed in round 2, and why it is not a weakening

- `tests/complexity-gate.sh` - **reverted to the train base**. Byte-identical to `005dcb2171`
  (`git diff 005dcb2171 -- tests/complexity-gate.sh` prints nothing). It still exits 2 with
  `complexity-gate: lizard is not installed — run: pip install lizard` at tests/complexity-gate.sh:78-81,
  and still exits 1 on a regression.
- `tests/CMakeLists.txt:7563-7580` - `NoteCanvasComplexityGate` loses round 1's
  `SKIP_RETURN_CODE 77` and keeps its command, working directory and 300 s timeout exactly as train
  29 registered them; the comment now states that this ratchet must fail, never skip, on a host that
  cannot measure. `ComplexityGateMissingTool` is registered beside it (POSIX only).
- `tests/complexity-gate-missing-tool-check.py` - the regression test now holds the **no-skip** rule
  rather than the skip: with a `python3` that cannot import lizard the gate must exit non-zero and
  must not return 77 (CTest's skip code), so no host can report this ratchet green or skipped
  without measuring it; with a `python3` that answers the probe the gate must go on and print its
  measurement line. Its sibling `tests/complexity-regression-check.py:84-85` may skip because it
  re-measures nine named functions; this gate is the ratchet itself, so it may not.
- `tests/fork-sources.txt`, `tests/upstream-modifications.txt` - registration and the ledger line
  for the inherited `tests/CMakeLists.txt`, rewritten for round 2.

## RED (the weakened gate is caught)

`git diff HEAD -- tests/complexity-gate.sh tests/CMakeLists.txt > …/logs/fix.patch` -> exit **0**
(58 lines); `git apply -R …/logs/fix.patch` -> exit **0** (tree back to round 1's skip);
`python3 tests/complexity-gate-missing-tool-check.py .` -> exit **1**:

```
NO TOOL: the gate exited 77 (CTest SKIP_RETURN_CODE), so a host without lizard would report this ratchet skipped instead of failed
```

(`test-2-red-skip.log`)

## GREEN (the restored gate passes)

- `git apply …/logs/fix.patch` -> exit **0**;
  `python3 tests/complexity-gate-missing-tool-check.py .` -> exit **0**,
  `complexity-gate: refuses to pass or skip without lizard, and measures when it can`
  (`test-3-green-restored.log`).
- `cmake --build build --target zene -j4` -> exit **0** (`build-1.log`, re-ran CMake so the new
  registration exists: `ctest -N` lists 911 NoteCanvasComplexityGate, 912 ComplexityGateMissingTool,
  913 complexity-regression-check).
- From `build/tests`, the three-test `ctest -R` family -> exit **0**, 3/3 passed (`test-4-family.log`).

## Gates

`FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
-> exit **0** (`gates-1-feature-check.log`, 7 changed files, base `005dcb217`):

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

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted (round 1's skip restored): exit **1**, `NO TOOL: the gate exited 77 …` (`test-2-red-skip.log`).
  Restored: exit **0** (`test-3-green-restored.log`), and the same three-test `ctest -R` family exits
  **0** (`test-4-family.log`). Commands and exits are in RED/GREEN above.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the gate's own
  `python3` lookup on `PATH`: the check writes a two-line `/bin/sh` `python3` (one that cannot import
  lizard, one that answers the probe then delegates to `sys.executable`) into a
  `tempfile.TemporaryDirectory` and puts that directory first on `PATH`, with `PYTHONNOUSERSITE=1`
  so the delegated scan cannot borrow this host's user-site lizard. Two runs, no clock, no network,
  no build, 0.2 s.
- **The fix is at the cause and complete; every caller and sibling checked.** The cause of round 1's
  send-back was a registration mapped to a skip; the skip is gone from both halves - the script is
  byte-identical to the train base (`git diff` empty) and the registration has no
  `SKIP_RETURN_CODE` (tests/CMakeLists.txt:7565-7568). The guard is shared by all three scopes
  (`fork`, `all`, `tools`) because it runs before any measurement and after the scope dispatch
  (tests/complexity-gate.sh:61), so every scope fails the same way; the sibling
  `complexity-regression-check` keeps its own skip, which is correct for a nine-function re-measure
  and is unchanged.
- **No collateral damage.** The product source tree is untouched: `git status` shows only test
  files, and no baseline was re-anchored (`tests/complexity-baseline.tsv` is unmodified; 61
  over-target functions before and after). Exit 1 still means a regression, exit 2 still means the
  tool is missing, `--check` still refuses to write the baseline, and a host with lizard sees exactly
  the behaviour it had before this lane: `NoteCanvasComplexityGate` Passed 19.01 s (`test-4-family.log`).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** FALSE-POSITIVE, and the contract is the gate's own exit paths:
  tests/complexity-gate.sh:208-217 (only a `REGRESSION:` row sets exit 1) and tests/complexity-gate.sh:78-81
  (the tool guard), and the 61 over-target functions are all in `tests/complexity-baseline.tsv`, so
  the tree at `005dcb2171` has zero ratchet regressions (`gate-1-restored.log`). The train's own run
  of this exact test passes (`gate-0-0.log:11751`, `:11744` above). A host without lizard failing the
  test is the intended enforcement - now explicitly required, not skipped.
- **Round 1's send-back.** "[weakened-check] A missing lizard dependency now turns the existing
  NoteCanvasComplexityGate failure into a skipped gate" - accepted and reverted: the script is
  byte-identical to the base, the registration carries no skip code, `PYTHONNOUSERSITE=1 ctest`
  exits **8** `***Failed` (`test-5-nolizard-fails.log`), and the new check makes any future skip a
  red test rather than a silently green suite (`test-2-red-skip.log`).

## Other findings

- `tests/complexity-gate.sh` scans the same 2888-file list three times (lines 91, 113 and 129:
  the CSV, the `total` recount and `--warnings_only`). It is why the test spends ~20 s of its 300 s
  budget. Not changed here: it is a speed-up, not this bug, and no deterministic test can hold it
  without timing.
- The fff grep tool returned `0 matches` for strings known to exist outside the worktree, so the
  train logs above were read by targeted reads of the named files, not by a tree walk.

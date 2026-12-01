FIXED

# Cluster testfix-NoteCanvasComplexityGate

Finding: "train: test NoteCanvasComplexityGate fails on the train branch" (Luna's patrol, title
only, no line numbers).

Verdict: the *complexity ratchet itself* has no regression on the train - the train's own gate run
passes the test, and the tree reports 0 regressions relative to its committed baseline. The failure
the patrol saw is real but is not a complexity regression: where lizard is not installed the gate
exits 2 and CTest reports `NoteCanvasComplexityGate ***Failed`, which is a capability gap recorded
as a test failure. That branch now returns this repo's "could not run" code (77) and the
registration maps it to a skip, so the test reports `***Skipped` on such a host and still fails on a
real regression everywhere the tool exists.

## Evidence

The failure is not a ratchet regression:

- Train's own full-suite gate run at 2026-12-01 02:30Z,
  `~/.config/kads/zene/state/runs/train/20261201T023002090Z/gate-0-0.log:11751`:
  `921/1119 Test  #921: NoteCanvasComplexityGate ... Passed 23.07 sec`. Same line in the previous
  run, `.../20261130T232951530Z/gate-0-0.log` (916/… Passed 23.18 sec).
- `tests/complexity-gate.sh --check` at HEAD (base of this branch, `005dcb2171`): exit **0**,
  `29376 functions in the fork scope; 61 exceed CCN 10`, every over-target function grandfathered,
  zero `REGRESSION:` lines, `PASS (check mode: no regressions; baseline not written)`
  (`gate-1-check.log`).
- Same gate with hosted CI's lizard 1.25.1 (`pip install --target …/scratch-ci-python lizard==1.25.1`,
  `pip-lizard-1.log`, exit 0), the version tests/complexity-regression-check.py:11 names:
  exit **0**, `29411 functions … 61 exceed CCN 10`, zero `REGRESSION:` lines (`gate-2-ci-lizard.log`).
- An independent code-only checkout of the same commit, made by another lane's `feature_check.py`
  on 2026-12-01 01:33, recorded the same answer:
  `~/.local/share/zene-bunny-fix/qwen/gate-baselines/005dcb217181ec30a774f9de43400a56337095b6.json`
  is `{"complexity": [], "file-length": []}` and its `-complexity.log` ends
  `PASS (check mode: no regressions; baseline not written)`.
- `tests/complexity-gate.sh --check` cannot fail for any other reason: the only non-regression exit
  paths are the usage errors (lines 44-76, unreachable from the registered command) and the
  missing-tool guard at tests/complexity-gate.sh:81.

The missing-tool failure, reproduced (this is the defect fixed here):

- `PYTHONNOUSERSITE=1 python3 -c "import lizard"` -> `ModuleNotFoundError: No module named 'lizard'`.
- `PYTHONNOUSERSITE=1 bash tests/complexity-gate.sh --check` -> exit **2**,
  `complexity-gate: lizard is not installed — run: pip install lizard` (`gate-3-no-lizard.log`).
- From `build/tests`, `PYTHONNOUSERSITE=1 ctest -R '^NoteCanvasComplexityGate$' --output-on-failure`
  -> exit **8**, `1/1 Test #911: NoteCanvasComplexityGate ***Failed 0.03 sec`
  (`test-2-nolizard.log`). That is exactly what a patrol running the suite in a host/container
  without lizard sees; the fleet has hit it before and written it down: commit `26af1aeba6`
  ("lizard is not installed in this container, so tests/complexity-gate.sh exits 2") and
  `feature_check.py`'s own comment ("2026-11-30: 'lizard is not installed' exits 2 inside the fix
  jails").

The same repo already answers this question the other way for the sibling check: tool-dependent
checks report 77 and are registered with `SKIP_RETURN_CODE 77` - `tests/complexity-regression-check.py:84-85`
prints `SKIP: lizard is not installed …` and returns 77, registered at tests/CMakeLists.txt:7593;
`SKIP_RETURN_CODE 77` is used by 41 other registrations before this change (tests/CMakeLists.txt:3563,
3578, 6930, …). `NoteCanvasComplexityGate` (registered at tests/CMakeLists.txt:7567-7570) was the
one source-only complexity check that failed instead of skipping.

## The fix

- `tests/complexity-gate.sh:81-88` - the missing-lizard guard now prints the sibling's
  `SKIP: lizard is not installed (pip install lizard) - cannot measure complexity` and exits 77
  instead of 2; the header documents the exit codes. Nothing else in the gate changes: exit 1 is
  still a regression, exit 2 is still a usage error, `--check` still never writes the baseline.
- `tests/CMakeLists.txt:7563-7578` - `NoteCanvasComplexityGate` gains `SKIP_RETURN_CODE 77`; the new
  `ComplexityGateMissingTool` check is registered (POSIX only, because its seam is a `/bin/sh` shim).
- `tests/complexity-gate-missing-tool-check.py` - the regression test (new, fork-sources registered).
- `tests/fork-sources.txt` - registers the new check; `tests/upstream-modifications.txt` - the ledger
  entry for the inherited `tests/CMakeLists.txt`.

## RED (before the fix)

- `python3 tests/complexity-gate-missing-tool-check.py .` -> exit **1**,
  `MISSING TOOL: gate exited 2, expected 77 (SKIP_RETURN_CODE)` (`test-5-red.log`).

## GREEN (after the fix)

- `cmake --build build --target zene -j4` -> exit **0** (`build-3-zene.log`), which re-ran CMake and
  registered test #912.
- From `build/tests`, `ctest -R '^(NoteCanvasComplexityGate|ComplexityGateMissingTool|complexity-regression-check)$' --output-on-failure`
  -> exit **0**, 3/3 passed (19.33 s, 0.22 s, 0.58 s) (`test-6-green.log`).
- From `build/tests`, `PYTHONNOUSERSITE=1 ctest -R '^(NoteCanvasComplexityGate|ComplexityGateMissingTool)$' --output-on-failure`
  -> exit **0**, `911 NoteCanvasComplexityGate ***Skipped 0.03 sec`, `912 ComplexityGateMissingTool
  Passed`, `The following tests did not run: 911 - NoteCanvasComplexityGate (Skipped)`
  (`test-7-nolizard-skip.log`). This is the behaviour the finding asked for: the host cannot
  measure, so the test says so.

## Step 4b (the test catches the bug)

- `git diff -- tests/complexity-gate.sh tests/CMakeLists.txt > …/logs/fix.patch` -> exit **0** (60 lines).
- `git apply -R …/logs/fix.patch` -> exit **0** (product change reverted; the test and its
  registration lists left in place).
- `python3 tests/complexity-gate-missing-tool-check.py .` -> exit **1**,
  `MISSING TOOL: gate exited 2, expected 77 (SKIP_RETURN_CODE)` (`test-8-red-after-revert.log`).
- `git apply …/logs/fix.patch` -> exit **0**; `cmake --build build --target zene -j4` -> exit **0**
  (`build-4-reapply.log`).
- From `build/tests`, the same three-test `ctest -R` -> exit **0**, 3/3 passed (`test-9-green-after-reapply.log`).

## Negative control (the ratchet still catches a real regression)

- Appended a 12-branch `zeneNegativeControlComplexity` (CCN 11) to `src/core/ImportDetectionKey.cpp`,
  ran `bash tests/complexity-gate.sh --check` -> exit **1**,
  `REGRESSION: new function over target: zeneNegativeControlComplexity@141-155@src/core/ImportDetectionKey.cpp (CCN 11)`,
  `FAIL: complexity ratchet regressed (check mode: baseline not written)`, `62 exceed CCN 10`
  (`gate-4-negative-control.log`). Reverted with `git checkout -- src/core/ImportDetectionKey.cpp`;
  `git status --porcelain` shows only this cluster's files.

## Gates

`FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
-> exit **0** (`gates-1-feature-check.log`):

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

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: exit **1**, `MISSING TOOL: gate exited 2, expected 77` (`test-8-red-after-revert.log`);
  restored: exit **0** (`test-9-green-after-reapply.log`). Commands and exits in step 4b above.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the gate's own
  `python3` lookup on `PATH`: the check writes a two-line `/bin/sh` `python3` (one that cannot import
  lizard, one that answers the probe then delegates) into a `tempfile.TemporaryDirectory` and puts
  it first on `PATH`; `PYTHONNOUSERSITE=1` keeps the delegated run independent of the host's user
  site, so the answer is the same on a host with lizard and on one without. Two runs, no clock, no
  network, no build, 0.2 s. The second branch (a probe that answered must never yield 77) is the
  guard against a test that would pass by always skipping.
- **The fix is at the cause and complete; every caller and sibling checked.** The cause is the exit
  code of the tool guard, shared by all three scopes (`fork`, `all`, `tools`): the guard sits after
  the scope dispatch (tests/complexity-gate.sh:61) and before any measurement, so all three scopes
  report the same skip; the sibling `tests/complexity-regression-check.py` already returned 77
  and is unchanged; the one registration that runs this gate now carries the same
  `SKIP_RETURN_CODE 77` as that sibling. Callers that treat any non-zero exit as "did not run"
  (`feature_check.py`'s `broken` row) still do, unchanged.
- **No collateral damage.** Old projects and saved data are untouched - the change is two test
  scripts and a registration list. No limit was relaxed: exit 1 (a regression) and exit 2 (usage)
  keep their meanings, `--check` still refuses to write the baseline, the baseline file is not
  touched (`git status` shows no `tests/complexity-baseline.tsv` change), and the negative control
  above shows a new over-target function is still a hard failure. Hosts that have lizard see exactly
  the previous behaviour: `test-6-green.log` (Passed 19.33 s) is the same test that passed at HEAD
  before the change (`test-1-red.log`, Passed 18.21 s).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not claimed - the verdict is FIXED, and the defect is the exit code at
  tests/complexity-gate.sh:81-87 against the contract its sibling states at
  tests/complexity-regression-check.py:84-85 (a host that cannot measure reports 77/SKIP), with the
  red run above as the proof that the old exit 2 surfaced as a failed test.
- **If your verdict is FIXED: what the patrol saw and why it is not a ratchet regression.** The
  train's own run passes the test (train log line above) and the tree has zero regressions at the
  base commit (`gate-1-check.log`, `gate-2-ci-lizard.log`, and the independent cached base listing).
  The failure reproduces only where lizard is absent, and CTest reported it as a failure rather than
  a skip - now it reports a skip (`test-7-nolizard-skip.log`).

## Other findings

- `tests/complexity-gate.sh` runs `python3 -m lizard` over the same 2888-file list twice (line 91 for
  the CSV, and again for the `total` count) plus a third time with `--warnings_only`. That is ~3x the
  work of one scan and it is the reason the test takes ~20 s of its 300 s budget. Not changed here:
  it is a speed-up, not this bug, and no deterministic test can hold it without timing.
- Shell search and the fff grep tool could not search outside the worktree in this session (a query
  for a string known to exist under `~/.config/kads/zene/state/` returned `0 matches`), so the train
  run logs above were read by scanning those named files directly, not by a tree walk.

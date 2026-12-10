FALSE-POSITIVE

# Cluster gui-1203-session-separate-a-sample-into-stems-3b4bd1c257a9

Finding (Luna patrol, 050/m0-train-61): "Stem separation correctly reports that its model is
unavailable", `src/core/ControlStemSupport.cpp:211`. The sweep drove "Split to stems > Standard" on a
sample clip; Zene refused to start separation and explained that `htdemucs-fp16.onnx` was not found,
with instructions for supplying it; no stem tracks appeared.

## Decision

Not a product defect. The message the sweep saw is the documented, intended refusal for a stem
backend that cannot run, and the finding's own expected use allows it ("on failure a message
explains the error"). The sweep runs in an environment where a job *cannot* start on any build: its
GUI driver starts Zene through this tree's control-socket harness, which gives the instance a fresh
temporary `HOME`/`XDG_DATA_HOME` (so no model is on disk) and sets `LMMS_STEM_OFFLINE=1` by default
(so no first-use fetch is allowed). In a stock user environment the same absent model takes the other
GUI branch and offers the download instead; with a model present, the same menu item starts the job
and the stem tracks appear (run below).

## Evidence

1. The refusal is one of two documented GUI branches, and the sweep hit the second:
   - `src/gui/StemSplitController.cpp:181-215` `ensureBackendReady`: `:184` reads `stem.get_state`;
     `:190` reads `fetch_on_first_use`; `:191-207` is the branch taken when a fetch IS possible (a
     question naming the model, size, licence, model card and destination, then the job starts on
     Yes); `:209-213` is the branch taken when it is not: "Stem separation is not ready.\n\n<reason>"
     and return. The caller (`:238`) then stops: `if (!ensureBackendReady(&fetching)) { return; }`.
   - The command half agrees with the GUI half: `src/core/ControlStemSupport.cpp:210-215`
     (`stem.job_start` refuses only when the engine is unavailable AND not fetchable). This is the
     line the finding cites (line 211 in the patrol's numbering).
2. `fetch_on_first_use` is true only when a fetch can actually work: it is filled from `fetchable()`
   at `src/core/ControlStemSupport.cpp:197`, defined at `:393-404` (this build has the in-process
   backend, so it is `StemModelStore::canFetchDefaultModel()`), which is
   `src/core/StemModelStore.cpp:238-249`: false when the model is already usable, when
   `LMMS_STEM_MODEL` is set, or when `isOffline()` (`:229-233`, i.e. `LMMS_STEM_OFFLINE` set and not
   "0") is true.
3. The intended contract, in the tree:
   - `docs/KNOWN-LIMITATIONS.md:1874`: "... without those, every job is refused and says why."
   - `docs/KNOWN-LIMITATIONS.md:1875-1881`: "**The model is fetched on first use, never bundled.** ...
     `LMMS_STEM_OFFLINE` turns this off, and so does an explicit `LMMS_STEM_MODEL` path.
     `stem.get_state` reports `fetch_on_first_use`. The GUI's "Split to stems" action asks first
     (name, size, licence, model card, destination) and then fetches the model through the same job
     worker."
   - `src/core/ControlCommandsStems.cpp:313-315` (the `stem.get_state` contract: `fetch_on_first_use`
     needs the model absent, the default spec pinned, no `LMMS_STEM_MODEL` and `LMMS_STEM_OFFLINE`
     unset) and `:357-359` (`stem.job_start`: "An absent model that IS fetchable ... does not refuse:
     the job fetches the pinned 166 MB file on its own worker first").
4. Why the sweep was in the refusing state: `tests/control_socket_harness.py:241-245` redirects
   `HOME`, `XDG_CONFIG_HOME` and `XDG_DATA_HOME` into the instance's own temporary directory, and
   `:248` is `env.setdefault("LMMS_STEM_OFFLINE", "1")` - with the comment that a test which means to
   fetch sets `LMMS_STEM_OFFLINE=0` in its own `extra_env`. The sweep driver's `extra_env`
   (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/gui.py:214-217`) sets only display and
   accessibility variables, so the harness default applies.
5. The patrol's own re-triage of this very run agrees: in
   `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-61/needs-retest.jsonl`,
   entry `session|b-split-to-stems-tracks` (train 050/m0-train-61) has `"real": false`,
   `"not_real_why": "The separation action never started because the required model was unavailable;
   this run does not establish a defect in stem generation or its undo behavior."`, and asks for a
   retest with the model provisioned or enabled.
6. First-hand runtime check of both readiness states on this worktree's own `build/zene`
   (`probe-stem-state-2.log`, re-run in round 2), empty model directory, two instances differing only in
   `LMMS_STEM_OFFLINE`:
   - `LMMS_STEM_OFFLINE='1'` (the harness/sweep state): `available=false`,
     `fetch_on_first_use=false`, backend `onnxruntime-cpp 1.28.0`, error "Model file not found:
     <tmp>/data/zene/models/stems/htdemucs-fp16.onnx (the in-process ONNX Runtime backend was compiled
     in; set LMMS_STEM_MODEL or drop the model into the model directory)" - the text the sweep
     reports, produced by `probe()` (`src/core/ControlStemSupport.cpp:406-424`, message at
     `:413-414`). With that state the GUI takes `:209-213`.
   - `LMMS_STEM_OFFLINE='0'` (a stock user environment, same empty model directory):
     `available=false`, `fetch_on_first_use=true`. With that state the GUI takes the ask branch
     `:191-207` and starts the job on Yes; `stem.job_start` then runs the provisioner on the job
     worker (`src/core/ControlStemSupport.cpp:140`).
7. First-hand run of the tree's own GUI test for this exact control, with a model provisioned the way
   the sweep lacks it: `tests/src/gui/StemSplitMenuTest.cpp:170-171` points `LMMS_STEM_MODEL` at the
   committed 4-output stub model, then
   `testClipMenuSplitsAtTheChosenQualityAndKeepsTheSource` builds the clip's "Split to stems" submenu,
   triggers its "High quality" item, waits for the job, and asserts four stem tracks appeared, the
   progress and completion dialogs name the effective setting, and the source clip is untouched.
   Run again in round 2: `4 passed, 0 failed, 0 skipped`, `EXIT=0` - log `test-9-menu.log`. So the
   sweep's expected outcome ("tracks appear on success") holds whenever a model exists, and the
   observed run failed only for the missing model.

## Commands run (EXIT codes)

The logs named in this section are the round-1 folder
`.../gui-1203-...r1/logs/`; the round-2 runs (the contract test, its mutations, the gates and the
repeated probe and menu test) are in `.../gui-1203-...r2/logs/` and are listed in "Round 2" above.
No product file was changed, so there is no product RED/GREEN pair: the closure is a claim with code
and runtime evidence, plus the contract test whose RED and GREEN are recorded in Round 2.

```
# both readiness states, on the real binary and its control socket (2 instances)
# round 1: $L/probe-stem-state-1.log (EXIT=0); round 2 re-run: $L/probe-stem-state-2.log (EXIT=0)
cd <worktree> && L=<logs> && QT_QPA_PLATFORM=offscreen timeout 280 \
    python3 $L/probe-stem-state.py "$PWD" > $L/probe-stem-state-2.log 2>&1; echo EXIT=$?
EXIT=0
  === PASS ===   (the four lines quoted in Evidence 6)

# build the tree's two GUI stem tests (their executables were absent from build/tests)
cd <worktree> && cmake --build build --target StemSplitMenuTest StemSplitBackgroundTest -j4 \
    > $L/build-1.log 2>&1; echo EXIT=$?
EXIT=0

# the stem tests this tree registers, and the two GUI ones, run from build/tests
cd <worktree>/build/tests && ctest -N -R 'Stem' > $L/ctest-list-1.log 2>&1; echo EXIT=$?
EXIT=0
cd <worktree>/build/tests && ctest -N -R '^StemSplit' > $L/ctest-list-2.log 2>&1; echo EXIT=$?
EXIT=0
  Test #725: StemSplitPipelineTest / #726: StemSplitMenuTest / #727: StemSplitBackgroundTest
cd <worktree>/build/tests && ctest -R '^(StemSplitMenuTest|StemSplitBackgroundTest)$' \
    --output-on-failure > $L/test-1.log 2>&1; echo EXIT=$?
EXIT=0
  100% tests passed out of 2
cd <worktree>/build/tests && QT_QPA_PLATFORM=offscreen timeout 280 ./StemSplitMenuTest \
    > $L/test-2.log 2>&1; echo EXIT=$?
EXIT=0
  Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted
cd <worktree>/build/tests && QT_QPA_PLATFORM=offscreen timeout 280 ./StemSplitBackgroundTest \
    > $L/test-3.log 2>&1; echo EXIT=$?
EXIT=0
  Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted

# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length    RESULT: PASS

# completion check
cd <worktree> && python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py "$PWD" \
    gui-1203-session-separate-a-sample-into-stems-3b4bd1c257a9 > $L/submit-check-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  commits on the branch / working tree clean / report /
        tests added or changed (claim-only closure) / gates (feature_check.py)
  RESULT: PASS - submit
```

## Round 2 - the contract test this proof now carries

The round-1 review asked for an artifact that shows the behaviour, not only a claim:

> proof fits the claim: no artifact shows `code-reference-or-test` (kind code-reference (path and line
> that show the behaviour) or a regression-test)

Round 2 adds the regression-test half: two deterministic cases in the **existing** stem-controller
test target, `tests/src/gui/StemSplitBackgroundTest.cpp`, driven through the real
`gui::StemSplitController` and the real registered `stem.get_state` / `stem.job_status`:

- `offlineActionExplainsTheMissingModelAndStartsNoJob` - the model absent, no fetch allowed
  (`LMMS_STEM_OFFLINE=1`, the sweep harness's state): **one** message box, "Stem separation is not
  ready." followed by the engine's own reason, and **no** stem job. This is the finding's
  observation; a change that hides the explanation or starts a job here fails.
- `fetchableActionAsksToDownloadInsteadOfRefusing` - the same clip, the same click, the same empty
  model directory, but a fetch allowed (a stock build): the action asks "Download it now from ..."
  for `htdemucs-fp16` and answering other than Yes starts nothing. A change that refuses a user who
  could download fails here.

They are declared before the cases that run a job because a successful backend probe is remembered
for the process (`src/core/ControlStemSupport.cpp:151-160`). Each case sets and restores its own
environment through an RAII helper, so no case leaks "no model" into another. After the second one,
`prepareBackendForLaterCases()` puts the committed stub model at the path the surface's separator
holds - `OnnxRuntimeStemSeparator` fixes `StemModelStore::defaultModelPath()` in its constructor
(`src/core/OnnxRuntimeStemSeparator.cpp:191-194`), and the surface builds it on first use.

**A new test file would not build in this lane.** Adding a target needs a CMake configure, and the
lane guard refuses one:

```
cmake -S <worktree> -B <worktree>/build > $L/configure-1.log 2>&1; echo EXIT=$?
EXIT=97
  bunny-guard: configuring is the parent's job; the lane build tree is already configured.
  Use 'cmake --build build --target <t>'.
```

So the cases went into an existing target, and no `tests/CMakeLists.txt`, `tests/fork-sources.txt` or
`tests/all-sources.txt` line changed (the temporary registrations for a new file were reverted).

**RED and GREEN, with the product code changed and restored.** There is no product change in this
cluster, so RED is a temporary mutation of the refusal path, applied as a patch file, built, run, then
reversed with `git apply -R` and run again:

| # | What the product code is | Build (EXIT) | Run (EXIT) | Result |
|---|--------------------------|--------------|------------|--------|
| 1 | committed code, cases added | `build-5.log` (0) | `test-4.log` (0) | `Totals: 9 passed, 0 failed, 0 skipped` |
| 2 | `mutation-1.patch`: `if (fetchable)` -> `if (false && fetchable)` in `StemSplitController.cpp:191` | `build-6.log` (0) | `test-5-red-mutation-1.log` (**1**) | `FAIL!  : fetchableActionAsksToDownloadInsteadOfRefusing() 'said.contains("Download it now from")' returned FALSE. (Stem separation is not ready.` at `StemSplitBackgroundTest.cpp(318)`; `Totals: 8 passed, 1 failed` |
| 3 | mutation reversed (`git apply -R`, EXIT 0) | `build-7.log` (0) | `test-6-green-after-mutation-1.log` (0) | `Totals: 9 passed, 0 failed` |
| 4 | `mutation-2.patch`: the "not ready" warning deleted (refuse silently) | `build-8.log` (0) | `test-7-red-mutation-2.log` (**1**) | `FAIL!  : offlineActionExplainsTheMissingModelAndStartsNoJob() 'said.contains("Stem separation is not ready.")' returned FALSE.` at `StemSplitBackgroundTest.cpp(292)`; `Totals: 8 passed, 1 failed` |
| 5 | mutation reversed (`git apply -R`, EXIT 0); final state, no product change | `build-9.log` (0) | `test-8-green-final.log` (0), `ctest-1.log` (0) | `Totals: 9 passed, 0 failed, 0 skipped`; `100% tests passed out of 1` |

The final run on the exact source this report is committed with is `test-10-final.log`
(`build-10.log`): `Totals: 9 passed, 0 failed, 0 skipped`, `EXIT=0`.

Gates and the completion check, on that same tree (logs in the round-2 folder):

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length    RESULT: PASS
cd <worktree> && python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py "$PWD" \
    gui-1203-session-separate-a-sample-into-stems-3b4bd1c257a9 > $L/submit-check-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  commits on the branch / working tree clean / report / tests added or changed / gates
  RESULT: PASS - submit
```

```
# RED, mutation 1 (drop the ask-to-download branch)
cd <worktree> && git diff -- src/gui/StemSplitController.cpp > $L/mutation-1.patch; echo EXIT=$?
EXIT=0
cd <worktree> && cmake --build build --target StemSplitBackgroundTest -j4 > $L/build-6.log 2>&1 \
    && cd build/tests && QT_QPA_PLATFORM=offscreen timeout 280 ./StemSplitBackgroundTest \
    > $L/test-5-red-mutation-1.log 2>&1; echo EXIT=$?
EXIT=1
# GREEN, mutation reversed
cd <worktree> && git apply -R $L/mutation-1.patch; echo EXIT=$?
EXIT=0
cd <worktree> && cmake --build build --target StemSplitBackgroundTest -j4 > $L/build-7.log 2>&1 \
    && cd build/tests && QT_QPA_PLATFORM=offscreen timeout 280 ./StemSplitBackgroundTest \
    > $L/test-6-green-after-mutation-1.log 2>&1; echo EXIT=$?
EXIT=0
# RED, mutation 2 (refuse silently) and GREEN after reversing it: build-8/test-7 (EXIT 1),
# git apply -R (EXIT 0), build-9/test-8 (EXIT 0), ctest-1 (EXIT 0)
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   There is no product change in this cluster (verdict FALSE-POSITIVE), so the pair is proven against
   the refusal path itself, in Round 2: mutation 1 (drop the ask-to-download branch) makes
   `fetchableActionAsksToDownloadInsteadOfRefusing` fail (`test-5-red-mutation-1.log`, **EXIT=1**,
   `StemSplitBackgroundTest.cpp(318)`); mutation 2 (refuse silently) makes
   `offlineActionExplainsTheMissingModelAndStartsNoJob` fail (`test-7-red-mutation-2.log`, **EXIT=1**,
   `StemSplitBackgroundTest.cpp(292)`); with each mutation reversed the same binary reports
   `9 passed, 0 failed, 0 skipped` (`test-6-green-after-mutation-1.log`, `test-8-green-final.log`,
   **EXIT=0**). `git diff -- src/` is empty in the committed tree.
2. **The test is deterministic.** The two cases use no timing, sleeps or threads of their own: the
   outcome is a pure function of `LMMS_STEM_OFFLINE` and of the model directory being empty, both set
   by the case itself and restored by an RAII helper. The message boxes are answered by the file's
   existing 10 ms watcher, so no modal loop outlives a case; the job ledger is read through
   `stem.job_status` before and after. The runtime probe is bounded by the harness's readiness poll
   (`control.ping` -> `engine_ready`, `tests/control_socket_harness.py:455`), not by a sleep, and the
   two states differ in exactly one environment variable.
3. **The fix is at the cause and complete; every caller and sibling checked.** Nothing was changed in
   the product. The refusal has exactly two entry points and they agree: the GUI banner
   (`src/gui/StemSplitController.cpp:181-215`) and `stem.job_start`
   (`src/core/ControlStemSupport.cpp:210-215`); both gate on availability AND fetchability, and both
   read the same `stem.get_state` fields (`available`, `fetch_on_first_use`,
   `src/core/ControlStemSupport.cpp:197`). No command file was changed, so the sibling-command
   question does not arise.
4. **No collateral damage.** No source, data, save-format or command file changed; old projects and
   saved data load exactly as before, and no limit or check was added. The test touches only its own
   process's environment and temporary directories, and restores both.
5. **If ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract.** Given in Evidence:
   `src/gui/StemSplitController.cpp:181-215` (both branches), `src/core/ControlStemSupport.cpp:140`,
   `:197`, `:210-215`, `:393-404`, `:406-424`, `src/core/StemModelStore.cpp:229-233`, `:238-249`,
   `docs/KNOWN-LIMITATIONS.md:1874` and `:1875-1881`, `src/core/ControlCommandsStems.cpp:313-315` and
   `:357-359`, plus the harness line (`tests/control_socket_harness.py:241-248`), the sweep driver's
   `extra_env` (`ux-sweep/gui.py:214-217`), the patrol's own `real: false` triage, the runtime probe,
   and the contract test that passes on the committed code and fails on either mutation.


## Other findings

- The sweep cannot exercise stem separation end to end: its harness forces `LMMS_STEM_OFFLINE=1` and a
  fresh data directory (`tests/control_socket_harness.py:241-248`), so any sweep use that expects stem
  tracks to appear fails for environment reasons. The owner of the sweep should seed a model
  (`LMMS_STEM_MODEL`, as `tests/src/gui/StemSplitMenuTest.cpp:170-171` does) or pass
  `LMMS_STEM_OFFLINE=0` for those uses.
- Not fixed here, outside the finding: the refusal text shown to users carries a build note - "(the
  in-process ONNX Runtime backend was compiled in; set LMMS_STEM_MODEL or drop the model into the
  model directory)" (`src/core/ControlStemSupport.cpp:413-414`). It names the remedy, but it reads
  like a developer note inside a user-facing dialog.

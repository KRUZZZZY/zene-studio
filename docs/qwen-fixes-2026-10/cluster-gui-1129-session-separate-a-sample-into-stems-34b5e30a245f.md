FALSE-POSITIVE

# Cluster gui-1129-session-separate-a-sample-into-stems-34b5e30a245f

Finding (Luna patrol, 050/m0-train-55): "Missing stem model produces the expected explanatory
refusal", `src/gui/StemSplitController.cpp:209`. The sweep drove "Split to stems > Standard" on a
sample clip, the app said stem separation was not ready because the model file was missing and gave
a model-directory remedy, and no stem tracks appeared.

## Decision

Not a product defect. The refusal is the documented contract for a stem backend that cannot run,
and the expected use allows exactly this outcome ("on failure a message explains the error"). The
observation is produced by the sweep's own environment: its GUI driver starts Zene through the
tree's control-socket harness, which gives every instance a fresh temporary data directory and
turns fetching off by default (`LMMS_STEM_OFFLINE=1`), so there is neither a model to use nor a
first-use fetch to run. A job could not have started in that state on any build.

## Evidence

1. The controller has two readiness branches, and the sweep hit the second:
   - `src/gui/StemSplitController.cpp:190` reads `stem.get_state`'s `fetch_on_first_use`;
     `:191-207` is the branch taken when a fetch IS possible: it asks the user (name, size,
     licence, model card, destination) and continues when the answer is Yes.
   - `src/gui/StemSplitController.cpp:209-214` is the branch taken when it is NOT possible: it
     shows "Stem separation is not ready.\n\n<reason>" and returns; the caller
     (`:237-238`) then does nothing else. This is the message the sweep saw.
2. `fetch_on_first_use` is true only when a fetch can actually work:
   - `src/core/ControlStemSupport.cpp:197` fills the field from `fetchable()`;
     `:393-404` requires `StemModelStore::canFetchDefaultModel()` (and, in a non-ONNX build, a
     discovered interpreter and CLI).
   - `src/core/StemModelStore.cpp:238-249` answers false when the model is already usable, when
     `isOffline()` (`:229-233`, i.e. `LMMS_STEM_OFFLINE` set and not "0") is true, or when
     `LMMS_STEM_MODEL` names the operator's own file.
   - The default spec IS pinned (`src/core/StemModelStore.cpp:101-118`: URL, SHA-256,
     `sizeBytes = 165612636`), so a stock build with no model and no offline flag is fetchable.
3. The intended contract, in the tree:
   - `docs/KNOWN-LIMITATIONS.md:1841-1842`: "... without those, every job is refused and says why."
   - `docs/KNOWN-LIMITATIONS.md:1843-1850`: "The model is fetched on first use, never bundled ...
     `LMMS_STEM_OFFLINE` turns this off ... `stem.get_state` reports `fetch_on_first_use`. The GUI's
     "Split to stems" action asks first (name, size, licence, model card, destination) and then
     fetches the model through the same job worker."
   - `src/core/ControlCommandsStems.cpp:311-315` and `:356-360` state the same rule on the command
     surface: the model "is usually what is missing"; a job that IS fetchable "does not refuse".
   - `src/core/ControlStemSupport.cpp:211-217`: `stem.job_start` refuses only when the engine is
     unavailable AND not fetchable - the same rule as the GUI, so the two paths agree.
4. First-hand runtime check of both branches (a real `build/zene`, its control socket, an empty
   temporary HOME; log `probe-stem-state-2.log`):
   - model absent, fetch allowed (`LMMS_STEM_OFFLINE=0`):
     `available:false`, `fetch_on_first_use:true`, backend `onnxruntime-cpp 1.28.0`,
     error "Model file not found: .../htdemucs-fp16.onnx (the in-process ONNX Runtime backend was
     compiled in; set LMMS_STEM_MODEL or drop the model into the model directory)".
     With that state `ensureBackendReady` takes the ask branch (`:191-207`) and starts a job on
     Yes (read from the code; the menu was not driven in this session).
   - model absent, `LMMS_STEM_OFFLINE=1` (the harness default): the same error text with
     `fetch_on_first_use:false` - which is the sweep's "not ready ... model-directory remedy"
     message and the path that returns at `:214`.
5. Why the sweep was in the second state: the sweep's GUI driver starts Zene through the tree's own
   control-socket harness (`ux-sweep/gui.py:218`, default `HARNESS_DIR` =
   `zene-cachyos/tests`), and that harness gives every instance a temporary `HOME`,
   `XDG_CONFIG_HOME` and `XDG_DATA_HOME` plus `env.setdefault("LMMS_STEM_OFFLINE", "1")`
   (`zene-cachyos/tests/control_socket_harness.py:242-248`; the same lines in this worktree's
   `tests/control_socket_harness.py:242-248`). The sweep's `extra_env`
   (`ux-sweep/gui.py:212-217`) does not lift it. So the sweep can never exercise the stems happy
   path - no model in a fresh data dir, and no first-use fetch.
6. The patrol's own re-triage of the same run already reached this conclusion for the two stem
   entries: `runs/m0-train-55/needs-retest.jsonl`, ids `session|b-stem-split-background-task` and
   `session|b-split-to-stems-tracks`, `"real": false`, "The run lacked a usable stem model/backend
   ... this is not evidence of a product defect."

## Commands run (EXIT codes)

No product file was changed, so there is no RED/GREEN pair: the closure is a claim with code and
runtime evidence (`submit_check.py` accepts it as "claim-only closure: independent QA must verify
its cited code/contract").

```
# the real app, model absent, fetch allowed then disabled (2 instances)
cd <worktree> && L=<logs> && timeout 280 python3 $L/probe-stem-state-harness.py "$PWD" \
    > $L/probe-stem-state-2.log 2>&1; echo EXIT=$?
EXIT=0

# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length    RESULT: PASS

# completion check, on the tree that holds this report (log submit-check-2.log)
python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> \
    gui-1129-session-separate-a-sample-into-stems-34b5e30a245f > $L/submit-check-2.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  commits on the branch / working tree clean / report / tests added or changed
        (claim-only closure) / gates               RESULT: PASS - submit
```

The probe output summarised above is condensed from `probe-stem-state-2.log`, whose fields and
messages are quoted exactly. `zene` was not rebuilt: nothing
in `src/`, `include/` or `tests/` changed in this session (`git status` clean before the report
commit).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Not applicable: there is no product change to revert. The verdict is FALSE-POSITIVE and the
   evidence is the code path plus the two-branch runtime probe above (`EXIT=0`,
   `probe-stem-state-2.log`). No test was added, because a test that asserted the refusal would
   pin intended behaviour, and the finding asks for a behaviour none of the code can deliver in the
   sweep's environment.
2. **The test is deterministic (no wall-clock timing, sleeps or races).** No timing is involved:
   both probe runs wait on `control.ping` reporting `engine_ready` (bounded at 120 s by
   `tests/control_socket_harness.py:455-475`) and then read one `stem.get_state` reply. The two
   states differ by one environment variable only (`LMMS_STEM_OFFLINE`), and the model store is
   empty in both, so each run is a pure function of that variable - the outputs in
   `probe-stem-state-2.log` differ in `fetch_on_first_use` and the instance's own temp paths, and
   in nothing else.
3. **The fix is at the cause and complete; every caller and sibling checked.** Nothing was changed.
   For completeness, the refusal has exactly two entry points and both follow the same rule: the
   GUI (`src/gui/StemSplitController.cpp:190-214`) and `stem.job_start`
   (`src/core/ControlStemSupport.cpp:211-217`) both gate on availability AND fetchability; the
   GUI asks before a fetch, the command fetches on the job's worker, and both are described in
   `docs/KNOWN-LIMITATIONS.md:1841-1855`.
4. **No collateral damage.** No source, data, save-format or command file changed; old projects and
   saved data load exactly as before, and no limit or check was added.
5. **For FALSE-POSITIVE, the code or the intended contract.** Given above:
   `src/gui/StemSplitController.cpp:190-214` (both branches), `src/core/ControlStemSupport.cpp:197`
   and `:393-404`, `src/core/StemModelStore.cpp:229-233` and `:238-249`,
   `docs/KNOWN-LIMITATIONS.md:1841-1855`, `src/core/ControlCommandsStems.cpp:311-315` and
   `:356-360`, plus the runtime probe.

## Other findings

- The UX sweep cannot test stem separation end to end: its harness forces `LMMS_STEM_OFFLINE=1` and
  a fresh data directory (`zene-cachyos/tests/control_socket_harness.py:242-248`), so every sweep
  finding that expects stem tracks to appear will fail for environment reasons. Whoever owns the
  sweep should run the stem uses with the model present (`LMMS_STEM_MODEL` or
  `LMMS_STEM_OFFLINE=0`) or mark them needs-context up front.
- Not fixed here, outside the finding: the refusal text shown to users contains a build detail -
  "(the in-process ONNX Runtime backend was compiled in; set LMMS_STEM_MODEL or drop the model into
  the model directory)" (`src/core/ControlStemSupport.cpp:413-414`). It names the remedy but reads
  like a developer note in a dialog.

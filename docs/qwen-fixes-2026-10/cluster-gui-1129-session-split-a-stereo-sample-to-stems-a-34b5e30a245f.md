FALSE-POSITIVE

# cluster gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f — "Stem separation stopped because no model was available"

**Verdict: FALSE-POSITIVE.** The sweep saw the documented first-use model-consent
gate, not a defect in stem-track creation or undo. A separation needs a model;
models are never bundled; with no model installed the GUI asks for consent to
fetch 165 MB, and an unattended sweep cannot answer that modal question, so no
job ran and therefore no stem tracks or undo step resulted. When a model is
present the same GUI action creates four stem tracks — proven by a registered
test run in this session.

## The code path the finding points at

- `src/gui/StemSplitController.cpp:181` `ensureBackendReady()`: returns true at
  once when `stem.get_state` reports `available` (`:186-188`); when the model is
  absent but fetchable (`:190-191`) it asks the user with
  `QMessageBox::question` (`:200`) and stops when the answer is no; when it is
  neither available nor fetchable it warns with the engine's own sentence
  (`:209-212`).
- `src/gui/StemSplitController.cpp:238`: `splitClipToStems()` returns when
  `ensureBackendReady()` is false — the stop the sweep observed.
- `src/core/ControlStemSupport.cpp:197`: `stem.get_state` publishes
  `fetch_on_first_use`; `:211` shows `stem.job_start` refuses only when the
  backend is neither available **nor** fetchable.
- `src/core/StemModelStore.cpp:238` `canFetchDefaultModel()`: no fetch when the
  model is already usable, when `LMMS_STEM_OFFLINE` is set, or when
  `LMMS_STEM_MODEL` names the operator's own file — exactly the conditions Luna
  named.
- The clip menu is unconditionally reachable under `LMMS_HAVE_STEM_SPLIT`
  (`src/gui/clips/SampleClipView.cpp:145`, and `:160` for the same entry point),
  so the action is not disabled by the missing model; the consent question is
  what stops it.

## The intended contract

- `doc/STEM-SPLIT.md:448` "## Model handling": "Models are never bundled"
  (`:450`), and "**Fetched on first use:** … Nothing is fetched when
  `LMMS_STEM_MODEL` names a file … or when `LMMS_STEM_OFFLINE` is set"
  (`:460-466`).
- `docs/KNOWN-LIMITATIONS.md:1844-1851`: "**The model is fetched on first use,
  never bundled** … `stem.get_state` reports `fetch_on_first_use`. The GUI's
  'Split to stems' action asks first (name, size, licence, model card,
  destination) and then fetches the model through the same job worker."

The ask is the design, stated in the shipped manual; removing it to make the
sweep pass would change behaviour the contract fixes, and no code path can
produce stems without model weights.

## Reproduction in this session (the sweep's precondition, live)

One script started `build/zene` with no `LMMS_STEM_*` overrides, polled
`control.ping` until `engine_ready`, then called `stem.get_state` and
`stem.model_get_state` over the control socket:

| log | instance | observed |
| --- | --- | --- |
| `repro-3-nomodel.log` | no model, network allowed | `available: false`, `model_present: false`, error `Model file not found: …/models/stems/htdemucs-fp16.onnx (the in-process ONNX Runtime backend was compiled in; …)`, **`fetch_on_first_use: true`**, `download_allowed: true` (pinned spec, 165612636 bytes) |
| `repro-4-offline.log` | no model, `LMMS_STEM_OFFLINE=1` | `available: false`, **`fetch_on_first_use: false`**, `download_allowed: false`, reason "offline mode (…) nothing is fetched; place the file from the model card … by hand" |

So on a stock machine the GUI shows the consent question (the sweep's "model
file was missing" report), and with offline mode it shows the `:209` warning.
Neither state starts a job, by design — which is what the sweep recorded.

## The expected outcome already works when a model exists

`tests/src/gui/StemSplitBackgroundTest.cpp:170` points `LMMS_STEM_MODEL` at the
committed 458-byte stub graph and sets `LMMS_STEM_OFFLINE=1`; its
`aLongInMemoryClipIsWrittenOnAWorkerThenBecomesAJob` drives the real
`StemSplitController::splitClipToStems` and asserts the completion message at
`:272` (`"Created 4 stem tracks"`). Run here: 7 passed, 0 failed, 0 skipped. That
is the same action the sweep took (the clip's "Split to stems"), with a model
present, and it produces the four stem tracks.

Undo: `stem.tracks_create` is the group's one editing verb and one undo step
(`docs/KNOWN-LIMITATIONS.md:1871-1874`; acceptance step 10 in
`tests/control-stem-commands.py:86-90`, driven at `:174`). That test is
registered as `ControlStemCommands` (`tests/CMakeLists.txt:8631`) but SKIPPED on
this host (see below), so the one-undo step is **not** re-verified in this
session; it is cited from the contract, not claimed as run.

## Commands and exit codes

All logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f.r1/logs/`.
Builds/tests were given long timeouts by running them as background processes
and waiting for completion; `ctest` ran from `build/tests`.

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `logs/repro-run.sh` (starts `build/zene`, no `LMMS_STEM_*`, calls `stem.get_state` + `stem.model_get_state`) | 0 | `repro-3-nomodel.log` |
| 2 | same script, second leg with `LMMS_STEM_OFFLINE=1` | 0 | `repro-4-offline.log` |
| 3 | `cmake --build build --target StemSplitBackgroundTest -j4` | 0 | `build-1.log` |
| 4 | `ctest -R StemSplitBackgroundTest --output-on-failure` | 0 (1/1 Passed) | `test-1.log` |
| 5 | `./StemSplitBackgroundTest` (offscreen, direct binary) | 0 (Totals: 7 passed, 0 failed, 0 skipped) | `test-1b-backgroundbinary.log` |
| 6 | `ctest -R ControlStemCommands --output-on-failure` | 0, test **Skipped** (77: no python `onnxruntime` on this host) | `test-2.log` |
| 7 | `cmake --build build --target StemSplitMenuTest -j4` | 0 | `build-2.log` |
| 8 | `ctest -R "^StemSplitMenuTest$" --output-on-failure` | 0 (ctest counts a qtest skip as passed) | `test-3.log` |
| 9 | `./StemSplitMenuTest` (offscreen, direct binary) | 0 (Totals: 0 passed, 0 failed, **1 skipped**) | `test-3b-menubinary.log` |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (RESULT: PASS) | `gates-1.log` |
| 11 | the same gate command after this report was committed (1 changed file) | 0 (RESULT: PASS) | `gates-2.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f` | 0 (RESULT: PASS - submit, no FAIL) | `submit-1.log`, and again after this table was updated: `submit-2.log` (same result) |

Notes on what the numbers mean:

- Command 1/2 exit 0 because the control replies were received; the values they
  report are above. `python3 -c "import onnxruntime"` fails on this host
  (`ModuleNotFoundError`), which is why commands 6 and 9 skip the
  external-process backend.
- Command 8 was first attempted before command 7, and `ctest` reported
  `***Not Run` (the binary did not exist). After the build the recorded run in
  `test-3.log` is the one above; `test-3b` shows it is a **skip**, not a pass, so
  nothing is claimed from it.
- No product file was changed, so there is no `fix.patch`, no RED/GREEN pair and
  no GUI-harness screenshot: the verdict is a claim about existing code and its
  contract, and the registered test in command 5 is the evidence that the
  user-facing result exists.

## Self-check

1. **Regression test fails without the change, passes with it.** No product
   change was made (FALSE-POSITIVE), so there is nothing to revert and no
   regression test was added; step 4b does not apply. The evidence is the state
   pair (commands 1-2) and the registered GUI test (commands 3-5).
2. **Determinism.** The two reproductions read a pure state
   (`stem.get_state` / `stem.model_get_state`) after `control.ping` reports
   `engine_ready`; no timing assertion, sleep or race decides the result. The
   existing GUI test I ran uses its own seams (stub model, preparation hook); I
   added none.
3. **Fix at the cause and complete.** No fix; the behaviour is the documented
   consent rule, and its two siblings (accepted fetch, offline warning) are both
   implemented in `ensureBackendReady` (`:191-205`, `:209-212`) and reproduced
   in commands 1-2.
4. **No collateral damage.** `git diff --stat` for this session touches only this
   report; `src/`, `include/` and `plugins/` are untouched, so old projects load
   and render exactly as before and no limit or check changed.
5. **FALSE-POSITIVE citation.** `src/gui/StemSplitController.cpp:181,190,200,209,238`;
   `src/core/ControlStemSupport.cpp:197,211`;
   `src/core/StemModelStore.cpp:238`; `doc/STEM-SPLIT.md:448-466`;
   `docs/KNOWN-LIMITATIONS.md:1844-1851`; and the shipped test that produces the
   four tracks with a model (`tests/src/gui/StemSplitBackgroundTest.cpp:170,272`).

## Other findings (not fixed here)

1. `StemSplitController::availabilityError()`
   (`include/StemSplitController.h:80`, `src/gui/StemSplitController.cpp:170`) has
   no callers. If a future menu gate used it, it would disable the clip action
   when the model is merely absent-but-fetchable and hide the consent path.
2. `include/ControlStemSupport.h` still documents `stemModelDownload`'s default
   call as REFUSED because "in v1 that spec is deliberately unpinned", but
   `StemModelStore::defaultModelSpec()` is pinned since owner decision 14
   (`src/core/StemModelStore.cpp:92-110`) and `ControlStemModel.cpp:118-135`
   refuses only unpinned specs. Read only; I did not call `stem.model_download`.
3. The GUI sweep ran this control with no stem model and no `LMMS_STEM_MODEL`,
   so the modal consent question could not be answered. The registered GUI test
   supplies `tests/data/stub-4stem-linear.onnx`
   (`tests/src/gui/StemSplitBackgroundTest.cpp:170`); the sweep needs the same.
4. `StemSplitMenuTest` skips itself when the external-process backend is
   unavailable (`tests/src/gui/StemSplitMenuTest.cpp:170-177`) even in a build
   that has the in-process ONNX Runtime, so the submenu path has no coverage on
   hosts without python `onnxruntime` (this one).

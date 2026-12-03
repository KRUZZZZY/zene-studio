FALSE-POSITIVE

# Cluster gui-1203-session-choose-stem-separation-quality-f-3b4bd1c257a9

Finding (Luna patrol, sweep 050/m0-train-61): "Stem quality run was blocked by the missing
model", `src/gui/StemSplitController.cpp:181`. The sweep's own record is
`session|b-split-to-stems-quality-menu` ("Choose stem separation quality (Fast, Standard, High)
from Split to Stems", `outcome: clicked`, `errors: []`): it opened the submenu on a stereo clip,
chose **Fast**, and the app answered "Stem separation is not ready", so no progress label and no
completion message appeared. Luna doubted the finding; the owner's expected use asks for the
progress and completion text that name the chosen quality.

## Decision

Not a product defect. The sentence is the readiness gate for an engine that has **no stem model
and no way to fetch one**, which is the only state a sweep instance can be in. A separation
cannot run without the weights, so no job - and therefore no progress or completion label - can
exist there; the gate names the missing file and stops before any job. With a model present the
same menu item does everything the expected use asks for: the registered GUI test drives the
item itself and asserts the progress label, the completion text, the checked item and the
untouched source clip, and it passes on this branch (below). The observed run says nothing about
the product's behaviour with the model it needs.

## Evidence

### 1. The code the finding points at (line numbers read at HEAD this session)

- `src/gui/StemSplitController.cpp:108-134` builds the submenu and has no readiness logic:
  three checkable items (`:115-118`, Fast / Standard / High), the checked one is
  `lastQuality()` (`:119`, `:127`), each triggers `splitClipToStems(target, name)` (`:130-132`).
- `src/gui/StemSplitController.cpp:181-185` `ensureBackendReady()` returns true at once only when
  `stem.get_state` reports `available`.
- `:187-207` is the absent-but-**fetchable** branch: it asks once (name, size, licence, model
  card, destination) and continues only on Yes.
- `:209-213` is the absent-and-not-fetchable branch:
  `QMessageBox::warning(..., tr("Stem separation is not ready.\n\n%1") ...)` then `return false`.
  This is the sentence the sweep saw.
- `:238` `if (!ensureBackendReady(&fetching)) { return; }` is where the click stops; the
  submenu's route (`:131`) is the only wired caller into it.

### 2. Why that instance had no model and no fetch

- `tests/control_socket_harness.py:242-248`: every instance gets `HOME`, `XDG_CONFIG_HOME` and
  `XDG_DATA_HOME` inside its own temp directory (`:244`), so the model directory is empty, and
  `:248` `env.setdefault("LMMS_STEM_OFFLINE", "1")` turns the first-use fetch off.
- `ux-sweep/gui.py:6`: "Zene is started by the test harness's Instance (temporary HOME/XDG, Dummy
  audio, its own control socket)" - the sweep uses exactly that harness.
- `src/core/ControlStemSupport.cpp:197` publishes `fetch_on_first_use` from `fetchable()`
  (`:393-404`), which requires `StemModelStore::canFetchDefaultModel()`
  (`src/core/StemModelStore.cpp:238-249`); that returns false when the store is offline
  (`:229-233`, anything but `LMMS_STEM_OFFLINE=0`) or when `LMMS_STEM_MODEL` names the operator's
  own file.
- So on a sweep instance `available:false` and `fetch_on_first_use:false` together, and `:209` is
  the only branch that can run. A separation would first have to download 166 MB of weights.

### 3. Live repro of all three gate states, this session

`logs/repro-stem-state.py` starts Zene through the same `control_socket_harness.Instance` and asks
`stem.get_state` (cases A/B), then runs a real job with the committed stub model (case C). Output
in `logs/repro-stem-state.log`, EXIT=0:

| case | env | `available` | `fetch_on_first_use` |
| --- | --- | --- | --- |
| A: the sweep's environment (harness defaults) | fresh `XDG_DATA_HOME`, `LMMS_STEM_OFFLINE=1` | false | **false** -> `:209` refuses, the sweep's sentence |
| B: same, fetching allowed | `LMMS_STEM_OFFLINE=0` | false | **true** -> `:187-207` asks to download |
| C: a model exists | `LMMS_STEM_MODEL=tests/data/stub-4stem-linear.onnx` | **true** | false -> `:185` proceeds |

Case C goes on to start a job exactly as the submenu's Fast item would
(`{"source": ..., "quality": "fast"}`): `job_id 1, quality "fast", overlap 0.25, state "queued"`,
then `completed` with `inference_quality "fast"`, `progress 1`, states seen
`['running', 'completed']` in 0.5 s. The quality choice is carried and run; nothing in the
quality path is blocked. `qualityText()` (`:139-150`) turns that same job object into
"fast quality, 25% overlap", which is what the progress and completion strings are built from.

### 4. The intended contract

- `docs/KNOWN-LIMITATIONS.md:1875-1881`: "**The model is fetched on first use, never bundled.** ...
  `LMMS_STEM_OFFLINE` turns this off, and so does an explicit `LMMS_STEM_MODEL` path.
  `stem.get_state` reports `fetch_on_first_use`. The GUI's \"Split to stems\" action asks first
  ... and then fetches the model through the same job worker."
- `doc/STEM-SPLIT.md:461-467`: models are never bundled; nothing is fetched when
  `LMMS_STEM_MODEL` names a file or when `LMMS_STEM_OFFLINE` is set.
- `src/core/ControlCommandsStems.cpp:356-359`: `stem.job_start` is "Refused, typed, when ...
  the model absent and not fetchable". The GUI gate mirrors the command's own rule, so a click
  and an agent command agree.

### 5. The expected use holds when its own prerequisite (a model) is present

The registered GUI test `tests/src/gui/StemSplitMenuTest.cpp` drives the menu action itself, not a
control command: it builds the submenu with
`StemSplitController::addSplitToStemsMenu` (`:208`), checks the three qualities in command order
(`:214`), all checkable (`:217`), then `high->trigger()` (`:222`) and asserts the job carries the
chosen quality and overlap (`:230-231`, `:253`), the progress label names it (`:235-236`), the
completion text names it and says the source is unchanged (`:255-257`), the source clip is still
on its track with its own audio (`:260-264`) and the next submenu checks the last choice
(`:267-270`). It passed here against the committed stub model (`tests/data/stub-4stem-linear.onnx`),
so the submenu, the checked item, the progress text and the completion text all behave as the
expected use says once a model exists. The only thing that failed in the sweep is the prerequisite.

### 6. Verdict

The behaviour the sweep saw is the documented refusal for an environment without the stem model,
not a defect in the quality control. The finding describes a missing *prerequisite* (a model file
and network access in the sweep's instance), which is patrol metadata, not product code.

## Commands and their EXIT codes

`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1203-session-choose-stem-separation-quality-f-3b4bd1c257a9`,
`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-choose-stem-separation-quality-f-3b4bd1c257a9.r1/logs`.

| what | command | exit |
| --- | --- | --- |
| build `zene` and the menu test | `cd <wt> && cmake --build build --target zene StemSplitMenuTest -j4 > <logs>/build-1.log 2>&1` | 0 (`build-1.log`, EXIT=0) |
| run the menu test from `build/tests` | `cd <wt>/build/tests && ctest -R StemSplitMenuTest --output-on-failure > <logs>/test-1.log 2>&1` | 0 (1/1 passed, 2.74 s) |
| build the other two stem-split tests | `cd <wt> && cmake --build build --target StemSplitBackgroundTest StemSplitPipelineTest -j4 > <logs>/build-2.log 2>&1` | 0 |
| run the whole stem-split family | `cd <wt>/build/tests && ctest -R 'StemSplit' --output-on-failure > <logs>/test-2.log 2>&1` | 0 (3/3 passed, 7.37 s) |
| live repro of the gate states | `cd <wt> && PYTHONDONTWRITEBYTECODE=1 QT_QPA_PLATFORM=offscreen /usr/bin/python3 <logs>/repro-stem-state.py "$PWD" > <logs>/repro-stem-state.log 2>&1` | 0 (cases A, B, C as tabled above) |
| gates (tree, before this report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/feature-check-1.log 2>&1` | 0 (`RESULT: PASS`, 0 changed files) |
| gates (tree with this report applied) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <logs>/feature-check-2.log 2>&1` | 0 (`RESULT: PASS`, 1 changed file) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1203-session-choose-stem-separation-quality-f-3b4bd1c257a9 > <logs>/submit-check-1.log 2>&1` | 0 (`RESULT: PASS - submit`, no FAIL row) |

Step 4b (reverse the product diff, rebuild, show the test fails) does not apply: there is no
product change to reverse. `git diff -- src include plugins` is empty on this branch; the commit
holds this report only. No regression test is claimed for a claim-only closure, and the test that
does cover the expected use is the pre-existing registered `StemSplitMenuTest` run above.

## Proof manifest

`<logs>/proof.json`: three `code-reference` artifacts (`src/gui/StemSplitController.cpp:209` the
refusal, `tests/control_socket_harness.py:248` the sweep instance's offline default,
`docs/KNOWN-LIMITATIONS.md:1875` the contract) and two `log` artifacts
(`repro-stem-state.log`, `test-2.log`), each with its SHA-256 computed from the file.

## Self-check

Answers to the five ASK items of `submit_check.py` for a non-feature unit, then the notes that do
not map to an item. `submit_check.py` itself printed `RESULT: PASS - submit`, EXIT=0, with every
mechanical row PASS (`logs/submit-check-1.log`).

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is
  no product change: the verdict is FALSE-POSITIVE and no file under `src/`, `include/` or
  `plugins/` is touched, so the reverse-and-rebuild step has nothing to reverse and an empty
  product diff is the strongest form of "passes either way". The behaviour the expected use
  describes is covered by the pre-existing registered `StemSplitMenuTest`, which I built and ran
  at this HEAD: `build-1.log` EXIT=0, `test-1.log` EXIT=0, "1/1 Test #726: StemSplitMenuTest ...
  Passed 2.74 sec", and the whole family `test-2.log` EXIT=0, 3/3 passed. No new regression test
  is claimed.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Nothing was added. The
  covering tests use Qt's event-driven waits (`StemSplitMenuTest.cpp:226` `QTRY_VERIFY_WITH_TIMEOUT`
  on the job id, `:243-244` on the dialog closing and the message, job state read from
  `stem.job_status` at `:249-253`) and a scripted `StatusReader` in `StemSplitPipelineTest`; no
  sleep and no clock decides a result. The repro script is evidence, not a test: it polls
  `control.ping` through the harness's bounded `wait_ready` and prints `stem.get_state`.
- **"The fix is at the cause and complete: every caller and sibling checked."** No fix was made,
  so the check is that every route into the gated function takes the same gate, and it does. The
  submenu item is the only wired caller: `src/gui/clips/SampleClipView.cpp:155` adds it to the
  clip's context menu, `StemSplitController.cpp:131` calls `splitClipToStems(target, name)`, and
  the single `ensureBackendReady()` call is at `:238`. The second route,
  `SampleClipView::splitToStems()` (`src/gui/clips/SampleClipView.cpp:166-169`, declared at
  `include/SampleClipView.h:73`), has no caller in the tree and would take the same gate with an
  empty quality (the command's default) anyway. The gate's inputs are published by one place
  (`src/core/ControlStemSupport.cpp:197` from `:393-404`,
  `src/core/StemModelStore.cpp:238-249`), so there is no second readiness path to disagree with
  it. The only other menu-like route in the tree is the same submenu; there is no Track-menu
  "Split to stems" entry.
- **"No collateral damage: old projects and saved data still load as before, and any limit or
  check ... does not hit other callers."** No file under `src/`, `include/`, `plugins/`,
  `tests/` or `data/` changed, so no saved data, project file, command schema, limit or check is
  touched. `feature_check.py` passes all eight rows on the tree with this report applied
  (`feature-check-2.log`, EXIT=0, 1 changed file) and without it (`feature-check-1.log`, EXIT=0).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."** Both: the code that produces the observed sentence
  (`src/gui/StemSplitController.cpp:209-213`, reached from `:238` and the submenu at `:131`)
  together with the state that selects it (`src/core/ControlStemSupport.cpp:197`,
  `src/core/StemModelStore.cpp:229-249`) and the sweep's own instance setup
  (`tests/control_socket_harness.py:244,248`, `ux-sweep/gui.py:6`), reproduced live this session
  (case A in `repro-stem-state.log`); and the intended contract
  (`docs/KNOWN-LIMITATIONS.md:1875-1881`, `doc/STEM-SPLIT.md:461-467`,
  `src/core/ControlCommandsStems.cpp:356-359`).

Other notes:

- No control command, registration list, undo path or audio-thread code is touched, so the
  ControlCommandsSnapshot canary and `tests/fork-sources.txt` / `tests/upstream-modifications.txt`
  are unchanged.
- Not verified here: a real 166 MB HTDemucs download and a separation on the real weights (no
  model file on this box, and the sweep must not pull 165 MB). The in-process backend with the
  committed stub model is what case C and `StemSplitMenuTest` exercised.
- The GUI harness (Xvnc screenshots) was not run: no `src/gui` file changed, so there is no
  changed GUI entry point to capture.

## Other findings

- The sweep's expected-use record for `session|b-split-to-stems-quality-menu`
  (`ux-sweep/session/runs/m0-train-61/results.jsonl`, `tooltip: ""`) does not state the stem-model
  prerequisite, while every instance it starts is offline without a model
  (`tests/control_socket_harness.py:244,248`). The same false positive recurred for
  `cluster-gui-1129-session-separate-a-sample-into-stems-34b5e30a245f`,
  `cluster-gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f` and
  `cluster-gui-1202-session-choose-stem-separation-quality-f-6df5d524a1d5`. That is patrol
  metadata, not product code, so it is not changed here.
- `SampleClipView::splitToStems()` (`src/gui/clips/SampleClipView.cpp:166-169`) is dead code: no
  action, shortcut or signal reaches it. Not fixed here (outside the reported behaviour).
- `StemSplitMenuTest::initTestCase` keeps its pre-existing `QSKIP` for a host whose backend is
  unavailable (`tests/src/gui/StemSplitMenuTest.cpp:175-179`). It is untouched, and on this box the
  backend was available, so the test ran rather than skipped (test-1.log, "Passed").

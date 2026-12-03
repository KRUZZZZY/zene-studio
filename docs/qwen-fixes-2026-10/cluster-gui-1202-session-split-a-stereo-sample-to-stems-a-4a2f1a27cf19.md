FALSE-POSITIVE

# cluster gui-1202-session-split-a-stereo-sample-to-stems-a-4a2f1a27cf19 — "Missing model is refused without the specified download prompt"

**Verdict: FALSE-POSITIVE.** The GUI does show the specified download prompt when a
first-use fetch is possible; the sweep run that produced this finding had fetching
turned off before the GUI was reached, so the not-ready warning it saw is the
documented, intended path. Nothing in `src/` was changed, so there is no fix and no
regression test to write.

## What the finding says, and what the code does

Luna's reading of `ensureBackendReady()` is correct as far as it goes: the consent
question is only asked when `stem.get_state` reports `fetch_on_first_use`. Both
branches exist (`src/gui/StemSplitController.cpp`):

| lines | branch |
| --- | --- |
| `:185` | `available: true` → proceed, no question |
| `:190-207` | `fetch_on_first_use: true` → `QMessageBox::question` at `:200` naming the model, its size in MB, its licence, the model card URL and the destination directory; `:205-206` proceeds only on **Yes** |
| `:209-213` | neither → warning "Stem separation is not ready. …" with the engine's own sentence, then `return false` |
| `:238` | `splitClipToStems()` stops when `ensureBackendReady()` is false |

So the question the finding asks — "check why `fetch_on_first_use` is false in this
run" — is the whole finding, and it has an answer that is not a defect:

- `src/core/ControlStemSupport.cpp:197` publishes `fetch_on_first_use` as
  `fetchable(nullptr)`;
- `src/core/ControlStemSupport.cpp:393-404` `fetchable()` is
  `StemModelStore::canFetchDefaultModel()` (the in-process ONNX Runtime backend was
  compiled into this build: `build/lmmsconfig.h` defines both `LMMS_HAVE_STEM_SPLIT` and
  `LMMS_HAVE_ONNXRUNTIME`, and `build/CMakeCache.txt` has `WANT_STEM_SPLIT:BOOL=ON`
  with `ONNXRuntime_LIBRARY=…/libonnxruntime.so`, so the `#ifdef LMMS_HAVE_ONNXRUNTIME`
  arm at `:396-398` is the one that applies);
- `src/core/StemModelStore.cpp:238-249` `canFetchDefaultModel()` returns **false**
  when the model is already usable, when `LMMS_STEM_MODEL` names the operator's file,
  **or when `isOffline()`** — and `:229-233` `isOffline()` is true for any
  `LMMS_STEM_OFFLINE` value other than `0`.

## Why it was false in that run: the sweep's own launcher turns fetching off

The UX sweep starts Zene through the tree's control-socket harness
(`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/gui.py`,
`start()` → `H.start_instance(...)`, its `extra_env` holds only
`QT_QPA_PLATFORM`, `DISPLAY`, `WAYLAND_DISPLAY` and the two accessibility/geometry
keys — no `LMMS_STEM_*` variable at all). That harness
(`tests/control_socket_harness.py`):

- `:244` points `XDG_DATA_HOME` into the instance's private temp directory, so
  `<XDG_DATA_HOME>/zene/models/stems/htdemucs-fp16.onnx` cannot exist;
- `:248` `env.setdefault("LMMS_STEM_OFFLINE", "1")`.

Model absent + offline ⇒ `canFetchDefaultModel()` false ⇒ `fetch_on_first_use` false
⇒ `StemSplitController.cpp:209-213` warning. That is the state the sweep recorded,
and it is the contract, not a bug: `docs/KNOWN-LIMITATIONS.md:1878` "`LMMS_STEM_OFFLINE`
turns this off, and so does an explicit `LMMS_STEM_MODEL` path", `:1879-1881` "The
GUI's 'Split to stems' action asks first (name, size, licence, model card,
destination)", `:1913-1914` "the proof runs with `LMMS_STEM_OFFLINE` set, so CI never
fetches 166 MB"; `doc/STEM-SPLIT.md:461-467` "Nothing is fetched when `LMMS_STEM_MODEL`
names a file … or when `LMMS_STEM_OFFLINE` is set". The spec sentence the finding
quotes (`docs/specs/SPEC-stem-split.md:63`, "model missing → download prompt") is the
graceful-degradation goal; it cannot mean a download prompt where the operator
disabled downloading.

## Live two-state repro, run in this session

`logs/repro-fetch-consent.py` starts `build/zene` twice through the same harness the
sweep uses (empty model store both times) and asks `stem.get_state` over the control
socket. Nothing is downloaded; only state is queried.

| state | env | observed `stem.get_state` |
| --- | --- | --- |
| A — the sweep's launcher | harness default (`LMMS_STEM_OFFLINE=1`) | `available: false`, `model_present: false`, **`fetch_on_first_use: false`**, `download_allowed: false`, error `Model file not found: /tmp/zctl-run-…/data/zene/models/stems/htdemucs-fp16.onnx (the in-process ONNX Runtime backend was compiled in; …)` |
| B — fetching allowed | same empty store, `LMMS_STEM_OFFLINE=0` | `available: false`, `model_present: false`, **`fetch_on_first_use: true`**, `download_allowed: true`, same model-not-found error |

State A's error sentence is the same one the sweep saw ("stem separation was not
ready because htdemucs-fp16.onnx was not found"), which is the `:211-212` text. State B
is the branch Luna wanted: `fetch_on_first_use: true` at `:190` ⇒ the `:200`
`QMessageBox::question`. The two states differ by one environment variable, and the GUI
code between them is unchanged.

What I did **not** do: drive the consent dialog itself through the VNC click path. The
evidence that B takes the question branch is the code at `:190-207` together with the
observed `fetch_on_first_use: true`; I did not screenshot the dialog.

The same observation was already closed FALSE-POSITIVE for the sibling cluster
`gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f`
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f.md:1`),
whose report records the same `fetch_on_first_use: true` / `false` pair for the same
two states (I did not re-read that lane's repro logs).

## Commands run, with exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-split-a-stereo-sample-to-stems-a-4a2f1a27cf19.r1/logs/`.

1. Two-state repro (state A and state B above):
   `python3 <logs>/repro-fetch-consent.py > <logs>/repro-1.log 2>&1` — **EXIT=0**;
   the log ends `VERDICT sweep_state_fetch_on_first_use=False fetch_allowed_fetch_on_first_use=True`
   and `REPRO OK`.
2. Gates, before the report existed:
   `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1.log 2>&1`
   — **EXIT=0**, `RESULT: PASS` (8 gates; `complexity` and `file-length` "no new item in your files").
3. Gates with the report written but not yet committed, then again with the report
   registered in `tests/fork-sources.txt` (the convention the neighbouring
   `docs/qwen-fixes-2026-10/cluster-gui-1129-*.md` records follow, listed at
   `tests/fork-sources.txt:4297-4302`):
   - `bash tests/fork-sources-gate.sh > <logs>/fork-sources-gate-1.log 2>&1` — **EXIT=0**,
     `PASS: every tracked source in scope is registered (2932 fork-NEW, 1220 inherited, 49 tooling)`,
     `0 stale entry(ies)`;
   - `python3 …/feature_check.py <worktree> > <logs>/gates-3-registered.log 2>&1` — **EXIT=0**,
     `RESULT: PASS`.

4. Committed on `bugs/qwen-1202-session-split-a-stereo-sample-to-stems-a-4a2f1a27cf19` as
   `8f411f44c7` (report + one `tests/fork-sources.txt` line; no product file), then
   `python3 …/feature_check.py <worktree> > <logs>/gates-4-committed.log 2>&1` —
   **EXIT=0**, `RESULT: PASS` (8 gates).
5. Completion check:
   `python3 …/qwen/submit_check.py <worktree> gui-1202-session-split-a-stereo-sample-to-stems-a-4a2f1a27cf19 > <logs>/submit-1.log 2>&1`
   — **EXIT=0**, `RESULT: PASS - submit`, no FAIL; the five ASK items are answered in
   the Self-check below.
6. No build and no ctest were run: no product file changed, so there was nothing to
   rebuild and no test whose result this verdict depends on. The binary used by the
   repro is the pre-existing `build/zene` (built from `30e6778447`).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it
  (exit codes).** Not applicable: the verdict is FALSE-POSITIVE, so there is no
  product change to revert and no regression test — a test that fails before and
  passes after a change I did not make would be a fabricated result. The claim rests
  on the code references above and on the two-state repro (`repro-1.log`, EXIT=0),
  which is the observation that separates the sweep's state from the prompt state.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The repro has
  no timing assertion: it starts one instance per state through the harness, waits for
  `control.ping.engine_ready` (a state poll, not a sleep-tuned race), and asserts two
  exact booleans from `stem.get_state`. The booleans are decided by `isOffline()`
  (`src/core/StemModelStore.cpp:229-233`) reading one environment variable.
- **The fix is at the cause and complete: every caller and sibling of what you changed
  was checked.** I changed nothing. I did check that the GUI's gate and the command's
  gate agree: `StemSplitController.cpp:190` reads the same `fetch_on_first_use` that
  `src/core/ControlStemSupport.cpp:197` publishes from `fetchable()`, and
  `stem.job_start` accepts a job under exactly that predicate
  (`src/core/ControlStemSupport.cpp:209-215`: refuse only when
  `!available && !fetchable`), so consent at `:200` leads to a job that will fetch the
  model on its worker (`doc/STEM-SPLIT.md:461-465`). The sibling path
  (`stem.model_download`) is refused under the same offline rule by design
  (`doc/STEM-SPLIT.md:466-467`).
- **No collateral damage.** The commit holds exactly two files: this report and one
  registration line in `tests/fork-sources.txt` (`8f411f44c7`). No file under `src/`,
  `include/`, `plugins/` or `tests/CMakeLists.txt` changed, so no project, save format,
  test, limit or check moved, and `git status` is clean.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** Both:
  `src/gui/StemSplitController.cpp:190-207` (the prompt) and `:209-213` (the refusal),
  fed by `src/core/StemModelStore.cpp:229-233` + `:238-249` via
  `src/core/ControlStemSupport.cpp:197` + `:393-404`; the contract is
  `docs/KNOWN-LIMITATIONS.md:1878-1881,1913-1914` and `doc/STEM-SPLIT.md:461-467`. The
  sweep's state is set by `tests/control_socket_harness.py:244,248`.
- **Realtime / undo / commands.** Nothing added: no audio-thread code, no undo step,
  no control command, so the `ControlCommandsSnapshot` canary cannot move.

## Other findings

- The sweep cannot exercise stem separation end to end: its launcher forces
  `LMMS_STEM_OFFLINE=1` and an empty model store, so the model-dependent uses
  (`b-split-to-stems-tracks`, `b-split-to-stems-quality-menu`,
  `b-stem-split-background-task`) can only ever record the refusal. The triage log
  `runs/m0-train-60/triage-3.md` already closed the quality-menu twin as not real for
  this reason. Making those uses meaningful needs a sweep instance started with
  `LMMS_STEM_OFFLINE=0` and a model present (or a decision to mark them
  needs-context up front); that is a sweep-harness change, outside this cluster.
- The `:209-213` warning repeats the engine's sentence, which names the model file and
  how to supply it, but does not say that offline mode is why no download is offered.
  A user who set `LMMS_STEM_OFFLINE` deliberately is not misled; a user who inherited
  it would be. I did not change it: this finding is not about that text, and changing
  it would alter behaviour outside the report.

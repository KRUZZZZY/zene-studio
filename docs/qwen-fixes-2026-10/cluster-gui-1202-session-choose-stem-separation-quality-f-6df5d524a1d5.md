FALSE-POSITIVE

# Cluster gui-1202-session-choose-stem-separation-quality-f-6df5d524a1d5

Finding (Luna patrol, sweep 050/m0-train-59): "Stem separation could not start because the model
was unavailable", `src/gui/StemSplitController.cpp:209`. The sweep right-clicked a stereo sample
clip, opened **Split to stems**, chose **Fast**, and got "Stem separation is not ready" instead of
a progress label and a completion message.

## Decision

Not a product defect. The message is the readiness gate for a machine that has **no stem model and
no way to fetch one**, and that is exactly the state the sweep's own driver puts every instance in.
A separation cannot run without the model weights; the gate names the missing file and stops before
any job, which is the documented contract. With a model present, the same menu item produces the
progress label, the completion message, the checked item and the untouched source clip the expected
use asks for - proven by a registered test in this session.

## Evidence

1. The code the finding points at - two readiness branches, and the sweep hit the second:
   - `src/gui/StemSplitController.cpp:181-185` `ensureBackendReady()` returns true at once only when
     `stem.get_state` reports `available`.
   - `src/gui/StemSplitController.cpp:190-207` is the branch when the model is absent **but
     fetchable**: it asks the user (name, size, licence, model card, destination) and continues
     only on Yes.
   - `src/gui/StemSplitController.cpp:209-214` is the branch when it is neither available nor
     fetchable: `QMessageBox::warning("Stem separation is not ready.\n\n<engine's reason>")` then
     `return false`. `src/gui/StemSplitController.cpp:238` (`if (!ensureBackendReady(&fetching))
     { return; }`) is where the click stops. This is the sentence the sweep saw.
2. Why it was not fetchable in that run:
   - `src/core/ControlStemSupport.cpp:197` fills `fetch_on_first_use` from `fetchable()`;
     `:393-398` require `StemModelStore::canFetchDefaultModel()` (with `LMMS_HAVE_ONNXRUNTIME`
     compiled in, as this build has: `build/lmmsconfig.h` defines it, backend
     `onnxruntime-cpp 1.28.0`).
   - `src/core/StemModelStore.cpp:238-248` answers false when the model is present, when
     `LMMS_STEM_OFFLINE` is set (`:227-232`, anything but "0"), or when `LMMS_STEM_MODEL` names the
     operator's own file. Models are never bundled (`include/StemSeparation/StemModelStore.h:71-72`).
   - The sweep driver cannot have had a model: `ux-sweep/gui.py:6` - "Zene is started by the test
     harness's Instance (temporary HOME/XDG, Dummy audio, its own control socket)" - and
     `tests/control_socket_harness.py:244` points `XDG_DATA_HOME` into a fresh temp dir (so the
     model directory is empty) and `:248` does `env.setdefault("LMMS_STEM_OFFLINE", "1")` (so no
     first-use fetch). Every sweep instance is offline with no model, by the harness's design.
3. Reproduced live, this session (`logs/repro-stem-state.log`, EXIT=0), same `build/zene` binary,
   two instances from that harness:

   | case | `available` | `fetch_on_first_use` |
   | --- | --- | --- |
   | A: harness defaults (fresh data dir, `LMMS_STEM_OFFLINE=1`) | false | **false** |
   | B: same, `LMMS_STEM_OFFLINE=0` | false | **true** |

   Case A is the sweep's state: the GUI takes `:209` and refuses with the model path it printed
   (`Model file not found: /tmp/zctl-run-.../data/zene/models/stems/htdemucs-fp16.onnx`). Case B is
   a stock profile: the GUI takes `:190-207`, asks to download, and the job fetches the model on its
   worker. Neither can separate until the weights exist - the model is the prerequisite.
4. The intended contract, in the tree:
   - `docs/KNOWN-LIMITATIONS.md:1875-1881`: "**The model is fetched on first use, never bundled.** ...
     `LMMS_STEM_OFFLINE` turns this off, and so does an explicit `LMMS_STEM_MODEL` path.
     `stem.get_state` reports `fetch_on_first_use`. The GUI's \"Split to stems\" action asks first
     (name, size, licence, model card, destination) and then fetches the model through the same job
     worker."
   - `doc/STEM-SPLIT.md:450-467`: "Models are never bundled"; "**Fetched on first use:** ... Nothing
     is fetched when `LMMS_STEM_MODEL` names a file ... or when `LMMS_STEM_OFFLINE` is set".
5. The expected use already holds when the documented prerequisite (a model) is present. The
   registered test `StemSplitMenuTest` drives the menu item itself, not a control command:
   `tests/src/gui/StemSplitMenuTest.cpp:208` builds the submenu through
   `StemSplitController::addSplitToStemsMenu`, `:222` does `high->trigger()` on the action, and then
   asserts the submenu advertises every quality (`:214-217`), the job carries the chosen quality
   (`:230-231`), the progress label names it (`:235-236`), the completion message names it and says
   the source is unchanged (`:255-257`), the source clip is still on its track with its own audio
   (`:260-264`), and the checked item follows the last choice (`:270`). It uses the committed stub
   model (`tests/data/stub-4stem-linear.onnx`), i.e. a model exists.

## Commands and exits (all output in the log folder)

| what | command | exit |
| --- | --- | --- |
| live repro of both readiness branches | `PYTHONDONTWRITEBYTECODE=1 QT_QPA_PLATFORM=offscreen /usr/bin/python3 <logs>/repro-stem-state.py "$PWD" > <logs>/repro-stem-state.log 2>&1` | 0 |
| build the registered menu test | `cmake --build build --target StemSplitMenuTest -j4 > <logs>/build-1.log 2>&1` | 0 |
| run it (from `build/tests`) | `ctest -R 'StemSplitMenuTest' --output-on-failure > <logs>/test-1.log 2>&1` | 0 (1/1 passed, 2.02 s) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/feature-check-1.log 2>&1` | 0 (`RESULT: PASS`) |

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-choose-stem-separation-quality-f-6df5d524a1d5.r1/logs`.

No product file changed: there is nothing to fix. `git status` after the commit holds this report
only.

## Round 2: manifest hash corrected, verdict re-verified after the train merge

Round 1 was sent back for one point only: the proof manifest named `docs/KNOWN-LIMITATIONS.md` with
the SHA-256 `61c15a3d0a11075677b420147cd5e8cf48313195bfe9a3e1382b0b78acb134ab`, while the file's real
digest is `61c15a3d0a11075677b420147cd5e8fc48313195bfe9a3e1382b0b78acb134ab` - one `c` was lost when
the value was copied by hand. The manifest is now **generated**: a script hashes every artifact's
`path` with `sha256sum` and writes the JSON, so a hand-copied digest cannot recur, and every
artifact's `path`, `file`, `line` and `sha256` is computed from the tree at the commit the manifest
names.

The branch also took the train merge `342d435917` (`Merge branch '050/m0-train-60'`) after round 1,
which touched 153 files, so all the evidence was re-run at that HEAD in this round's log folder:

| what | command | exit |
| --- | --- | --- |
| rebuild after the merge | `cmake --build build --target zene StemSplitMenuTest -j4 > <logs2>/build-1.log 2>&1` | 0 |
| run the registered menu test (from `build/tests`) | `ctest -R 'StemSplitMenuTest' --output-on-failure > <logs2>/test-1.log 2>&1` | 0 (1/1 passed, 2.00 s) |
| live repro of both readiness branches | `PYTHONDONTWRITEBYTECODE=1 QT_QPA_PLATFORM=offscreen /usr/bin/python3 <logs2>/repro-stem-state.py "$PWD" > <logs2>/repro-stem-state.log 2>&1` | 0 (case A `available:false`, `fetch_on_first_use:false`; case B `fetch_on_first_use:true`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs2>/feature-check-1.log 2>&1` | 0 (`RESULT: PASS`, base `4a2f1a27c`) |

`<logs2>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-choose-stem-separation-quality-f-6df5d524a1d5.r2/logs`.

None of the five cited files changed in that merge (`git diff --stat aedd5ad2f9..HEAD -- <the five>` is
empty), and each cited line was re-read at HEAD in this round:
`StemSplitController.cpp:209` `QMessageBox::warning(m_parent, tr("Split to stems"),`, `:213`
`return false;`, `:238` `if (!ensureBackendReady(&fetching)) { return; }`;
`ControlStemSupport.cpp:197` `out.insert(QStringLiteral("fetch_on_first_use"), fetchable(nullptr));`;
`StemModelStore.cpp:238` `bool StemModelStore::canFetchDefaultModel()`;
`control_socket_harness.py:244` `env["XDG_DATA_HOME"] = os.path.join(self.tmp, "data")`, `:248`
`env.setdefault("LMMS_STEM_OFFLINE", "1")`; `KNOWN-LIMITATIONS.md:1875` `- **The model is fetched on
first use, never bundled.**`; `StemSplitMenuTest.cpp:222` `high->trigger();`. The verdict is
unchanged.

## Self-check

Answers to the five ASK items of `submit_check.py` (`logs/submit-check-1.log`, EXIT=0), then the
notes that do not map to an item.

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is no
  product change to revert: the verdict is FALSE-POSITIVE and no product file is touched (`git show
  --stat HEAD` = this report only). The behaviour the expected use describes is covered by the
  pre-existing registered `StemSplitMenuTest`, which I built and ran here without a revert:
  `build-1.log` EXIT=0, `test-1.log` EXIT=0, "1/1 Test #719: StemSplitMenuTest ... Passed 2.02 sec".
  An empty product diff is the strongest form of "passes either way", so no new regression test is
  claimed.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Nothing was added. The
  tests that cover this menu path already use Qt's event-driven waits: `StemSplitMenuTest.cpp:226`
  `QTRY_VERIFY_WITH_TIMEOUT` on the job id, `:243` `QTRY_VERIFY_WITH_TIMEOUT` on the dialog closing,
  and its job status comes from `stem.job_status` (`:249-253`), not from a clock. The repro script I
  used for evidence is not a test: it polls `control.ping` through the harness's bounded
  `wait_ready` and prints `stem.get_state`.
- **"The fix is at the cause and complete: every caller and sibling checked."** No fix was made, so
  the check is that every live route into the gated function goes through the same gate, and it
  does: the only wired caller is the submenu item, `splitClipToStems(target, name)`
  (`StemSplitController.cpp:131`), which reaches the one `ensureBackendReady()` call at
  `StemSplitController.cpp:238`. The second `splitClipToStems` call,
  `SampleClipView::splitToStems()` (`src/gui/clips/SampleClipView.cpp:160-163`), has no caller in
  the tree (`include/SampleClipView.h:73` declares it; nothing connects it) and would take the same
  gate anyway. The gate's inputs are the single source of truth for readiness
  (`ControlStemSupport.cpp:197`, `StemModelStore.cpp:238-248`), so there is no second readiness path
  to disagree with it.
- **"No collateral damage."** No file under `src/`, `include/` or `tests/` changed, so no saved data,
  project file, command schema or limit is touched. `feature-check` on the tree with the report
  applied (`logs/feature-check-2.log`, EXIT=0) passes all eight rows, including `file-length` and
  `complexity` ("no new item in your files").
- **"ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
  FALSE-POSITIVE with both: the code that produces the observed sentence
  (`src/gui/StemSplitController.cpp:209-214`, reached from `:238`) together with the state that
  selects it (`src/core/ControlStemSupport.cpp:197` → `:393-398`,
  `src/core/StemModelStore.cpp:238-248`), and the intended contract
  (`docs/KNOWN-LIMITATIONS.md:1875-1881`, `doc/STEM-SPLIT.md:450-467`). The sweep's own environment
  is the reason that state was selected (`ux-sweep/gui.py:6`,
  `tests/control_socket_harness.py:244,248`), reproduced live in `logs/repro-stem-state.log`.

Other notes:

- No control command, no audio-thread code, no undo path, no header and no registration list is
  touched, so the ControlCommandsSnapshot canary and `tests/fork-sources.txt` /
  `tests/upstream-modifications.txt` are unchanged.
- Not verified here: a real 166 MB model download and a completed HTDemucs separation on the real
  model (no model file on this box and the sweep must not pull 165 MB). The in-process backend with
  the committed stub model is what `StemSplitMenuTest` exercised.
- Proof manifest (`<logs2>/proof.json`): every artifact's `sha256` is computed by the generator from
  the file at the commit the manifest names, never typed by hand. The round-1 mismatch is corrected:
  `docs/KNOWN-LIMITATIONS.md` is `61c15a3d0a11075677b420147cd5e8fc48313195bfe9a3e1382b0b78acb134ab`
  (the round-1 manifest said `...cd5e8cf4831...`).

## Other findings

- `SampleClipView::splitToStems()` (`src/gui/clips/SampleClipView.cpp:160-163`, declared at
  `include/SampleClipView.h:73`) has no caller: no action, shortcut or signal reaches it, so the
  clip's context submenu is the only live route to a stem split. Not fixed here (outside the
  reported behaviour; the finding is about the submenu path).
- Two earlier clusters already reached the same conclusion for the same sweep behaviour, with the
  same code: `docs/qwen-fixes-2026-10/cluster-gui-1129-session-separate-a-sample-into-stems-34b5e30a245f.md`
  and `docs/qwen-fixes-2026-10/cluster-gui-1129-session-split-a-stereo-sample-to-stems-a-34b5e30a245f.md`.
  The sweep's expected-use text for stem separation does not state the model prerequisite, so the
  same false positive will recur every sweep run until the expected-use record names it (or the
  sweep supplies the stub model). That is patrol metadata, not product code, so it is not changed
  here.

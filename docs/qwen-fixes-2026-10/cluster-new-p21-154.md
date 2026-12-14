FALSE-POSITIVE

new-p21-154: `ExportProjectDialog::onSavePresetClicked`'s existence check (src/gui/modals/ExportProjectDialog.cpp:469-472)

The finding describes the check as proof of a bug **only if** "the command ignores the filter and returns all presets". It does not: `export.preset_list` with a non-empty `name` reads exactly that one document, and a name the store does not hold is a typed `not_found` (an error reply that carries no `presets` array). `listed.ok && !presets.isEmpty()` is therefore true exactly when the typed name is stored, and a brand-new name never reaches the overwrite question.

## Evidence (this branch, HEAD 34b5e30a2)

- The dialog asks about the **typed** name. [src/gui/modals/ExportProjectDialog.cpp:464-472](src/gui/modals/ExportProjectDialog.cpp:464): the name is prompted, trimmed, refused when empty, then sent as `{"name": name}`; `exists` is set only when the reply is ok **and** its `presets` array is non-empty.
- The command branches on that name. [src/core/ControlCommandsExportPresets.cpp:185-206](src/core/ControlCommandsExportPresets.cpp:185): `const QString name = args.value("name").toString();` then `if (name.isEmpty()) { ...every document... } else { storedPreset(name, &preset, &error) ... presets.append(one) }`.
- A name the store does not hold is `not_found`, not "the whole store". [src/core/ControlCommandsExportPresets.cpp:78-89](src/core/ControlCommandsExportPresets.cpp:78): `if (!QFileInfo::exists(path)) { *error = ControlResult::failure(ControlErrorKind::NotFound, ...); return false; }`, and the list handler returns that error unchanged at [src/core/ControlCommandsExportPresets.cpp:204](src/core/ControlCommandsExportPresets.cpp:204).
- The published contract says the same: the command's own description at [src/core/ControlCommandsExportPresets.cpp:167-174](src/core/ControlCommandsExportPresets.cpp:167) — "passing \"name\" returns one of them in full".
- Runtime, real binary over the control socket (`probe-1-preset-list-name.log`): empty store -> `list` ok, count 0; `export.preset_add alpha`, `export.preset_add beta`; `list` (no name) -> ok, count 2, names `[alpha, beta]`; `list(name=alpha)` -> ok, count 1, `presets: [alpha]`; **`list(name=gamma)`, not stored -> `ok=false`, `error.kind="not_found"`, "no render preset 'gamma' in the store (... holds 2)", no `presets` key**. Probe EXIT=0.
- Behaviour through the real widget (`test-2-functions.log`): `ExportProjectDialogPresetTest::aSurroundChannelModeRoundTripsWithThePreset` clicks `exportSavePresetButton` with the new name `Dialog surround preset` while `Dialog 48k stereo` is already in the store, and passes. A `QMessageBox::question` would run a nested event loop and the click would never return; the whole binary reports `Totals: 5 passed, 0 failed, 0 skipped, 1187ms`, EXIT=0.
- History: the dialog has passed the name since the preset picker first landed (at `96cf14c2f1`, src/gui/modals/ExportProjectDialog.cpp:445-448 in that revision), and `export.preset_list` has branched on the name since the feature landed (at `68e4eaab87`, src/core/ControlCommandsExportPresets.cpp:186 and :202 in that revision; `git log -S 'name.isEmpty()'` lists only that commit). The check has been name-specific from the start, so this is not a later repair either.

No product code was changed, so a RED/GREEN pair cannot exist: there is no defect to reproduce. Step 4b (revert the product change, re-run) does not apply.

## Commands and results

All commands ran from the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-154`; logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-154.r1/logs`.

| Step | Command | Result |
| --- | --- | --- |
| First baseline attempt | `cd build/tests && ctest -R ExportProjectDialogPresetTest --output-on-failure` | EXIT=8: the test target had never been built here (`Unable to find executable ... ExportProjectDialogPresetTest`, `Not Run`). The log was then reused for the real run below. |
| Build the test target | `cmake --build build --target ExportProjectDialogPresetTest -j4 > .../logs/build-1-test-target.log 2>&1; echo EXIT=$?` | EXIT=0; the log ends `[100%] Built target ExportProjectDialogPresetTest` |
| Baseline run of the test (ctest) | `cd build/tests && ctest -R ExportProjectDialogPresetTest --output-on-failure > .../logs/test-1-baseline.log 2>&1; echo EXIT=$?` | EXIT=0; `1/1 Test #612: ExportProjectDialogPresetTest .... Passed 1.63 sec`, `100% tests passed` |
| The same binary, per test function | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ExportProjectDialogPresetTest -v1 > .../logs/test-2-functions.log 2>&1; echo EXIT=$?` | EXIT=0; `Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 1187ms`; `aSurroundChannelModeRoundTripsWithThePreset()` stated PASS |
| Socket probe of the command's filter (throwaway script in `$TMPDIR`, not committed) | `QT_QPA_PLATFORM=offscreen python3 $TMPDIR/probe-preset-list-name.py > .../logs/probe-1-preset-list-name.log 2>&1; echo EXIT=$?` | EXIT=0; `PROBE RESULT: PASS`; the six replies quoted above |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1-feature-check.log 2>&1; echo EXIT=$?` | EXIT=0; every row PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`: "no new item in your files") |
| Gates, after this report was committed | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-2-feature-check-after-commit.log 2>&1; echo EXIT=$?` | EXIT=0; `base 34b5e30a2, 1 changed files` (this report); every row PASS (`complexity` and `file-length`: "no new item in your files"); `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-154 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | EXIT=0; `RESULT: PASS - submit` (5 PASS rows, no FAIL) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not applicable: there is no product change. The verdict is FALSE-POSITIVE, the only committed file is this report, and the existing test family was run as shipped (`test-1-baseline.log` EXIT=0, `test-2-functions.log` EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No test was added or changed. The existing `ExportProjectDialogPresetTest` replaces the modal name prompt through the `setExportPresetNamePrompt` seam ([include/ExportProjectDialog.h:52](include/ExportProjectDialog.h:52)) instead of a dialog or a sleep, and its render is driven by the dialog's own `QDialog::finished` signal, not by a timeout. The socket probe is a throwaway script, not part of the suite; its waits are the harness's bounded readiness poll.
- **The fix is at the cause and complete: every caller and sibling was checked.** No fix was made. The two callers of `export.preset_list` were read: the dialog's existence check ([src/gui/modals/ExportProjectDialog.cpp:470](src/gui/modals/ExportProjectDialog.cpp:470)) and `RenderPresetMenu::savePreset` ([src/gui/RenderPresetMenu.cpp:116-118](src/gui/RenderPresetMenu.cpp:116)), which tests `.ok` on the same named call; under the same contract that is the same predicate, so the two siblings agree. `ExportProjectDialog::rebuildPresetList` ([src/gui/modals/ExportProjectDialog.cpp:391](src/gui/modals/ExportProjectDialog.cpp:391)) and `RenderPresetMenu::rebuild` ([src/gui/RenderPresetMenu.cpp:192](src/gui/RenderPresetMenu.cpp:192)) call the command without a name because they need the whole store, as documented.
- **No collateral damage.** Nothing in product code, tests or data changed; the working tree at the end holds only this report.
- **Verdict evidence (file:line and contract).** `src/gui/modals/ExportProjectDialog.cpp:464-472` (the name is the one asked about), `src/core/ControlCommandsExportPresets.cpp:167-174` (the contract), `:185-206` (the filter), `:78-89` and `:204` (a missing name is `not_found`); plus the runtime probe and the passing dialog test above.

Completion check (`submit-1.log`, EXIT=0), unedited:

```
PRE-SUBMIT CHECK for new-p21-154
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-154.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Gate table after the commit (`gate-2-feature-check-after-commit.log`, EXIT=0), unedited: `base 34b5e30a2, 1 changed files` — `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures` each `exit 0`; `complexity` and `file-length` "no new item in your files"; `RESULT: PASS`.

The five ASK items above are answered in the same order as `submit_check.py` lists them.

## Other findings

- `src/gui/RenderPresetMenu.cpp:116-117` uses `invoke("export.preset_list", {name}).ok` as its existence test. It is correct under today's contract (a missing name is an error), but it is less explicit than the dialog's `ok && !presets.isEmpty()`, and the two spellings would drift if the command ever returned ok with an empty list. Not changed: not the reported behaviour and not a defect today.
- If a stored document for the typed name cannot be parsed, `export.preset_list` returns that parse error, so the dialog computes `exists = false` and `export.preset_add` then refuses with "already exists" and a warning instead of offering the overwrite question. Sane (nothing is overwritten, nothing is lost) and outside this finding, but it is an asymmetry between the two refusals.

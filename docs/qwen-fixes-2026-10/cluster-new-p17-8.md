FIXED

# Cluster new-p17-8: applying the already-active export preset adds a no-op undo step

`export.preset_apply` resolved the selection and then recorded a journal step and a
`__transaction` payload on EVERY successful call, including the call that put the render path on the
preset it was already on. The second apply therefore pushed a step whose undo restored the selection
that was already in force: one `control.undo` spent itself doing nothing, and the caller's real apply
(the one a render was made under) needed a second undo. The handler now decides first whether the
selection actually changes and records a step - and describes an inverse - only when it does
(`src/core/ControlCommandsExportPresets.cpp:400`, `:407-420`, `:427-440`).

## Verdict evidence (REAL)

- `git show HEAD:src/core/ControlCommandsExportPresets.cpp:358-391` - before this fix the handler
  ended at `:383 addUndoStep(` with no test of whether the selection had moved, and `:399-411`
  inserted `__transaction` unconditionally. The finding's historical line 369 is the `else` of that
  handler in this tree; the defect is the step at `:383`.
- `src/core/ControlExportPresetSupport.cpp:386-419` - the holder: `setActive()`/`clear()` write two
  statics, `effective()` answers the defaults when nothing is applied. Re-applying the same preset
  writes the same two values back, so nothing observable moved.
- `src/core/ControlRegistry.cpp:322-337 changedNothing()` - the registry's own rule: a true-inverse
  command that leaves no journal step AND describes no `__transaction` "changed nothing" and records
  no transaction (`:407 recordsItsOwnStep`). A handler that pushes a step anyway defeats that rule,
  which is exactly what happened here.
- The store already follows this rule for its sibling command: `chain.rename` onto the current name
  returns success with no step and no transaction (`src/core/ControlCommandsChainEdit.cpp:236-246`),
  pinned by `tests/src/core/ControlChainPresetTest.cpp:729-767`.
- Measured, in this session: `logs/test-7-reverted-red.log` -
  `re-applying the preset already in force takes NO undo step (undo depth 11 -> 12)`, and with that
  extra step on top, `after the undo the render is back to the default settings` fails with
  `rate=96000` (the undo took back the repeat apply, not the apply the render was made under).

## What changed

- `src/core/ControlCommandsExportPresets.cpp:109-124` - `sameSelection()`: the selection in force is
  the requested one only when the store KEY matches AND every field an apply moves matches -
  sample rate, bit depth, stereo mode, and the `format`/`channels` the export dialog puts back.
- `src/core/ControlCommandsExportPresets.cpp:393-420` - the step is recorded only when
  `sameSelection()` says the selection moved; `:427-440` - the `__transaction` travels with that same
  step, so a no-op apply returns the honest answer (the settings in force, the previous selection)
  and claims no inverse it did not record.
- Not changed, deliberately: the command id, its schemas and its description (the
  `ControlCommandsSnapshot` canary), the reversibility row (`true_inverse` is the command's class,
  not a per-call claim), and the undo closures' payload (still carried by value, so a preset removed
  between the apply and the undo still comes back).

## Regression test

`tests/control-render-presets.py` - the file the product file's own header names as the proof
(registered ctest `ControlRenderPresets`, `tests/CMakeLists.txt`). No new target: the existing driver
already applies a preset, renders under it and undoes it, so the repeat apply slots into that flow.

| Check | Path it covers | Exit without the fix | Exit with it |
| --- | --- | ---: | ---: |
| `check_reapplying_the_active_preset` (`:356-383`): "re-applying the preset already in force takes NO undo step" | the reported bug: same preset, same settings, twice | 8 (`test-7-reverted-red.log`) | 0 (`test-8-reapplied-green.log`) |
| same function: "applying a preset the store does not hold is a typed not_found" / "the refused apply left the undo stack and the selection alone" | failure path: a refusal still records nothing | 0 | 0 |
| `check_the_no_op_rule_covers_the_whole_selection` (`:476-517`): "applying that twin again takes no step", "clearing when nothing is applied takes no step" | the same bug through the handler's OTHER path (no name = the defaults) and with a preset whose document carries a channel mode | 8 | 0 |
| same function: "applying a preset from the defaults is a real undo step", "a preset with the same three settings but another channel mode IS a step", "going back to the render path's own defaults is a real undo step" | positive controls: a fix that skipped too much fails these | 0 | 0 |
| `check_apply`'s existing "after the undo the render is back to the default settings" / "the undo left no preset applied" | the consequence a caller sees: one honest undo | 8 | 0 |

Determinism: no sleeps, timers or wall-clock assertions. The test reads `control.undo_depth` (the
engine's own step count) immediately before and after each apply, and the same socket call returns
before the next one starts. `export.preset_apply` is not a coalescing command (its row declares no
coalesce target, `src/core/ControlUndoCoalescing.cpp:99-116`), so two applies can never merge into
one step and the depth arithmetic holds at any speed.

## Commands run (all logs in `~/.config/kads/zene/state/runs/new-p17-8.r1/logs/`)

```
git diff -- src/core/ControlCommandsExportPresets.cpp > logs/fix.patch                             EXIT=0
git apply --check -R logs/fix.patch                                                               EXIT=0
cmake --build build --target zene -j4 > logs/build-1.log 2>&1                                     EXIT=0
ctest -R ControlRenderPresets --output-on-failure > logs/test-3-red.log 2>&1                      EXIT=8   (before the fix)
ctest -R ControlRenderPresets -V > logs/test-5-green-verbose.log 2>&1                             EXIT=0   (after the fix)
ctest -R 'ControlChainPresets|ControlCommandsSnapshot|ControlReversibilityTranscript' > logs/test-6-family.log   EXIT=8
git apply -R logs/fix.patch                                                                       EXIT=0
cmake --build build --target zene -j4 > logs/build-2-reverted.log 2>&1                            EXIT=0
ctest -R 'ControlRenderPresets|ControlChainPresets|ControlReversibilityTranscript' --output-on-failure > logs/test-7-reverted-red.log   EXIT=8
git apply logs/fix.patch                                                                          EXIT=0
cmake --build build --target zene -j4 > logs/build-3-reapplied.log 2>&1                           EXIT=0
ctest -R ControlRenderPresets -V > logs/test-8-reapplied-green.log 2>&1                           EXIT=0
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1      EXIT=0   (2 changed files)
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-2.log 2>&1      EXIT=0   (3 changed files, this report included)
```

`logs/test-7-reverted-red.log` reverted `src/core/ControlCommandsExportPresets.cpp` only; the test
file stayed. Its six failing checks are the same six the pre-fix run reported in
`logs/test-3-red.log`, which is the mechanical RED proof.

Family: `ControlCommandsSnapshot` PASSED with the fix (`logs/test-6-family.log`), so no command id,
schema or description moved. `ControlChainPresets` and `ControlReversibilityTranscript` fail in this
worktree for a capability this build does not ship - `this build loaded only 0 effect(s), the proof
needs 2` and `the LADSPA host plugin 'ladspaeffect' is not in this build` - and they fail with the
same two messages in the reverted run (`logs/test-7-reverted-red.log`), so they are pre-existing
environment failures, not a consequence of this change.

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` printed every row PASS and
`RESULT: PASS` twice - `logs/gate-1.log` before the report and `logs/gate-2.log` with it (EXIT=0 each), including `fork-sources` and `all-sources-reproduce` (no
new product file: one product source and one already-registered fork test driver changed) and
`complexity` / `file-length` ("no new item in your files"; `sameSelection` is CCN 7).

## Realtime, undo, commands

- The handler runs on the control thread; nothing on a period path, the render path or any play
  handle is touched, and no allocation, lock, wait or log was added.
- Undo stays one honest step: a call that moves the selection records exactly one (as before), and a
  call that moves nothing records none and describes none.
- No control command was added or changed, so the `ControlCommandsSnapshot` canary is untouched.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Reverted: `git apply -R logs/fix.patch` (EXIT=0), `cmake --build build --target zene` (EXIT=0),
  `ctest -R 'ControlRenderPresets|...' --output-on-failure` → **EXIT=8**, with
  `re-applying the preset already in force takes NO undo step (undo depth 11 -> 12)` and five related
  checks in `logs/test-7-reverted-red.log`. Re-applied: `git apply logs/fix.patch` (EXIT=0), rebuild
  (EXIT=0), `ctest -R ControlRenderPresets -V` → **EXIT=0** (`logs/test-8-reapplied-green.log`, every
  new check printed `ok`).
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam)."** The seam is
  `control.undo_depth` (`src/core/ControlCommandsUndo.cpp:90-96`, `ProjectJournal::undoDepth()`)
  read on the same socket connection immediately before and after each apply, plus
  `control.preset_list`'s `applied_preset`. No sleep, no timing, no thread; and because
  `export.preset_apply` declares no coalescing target, no run of applies can merge.
- **"The fix is at the cause and complete: every caller and sibling was checked."** Callers of the
  command: `src/gui/RenderPresetMenu.cpp:159/168` (File > Render Presets) and
  `src/gui/modals/ExportProjectDialog.cpp:487-489` (the picker) - both only read the reply's settings,
  so a no-op that returns the same settings is what they already expect. Readers of the selection
  (`ControlExportPresetSettings::effective()`): `ControlCommandsProject.cpp:278/488/598`,
  `ControlCommandsRenderRealtime.cpp:305`, `ControlCommandsRenderSections.cpp:314/323`,
  `ControlCommandsRenderStems.cpp:151/466` - all unchanged, because the holder still holds exactly
  the same value. The sibling paths into the same handler are the named apply and the clear (no name);
  the test drives both. The sibling command's rule (`chain.rename`) is cited above, and the store's
  other two verbs (`add`, `remove`) write files, so "unchanged" is not a case for them.
- **"No collateral damage."** No file format, no project data, no store document changed; the
  command's id, schemas and description are untouched (snapshot canary PASS), and the refusal paths
  return before any of this. A no-op apply is answered exactly as before - the same `name`, `path`,
  `previous_preset`, `previous` and settings - it simply no longer claims an undo step. Nothing added
  a limit that another caller could hit.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE ..."** Not applicable: the verdict is FIXED,
  and the pre-fix code is quoted above (`git show HEAD:...:383`).
- **"Sibling commands in the command files you changed - confirm each is consistent (or say why it is
  not affected)."** Only `export.preset_apply` moved; everything else in the two files is untouched:
  - `export.preset_list` (`src/core/ControlCommandsExportPresets.cpp:178-236`) READS the store and the
    selection. It reports the same `applied_preset`/`settings` a no-op apply now leaves exactly as they
    were, and the regression test reads it.
  - `export.preset_add` (`:238-343`) writes a document and never moves the selection
    (`tests/src/gui/ExportProjectDialogPresetTest.cpp:765`, "saving did not move the applied selection"),
    so "already in force" cannot arise there. A re-add of an identical document without `overwrite` is a
    typed refusal BEFORE any step (`writePresetDocument`, `:186-192`); with `overwrite` it writes bytes,
    which is a real change.
  - `export.preset_remove` (`:446-538`) records its step only after the document is really unlinked
    (`:496-509`), so its refusals already leave no step; a removal always changes the store, so it has no
    "unchanged" case that could be skipped. Removing the APPLIED preset deliberately leaves the selection
    alone (`:452-458`), which is a statement about the selection, not about the step.
  - `export.set_dither` / `export.set_src_quality` / `export.set_loudness_report`
    (`src/core/ControlCommandsExport.cpp:118`, `:199`, `:273`) write `ExportRenderSettings`, a different
    holder that no preset apply touches, and keep their own always-record behaviour; the no-op step that
    `export.set_dither` shares with this bug is recorded under "Other findings" and left alone on purpose.
  - `export.get_settings` (`src/core/ControlCommandsExport.cpp:83-116`) READS those scalars plus the
    effective preset settings; nothing it reports changed.

## Other findings

- `export.set_dither` records an undo step even when it is set to the value it already has
  (`src/core/ControlCommandsExport.cpp:173-176`), the same class of no-op step. Not changed here: the
  finding names `export.preset_apply`, and changing a second command's undo behaviour is a separate
  job.
- `ControlChainPresets` and `ControlReversibilityTranscript` cannot pass in this worktree's build
  (no plugin modules on the run path); both fail identically before and after this change. Recorded
  so the next reader does not blame this fix.

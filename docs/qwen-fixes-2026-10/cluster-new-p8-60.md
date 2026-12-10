FIXED

# cluster new-p8-60 - Save as New Version has no declared reversibility

## Verdict and evidence

REAL (in part): the contract table already classified `project.save_version` irreversible, but the
per-call transaction record carried neither the files involved nor any explanation of the file write
and filename change, because the handler returned no `__transaction`.

- `src/core/ControlReversibilityTableShell.cpp:64` - the table row: `R("project.save_version",
  RC::Irreversible, false, "it writes a NEW file ... and makes it the project's file; no existing
  file is overwritten ...", "none", "the previous version is untouched on disk (the reply names
  it); delete the new file by hand to undo the save")`. So the class was declared.
- `src/core/ControlRegistry.cpp:623` - with no `__transaction` payload the registry synthesizes a
  record (`stampContract` at `:674` stamps the class, `reversible` stays false for a non-
  `true_inverse` row at `:633`), but that synthesized record's `before` is empty and its mechanism
  is only the generic prefix at `:634` ("this command recorded no inverse or snapshot; "). Measured
  RED (below): after a successful save, `tx.before.previous_file` was `""` and the panel tooltip
  assertion failed - no record explained that the file write and filename change cannot be undone,
  exactly as the finding states.
- `src/gui/ControlCommandsShell.cpp:445` (before the fix) - `registerSaveVersion`'s handler set
  `cmd.mutating = true` (`:444`) and returned only `{file, previous_file}`; no undo step and no
  transaction payload were recorded by the handler.

## Fix

`src/gui/ControlCommandsShell.cpp:476` - the successful handler now returns an explicit
`__transaction` (the SPEC A16 shape `project.save` uses in `ControlCommandsProjectFiles.cpp`'s
`saveTransaction`): `before` names `previous_file` and the new `file`; `reversible: false`; the
mechanism states it writes a NEW file and makes it the project's file, changing the project file
name, that no existing file is overwritten so there is nothing for an inverse to restore and the
filename change is not undone, that the previous version is untouched on disk and the new file is
deleted by hand to undo the save - the table row's own reason/fallback
(`ControlReversibilityTableShell.cpp:64`). The registry stamps the class from the table as before,
so the record now reads: command `project.save_version`, class `irreversible`, both files, and why.
No command was added and the description/schemas are unchanged, so the command snapshot is unmoved.
Refusal paths are unchanged: no file yet (`:448`), unadvanceable version (`:461`) and a failed
`guiSaveProjectAs` (`:470`) still return typed refusals with no transaction, because nothing was
written.

Siblings and callers checked: `MainWindow::saveProjectAsNewVersion`
(`src/gui/MainWindow.cpp:1282`) invokes this same command, as do the socket, Lua and the command
palette, so the single handler payload covers every entry into the function. The neighbouring
file-writing verbs keep their established shapes and were not changed: `project.save` already
records a per-call payload (`ControlCommandsProjectFiles.cpp:110`), and `project.save_as_template`
records an action checkpoint (`ControlCommandsProjectLifecycle.cpp:372`). `project.new` and
`project.import` still synthesize the bare record described above; that is the same pattern in two
other handlers and is listed under Other findings rather than expanded into this unit.

## Regression test

`tests/src/gui/ControlCommandsSaveVersionTest.cpp` (existing test for this command) gained:

- `saveVersionRecordsAnIrreversibleTransaction` (`:162`) - saves `versioned-01.mmp`, invokes
  `project.save_version`, and asserts the last transaction (via the shared
  `checkSaveVersionTransaction` helper, `:72`): class `irreversible`, `reversible == false`,
  `before.previous_file`/`before.file` naming both files, mechanism containing "previous version
  is untouched"; then `control.undo` refuses typed `Irreversible` naming the command and fallback,
  and the new file name, both files' bytes are unchanged.
- `saveVersionMenuActionRecordsAnIrreversibleTransaction` - triggers the real File > Save as New
  Version menu action (`fileMenuAction`, found by walking the menu bar), asserts the same
  transaction, opens the Undo History panel and asserts a row marked "cannot be undone" whose
  tooltip explains the save. With `ZENE_SAVE_VERSION_SCREENSHOT` set it also grabs the panel to
  that PNG path (the assertions run either way).

Both slots are deterministic: fixed file names in a `QTemporaryDir`, no sleeps, timers or wall
clock; the only seam is the screenshot path environment variable. Without the fix both slots fail
(`before.previous_file` is `""` and no tooltip explains the save); with it both pass (proof below).

GUI evidence: `save-version-undo-panel.png` (sha256
`882c215c09cbf62b653bc1d8625237fb26760f92d996e94637168f9d11d91906`), captured by running the test
binary with `ZENE_SAVE_VERSION_SCREENSHOT` set after triggering the menu action; it shows the
Undo History panel row "Save Version - cannot be undone". The distinguishing per-call facts
(both file names, mechanism text) are asserted in the test and shown in the ctest logs.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-60.r1/logs`. Builds were run
from the worktree root, ctest from `build/tests`, never piped.

| Stage | Command | EXIT | Log |
|---|---|---:|---|
| RED build | `cmake --build build --target ControlCommandsSaveVersionTest` | 0 | `build-1-red.log` |
| RED test | `ctest -R ControlCommandsSaveVersionTest --output-on-failure` | 8 | `test-1-red.log` - FAIL at `before.previous_file`: actual `""` |
| GREEN build | `cmake --build build --target ControlCommandsSaveVersionTest` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R ControlCommandsSaveVersionTest --output-on-failure` | 0 | `test-2-green.log` |
| Proof: diff + reverse-apply | `git diff -- src/gui/ControlCommandsShell.cpp > .../logs/fix.patch` then `git apply -R .../logs/fix.patch` | 0 / 0 | recorded in session output |
| Proof: reverted build+test (final test shape) | build as above; `ctest -R ControlCommandsSaveVersionTest --output-on-failure` | 0 / 8 | `build-7-reverted.log`, `test-7-reverted.log` - both new slots FAIL: `before.previous_file` `""`, tooltip assertion |
| Proof: restore + build + test | `git apply .../logs/fix.patch`; build as above; ctest as above | 0 / 0 / 0 | `build-8-restored.log`, `test-8-restored.log` - PASS |
| Menu slot build+test | build as above; ctest as above | 0 / 0 | `build-6-menu.log`, `test-5-menu.log` |
| Screenshot run | `ZENE_SAVE_VERSION_SCREENSHOT=<logs>/save-version-undo-panel.png ./ControlCommandsSaveVersionTest` (from `build/tests`) | 0 | `test-6-screenshot.log`, `test-10-screenshot.log` (identical sha256 on recapture) |
| zene build | `cmake --build build --target zene` | 0 | `build-9-zene.log` |
| Related families build | `cmake --build build --target ReversibilityContractTest VersionedSaveDialogTest UndoHistoryPanelTest` | 0 | `build-10-related.log` |
| Related families test | `ctest -R 'ReversibilityContractTest\|VersionedSaveDialogTest\|UndoHistoryPanelTest' --output-on-failure` | 0 | `test-9-related.log` - 3/3 passed |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | `gate-1-feature-check.log` - RESULT: PASS (fork-sources, all-sources, no-upstream-regression, namespace, no-tautology, doc-figures, complexity, file-length) |
| Completion check (pre-commit) | `python3 .../submit_check.py <worktree> new-p8-60` | 1 | `submit-check-1.log` - only the expected nothing-committed/report-missing FAILs |
| Completion check (post-commit) | `python3 .../submit_check.py <worktree> new-p8-60` | 0 | `submit-check-2.log` - PASS, RESULT: PASS - submit; final rerun after adding the app.* sibling answer: `submit-check-3.log` |

Registration: `src/gui/ControlCommandsShell.cpp` is already listed in `tests/fork-sources.txt:2402`
and the test file was already registered; no list file changed (fork-sources gate PASS).

## Self-check

- ? The regression test FAILS with the product change reverted and PASSES with it (exit codes).
  Yes: with the fix reverse-applied (`git apply -R fix.patch`, EXIT 0), rebuilt (EXIT 0),
  `ctest -R ControlCommandsSaveVersionTest` EXIT 8 (`test-7-reverted.log`); re-applied
  (`git apply`, EXIT 0), rebuilt (EXIT 0), same ctest EXIT 0 (`test-8-restored.log`). The first
  RED/GREEN pair before the menu slot existed: EXIT 8 / EXIT 0 (`test-1-red.log` /
  `test-2-green.log`).
- ? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values). Yes: fixed file names (`versioned-01.mmp`, `menu-01.mmp`) inside a `QTemporaryDir`,
  synchronous `invoke`/`trigger()` calls with `processEvents()` only to settle widget state, no
  timers or sleeps (the pre-existing refusal slot's version-number hook is untouched). The one
  environment seam is `ZENE_SAVE_VERSION_SCREENSHOT`, which only decides whether the panel grab
  is also written to a PNG; every assertion runs regardless.
- ? The fix is at the cause and complete: every caller and sibling checked and consistent.
  The cause was the handler returning no transaction payload, so the registry's synthesized
  record had an empty before-state and a generic mechanism. The payload is now recorded in the
  one handler (`src/gui/ControlCommandsShell.cpp:476`), which every caller reaches:
  `MainWindow::saveProjectAsNewVersion` (`src/gui/MainWindow.cpp:1282`), the socket, Lua and the
  palette all dispatch `project.save_version` (`:433`). The menu path is covered by its own slot.
  Siblings checked: `project.save` and `project.save_as_template` already record payloads and are
  unchanged; `project.new`/`project.import` keep the bare synthesized record (Other findings).
  No header changed, no command added, description and schemas unchanged (snapshot unmoved), and
  `ReversibilityContractTest` passes, so the table and registry stay in agreement.
- ? No collateral damage: old projects and saved data load as before; no new limit hits other
  callers. The change adds only a `__transaction` key to one handler's success reply; the registry
  strips it from the wire result (`ControlRegistry.cpp:567` `finishResult`) and the reply fields
  `file`/`previous_file` are byte-identical to before. Nothing about saving, loading or the file
  format changed; refusal paths return before the payload is built. `zene` rebuilds (EXIT 0) and
  `ReversibilityContractTest`, `VersionedSaveDialogTest`, `UndoHistoryPanelTest` all pass
  (`test-9-related.log`). No audio-thread code is touched; the record is built after the handler
  returns on the UI thread, and undo stays one honest step (a typed irreversible refusal, the
  journal untouched).
- ? If the verdict is ALREADY-FIXED or FALSE-POSITIVE: not applicable - the verdict is FIXED.
  For the record, the pre-existing declaration that made this partial rather than wholly missing
  is the row at `src/core/ControlReversibilityTableShell.cpp:64` and the synthesis at
  `src/core/ControlRegistry.cpp:623`; both are cited above with the measured gap they left.
- ? Sibling commands in the command files you changed: app.about, app.ask, app.help,
  app.online_help, app.task_cancel, app.tasks, app.tour, app.tours, app.update_check_get,
  app.update_check_run, app.update_check_set, app.version, app.whats_new. Each is consistent
  because none is affected: the product diff is a single hunk inside `registerSaveVersion`'s
  handler (`src/gui/ControlCommandsShell.cpp:476`, verified with `git show` - one hunk, no other
  function touched). In this file `app.about` (`:159`, shows the About dialog) and
  `app.online_help` (`:178`, opens the browser) are non-mutating interface verbs with their own
  handlers and unchanged reversibility rows (`ControlReversibilityTableShell.cpp:147`); the rest
  of the `app.*` group is registered outside this file (e.g. `app.update_check_*` in
  `src/core/ControlCommandsUpdateCheck.cpp`) and untouched. No ids, schemas, descriptions or
  rows changed, which `ReversibilityContractTest` passing (`test-9-related.log`) confirms.

## Other findings

- `project.new` (`src/core/ControlCommandsProjectLifecycle.cpp:247`) and `project.import`
  (`:380`) are also `irreversible`-classed mutating commands whose handlers return no
  `__transaction`, so their transaction records likewise have an empty before-state and the
  generic "recorded no inverse or snapshot" mechanism. Same pattern, other handlers; a follow-up
  cluster could give them per-call payloads (displaced file for `project.new`, import path and
  track count for `project.import`) the way `project.save` does. Not changed here: this unit is
  the `project.save_version` finding only.

ALREADY-FIXED

# Cluster gui-1201-session-b-selected-track-load-plugin-t03-e7d694fc07a6 — the Selected Track load form already reads in words

Luna's GUI sweep (050/m0-train-58, severity ugly, chunk-07) reported that
Selected Track > Load a Plug-in... opened a dialog whose body said `plugin.load`, `reversible:false` and
`dev-<n>`, and whose foot printed `Command ID: plugin.selected_load`.

The defect was real. It is already fixed on this branch: the fix for the same finding
(cluster `gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181`) is commit **f056e486ed**, an
ancestor of this worktree's base `e7d694fc07a6`, and the regression that guards it is in the tree and was
re-run in both directions this session.

This unit changed no product code. What follows is the evidence that the reported behaviour is gone, where
the fix lives, and that the test that guards it fails when the fix is reverted.

## Verdict: ALREADY-FIXED — evidence

**Where the fix lives (current tree, read this session).**

| Cause the finding describes | Fix in the tree | Effect |
|---|---|---|
| The form's instructions were the registry's control-API text | `src/gui/CommandMetadata.cpp:166-171` — a `descriptionWordings()` entry for `plugin.selected_load`, read by `commandDescriptionInWords()` (`:364-367`); the form's header label uses it at `src/gui/CommandForm.cpp:103` | the dialog says the load in prose; the registry keeps its own text |
| The foot printed the raw command id | `src/gui/LibraryCommandMenus.cpp:235-240` — the entry builds its own `CommandCall` and sets `call.showCommandId = false` (`:238`); the footer is drawn only under that flag (`src/gui/CommandForm.cpp:204-212`) | no `Command ID: ...` caption on this form; every other form keeps its id |

The registered description is untouched on purpose: `src/gui/ControlCommandsPluginActions.cpp:205-211`
still contains `plugin.load`, `reversible:false` and `dev-<n>`, which is what `control.commands_list`, MCP
and the committed snapshot must keep saying (`ControlCommandsSnapshot` passed this session).

**That the fix is on this branch.**

```
$ git merge-base --is-ancestor f056e486ed HEAD && echo ANCESTOR_YES
ANCESTOR_YES
$ git log --oneline -1 f056e486ed
f056e486ed fix(gui-1201-session-b-selected-track-load-plugin): the Selected Track load form reads in words and keeps the raw id off its foot
$ git merge-base HEAD $(cat ~/.local/share/zene-bunny-fix/qwen/FIX-BASE)
e7d694fc07a6abbc63da09b1c10c325ed556f88d          (this worktree's own base; the fix commit is before it)
$ git log --oneline f056e486ed..HEAD -- src/gui/CommandMetadata.cpp src/gui/LibraryCommandMenus.cpp
(no commits: nothing has touched either file since the fix)
```

**That the reported text really is what the code produces without the fix (RED, this session).** The
product hunks of f056e486ed were written to `logs/fix.patch`, reversed with `git apply -R`, rebuilt and run:

```
FAIL!  : CommandFormTest::theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms() 'problems.isEmpty()' returned FALSE.
   (the foot shows 'Command ID: plugin.selected_load' | Command ID: plugin.selected_load | 'plugin.load' in the
   instructions | 'reversible' in the instructions | 'dev-' in the instructions)
   Loc: [../../tests/src/gui/CommandFormTest.cpp(1029)]
0% tests passed, 1 tests failed out of 1      (ctest EXIT=8, logs/test-2-red.log)
```

Every term Luna's sweep saw is in that one failure line, so the finding is REAL and the test names it.
Restoring the patch and rebuilding gives `1/1 Passed` (ctest EXIT=0, `logs/test-3-green-restored.log`);
the same test passed on the untouched tree first (`logs/test-1-green-head.log`, EXIT=0).

## The regression that guards it

`tests/src/gui/CommandFormTest.cpp:1006-1045`,
`CommandFormTest::theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms`, with its helper
`wireTermsOf` (`:249-265`) and `aboutOf` (`:190`). It builds the real Project menu
(`LibraryCommandMenus::populateProject`), finds `Selected Track > Load a Plug-in...`, checks the action
carries `plugin.selected_load` and is enabled, **triggers that action**, and reads the form the action
opens:

- `windowTitle() == "Load a Plug-in"`;
- `wireTermsOf(form)` is empty — no `commandFormId` caption, no label containing `plugin.selected_load`,
  and in the instructions no `plugin.load`, no `reversible`, no `dev-`, no `::`, no `()`, no backtick and
  no snake_case word;
- the registry's own description still contains `plugin.load` and `reversible:false` (the agent surface is
  not weakened);
- the instructions still say what the load does (`plug-in`) and what it costs (`undo`), and the form still
  has its one field, `device`.

It is registered as its own judging ctest entry, `tests/CMakeLists.txt:10722-10723`
(`SelectedTrackLoadFormTest`, running that one function), so the family run below exercises it by name.

### Test matrix (checked against the current tree)

| Path | Covered by |
|---|---|
| Normal path — the entry's form | the regression above (`SelectedTrackLoadFormTest`): title, prose instructions, no id footer, field `device`; the picture below |
| Normal path — other forms keep their id and their registry text | `CommandFormTest` (all its other cases, e.g. `formtest.units` keeps `commandFormId`), `CommandPaletteTest`, `MasteringChoicesGuiTest`, `DevicePanelTest` — all in the family run, `logs/test-5-family.log`, EXIT=0 |
| Failure path | untouched: `plugin.selected_load`'s typed refusals are unchanged and are covered elsewhere (`PluginShortcutsTest`, `tests/control-plugin-shortcuts.py`); the regression reads the form the entry opens and never runs it |
| Exhaustion | not applicable — static text and one bool flag; no count, bound or resource |
| Reconfiguration | not applicable — the wording is registration-time data and `showCommandId` is a property of the call; no project or config data is read |
| Audio-thread constraints | none — no render, process or play code touched; the changed code runs when a menu is built or a form is shown, on the GUI thread |
| Supported-platform build | Qt 5/6 neutral: `QStringLiteral`, `tr`, a `QHash` entry and an aggregate `CommandCall`; no Qt-6-only API, no platform branch |

## Commands and exit codes (all run this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-selected-track-load-plugin-t03-e7d694fc07a6.r1/logs/`.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target zene CommandFormTest -- -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (untouched tree) | 0 | `test-1-green-head.log` |
| 3 | `git diff f056e486ed^ f056e486ed -- src/gui/CommandMetadata.cpp src/gui/LibraryCommandMenus.cpp > .../logs/fix.patch` | 0 | `fix.patch` (35 lines) |
| 4 | `git apply -R .../logs/fix.patch` | 0 | `apply-reverse-1.log` |
| 5 | `cmake --build build --target zene CommandFormTest -- -j4` (RED build) | 0 | `build-2-red.log` |
| 6 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (RED) | **8** | `test-2-red.log` |
| 7 | `git apply .../logs/fix.patch` | 0 | `apply-forward-1.log` |
| 8 | `cmake --build build --target zene CommandFormTest -- -j4` (restored) | 0 | `build-3-restored.log` |
| 9 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (GREEN) | 0 | `test-3-green-restored.log` |
| 10 | `cd build/tests && ctest -R '^(CommandFormTest\|SelectedTrackLoadFormTest\|CommandPaletteTest\|MasteringChoicesGuiTest\|DevicePanelTest\|ControlCommandsSnapshot)$' --output-on-failure` | 8 | `test-4-family.log` — three binaries were not built (`Not Run`) |
| 11 | `cmake --build build --target DevicePanelTest MasteringChoicesGuiTest CommandPaletteTest -- -j4` | 0 | `build-4-family-targets.log` |
| 12 | same `ctest` as #10, after the targets existed | 0 | `test-5-family.log` (6/6 passed) |
| 13 | `cd build/tests && ZENE_SELECTED_LOAD_FORM_SHOT=<logs>/selected-load-form.png ./CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` | 0 | `test-6-form-shot.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`, `RESULT: PASS` (8 PASS, 0 FAIL) |

Steps 6 and 9 are the same ctest command on the same rebuilt binary with and without the product diff, so
the only variable is the fix. Both builds are logged (steps 5 and 8, each EXIT=0), so step 6 is a test
failure, not a build failure. Step 3 takes the patch from the fix commit rather than from
`git diff -- <product files>` because this unit's tree carries no product change of its own — the fix
already landed in the base — so reversing the fix commit's two product hunks restores exactly the state
Luna's sweep saw. `git apply -R` and `git apply` both returned 0, and the tree was left as found
(`git status` empty, `git diff HEAD` empty after the restore).

## The dialog as the entry leaves it

`logs/selected-load-form.png`, sha256
`a43513dbe7fa9f15cdd385b532ae6a7994f4b6c29ae960097246be641be33dbb`, captured by step 13 (EXIT=0) from the
form the real `Selected Track > Load a Plug-in...` action opens after `action->trigger()`. It shows the
paragraph "Load a plug-in onto what is selected: ...", the `Device *` field with its catalogue picker and
`Required.`, and Run / Cancel — no `Command ID:` line, and none of `plugin.load`, `reversible:false`,
`dev-<n>`. `window.screenshot` cannot reach this dialog: no control command opens a `CommandForm`, and
adding one for a bug fix is forbidden.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Step 6 (table row 6): `ctest -R '^SelectedTrackLoadFormTest$'`, EXIT=8, with the product hunks reversed
  by `git apply -R logs/fix.patch` (EXIT=0); the `FAIL!` line is quoted under *Verdict*. Step 9 (row 9):
  the same command, EXIT=0, after `git apply logs/fix.patch` (EXIT=0). Builds between them: EXIT=0 each.
  Both directions were run this session on this worktree; the tree was left exactly as found
  (`git status` clean, `git diff HEAD` empty).
- **The test is deterministic: no wall-clock timing, sleeps or races.** `QAction::trigger()` runs the
  connected slot synchronously and `runCommand` constructs and shows the `CommandForm` inside it, so
  `formOpenedBy` finds the form without spinning an event loop. The only inputs are literals; the device
  combo is empty in the test process and nothing depends on the catalogue. The picture is behind an env
  var (`ZENE_SELECTED_LOAD_FORM_SHOT`) and is not an assertion. Nothing is timed or counted.
- **The fix is at the cause and complete (every caller and sibling checked).** The finding has two
  producers; both are fixed in the tree, and the unit changed no code. Siblings:
  `src/gui/SessionGridMenus.cpp:309-315` (Grid Size) and `src/gui/MenuBarExtras.cpp:111-116`
  (Second Tool) already set `showCommandId = false`; `src/gui/LibraryCommandMenus.cpp:68-75`'s `entry()`
  builds `CommandCall{id, fixed, defaults, title, ask, showResult}` — the six fields before
  `showCommandId`, so every other menu entry keeps the documented default `true`
  (`include/CommandForm.h:63-67`); `src/gui/CommandPalette.cpp:164,390` prints the id on purpose (the
  palette is the command surface) and now reads the same prose; `src/gui/PanelShortcuts.cpp:163` and the
  socket run the command without showing a form; `shortcuts.bind_plugin`
  (`ControlCommandsPluginActions.cpp:214`) is a different command and was not part of the finding. The
  entry has exactly one route into this form (`"Load a Plug-in..."` appears once in `src/`).
- **No collateral damage: old projects and saved data still load as before.** This unit's only change is a
  markdown report; the product behaviour under test is unchanged from the base, so no project file, config
  key, schema, save/load path or undo record moves. The command id, its args and its result are untouched,
  so `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` passes (`logs/test-5-family.log`).
  Nothing added here is a limit or a check, so no other caller can be rejected by it.
- **ALREADY-FIXED evidence.** `src/gui/LibraryCommandMenus.cpp:235-240` (the entry's
  `call.showCommandId = false` at `:238`) and `src/gui/CommandMetadata.cpp:166-171` (the wording entry used
  by `commandDescriptionInWords`, `:364-367`) fix both symptoms; the fixing commit `f056e486ed` is an
  ancestor of this worktree's base `e7d694fc07a6` (merge-base output above), and nothing has modified
  either file since. RED/GREEN above show the code without those hunks produces exactly the reported text.
- **Realtime, undo and commands.** No audio-path, undo or command registration code is touched by this
  unit (no product change at all). The fix under test is a menu entry's display flag and a displayed
  string on the GUI thread; it adds no undo step, no control command and no snapshot entry.

## Gates and completion check

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length      RESULT: PASS      GATE_EXIT=0
                                                                               (logs/gates-1.log)

$ python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-b-selected-track-load-plugin-t03-e7d694fc07a6
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1201-session-b-selected-track-load-plugin-t03-e7d694fc07a6.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit                                                     SUBMIT_EXIT=0
                                                                               (logs/submit-1.log)
```

All five ASK items are answered above under *Self-check*.

## Registered files

No product file is added or changed by this unit, so `tests/fork-sources.txt` and
`tests/upstream-modifications.txt` need no new line; the registration gate passes (`gates-1.log`). The
report is under `docs/`, which no scope manifest scans.

## Other findings

- The mechanical negative control (`qwen/negctl.py`) reads test names out of `ctest -N` with a
  `Test #<n>:` pattern; ctest right-aligns the number below 1000 (`Test  #630:`), so low-numbered entries
  are invisible to it. This worktree already works around it with the judging entry registered last
  (`tests/CMakeLists.txt:10722`), as the repository does elsewhere. The parser itself is outside the
  worktree and was not touched.
- `src/gui/ControlCommandsPluginActions.cpp:130` — `plugin.selected_load`'s `NotFound` refusal says
  "(plugin.list names them)". It only appears after a run, never in the form a person opens, so it is
  outside this finding.

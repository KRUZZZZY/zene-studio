FIXED

# cluster new-p8-20 - Appearance changes return no transaction record

## Verdict
REAL, fixed. `appearanceCommand` left an undo step but returned no `__transaction`, so
`ControlRegistry::recordTransactionOf` fell back to a synthesized record with empty `before`
and empty `inverse`.

## Evidence (this session)
- `src/gui/ControlCommandsHelp.cpp:121-135` (before fix): `appearanceCommand` captured
  `before`, called `addUndoStep(...)`, then returned `appearance::toJson(...)` with no
  `__transaction` insert.
- `src/core/ControlRegistry.cpp:637-655`: with no payload, `recorded.isEmpty()` builds a
  fallback `Transaction` whose `before`/`inverse` stay empty; only `reversible` and a generic
  mechanism are synthesized.
- `src/core/ControlReversibilityTableDevices.cpp:151-153`: the contract row already promises
  `window.appearance` is `TrueInverse` - "the recorded undo step writes the previous appearance
  back" - but the handler supplied no before-state.
- RED run (`test-10-nofix.log`, EXIT=8): the new test fails at
  `HelpAccessTest.cpp(776)` - the Undo History row tooltip shows the fallback mechanism
  ("the undo step this call left on the journal (control.undo reverses it); ") with no
  before/inverse; at `test-4-nofix.log` it failed on `before.scale` being 0.
- Sibling pattern: `src/core/ControlCommandsNoteHarmony.cpp:182-189` (`scale.define`) -
  no-change early return, otherwise `transactionPayload(before, "control.undo", {}, true, ...)`.

## Fix
`src/gui/ControlCommandsHelp.cpp:134-145`: on a measured change, the result now carries
`transactionPayload({scale, palette, accessible, workspace} of before, "control.undo", {}, true,
"action checkpoint: the recorded undo step writes the previous appearance back")`.
The no-change/read path attaches nothing, so no record is made for `{}` or identical values
(the registry's `changedNothing` rule, ControlRegistry.cpp:336-346). Inverse op is
`control.undo` with `{}` (as `scale.define` and ViewMemory do), avoiding the non-argument
fields of `appearance::toJson`. No registration, schema or command was added.

## Regression test
`tests/src/gui/HelpAccessTest.cpp` - `anAppearanceChangeRecordsItsPreviousLook` (plus helpers
`newestAppearanceTransaction` / `appearanceTransactionCount`): normalizes to dark/1.0 via its own
undo, drives the Theme menu itself (`populateCustomiseExtras` -> Theme > Interface Zoom > 150%,
which runs `window.appearance`), asserts the recorded transaction's `before` is the previous
appearance, `inverse.op == "control.undo"`, `reversible == true`, mechanism names the previous
appearance; replays the advertised inverse and asserts 1.0/dark restored; asserts a no-op read
records no new transaction. The test then opens Edit > Undo History and shows the first row's
tooltip with `QToolTip::showText` (`HelpAccessTest.cpp:779-790`, QA commit `6186cae88b`); the
captured tooltip image reads "window.appearance / action checkpoint: the recorded undo step
writes the previous appearance back", so the screenshot itself displays the changed mechanism
instead of only asserting it in code.

## Commands run (EXIT codes)
- `cmake --build build --target HelpAccessTest -j4 > .../logs/build-1.log` EXIT=0
- `cd build/tests && ctest -R '^HelpAccessTest$' --output-on-failure > .../logs/test-1-red.log` EXIT=8 (RED: before.scale 0 vs 1.0)
- `cmake --build build --target HelpAccessTest -j4 > .../logs/build-3.log` EXIT=0; `ctest -R '^HelpAccessTest$' > .../logs/test-3-green.log` EXIT=0
- 4b proof: `git diff -- src/gui/ControlCommandsHelp.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0; rebuilt (`build-10-nofix.log` EXIT=0); `ctest -R '^HelpAccessTest$' > .../logs/test-10-nofix.log` EXIT=8 (FAIL at HelpAccessTest.cpp:776); `git apply .../logs/fix.patch` EXIT=0; rebuilt (`build-11.log` EXIT=0); `ctest -R '^HelpAccessTest$' > .../logs/test-11-green.log` EXIT=0
- Round 2 (tooltip capture, QA commit `6186cae88b`): GREEN `QWEN_CAPTURE_DIR=.../new-p8-20.r2/logs/captures ctest -R '^HelpAccessTest$' > .../r2/logs/test-1-green.log` EXIT=0; 4b re-proven: `git diff c0482f9ec4 -- src/gui/ControlCommandsHelp.cpp > .../r2/logs/fix.patch && git apply -R ...` EXIT=0; rebuilt (`build-2-nofix.log` EXIT=0); `ctest -R '^HelpAccessTest$' > .../r2/logs/test-2-red.log` EXIT=8 (FAIL at HelpAccessTest.cpp:777, tooltip shows the fallback mechanism); `git apply ...` EXIT=0; rebuilt (`build-3.log` EXIT=0); `ctest -R '^HelpAccessTest$' > .../r2/logs/test-3-green.log` EXIT=0. Siblings + canary `ctest -R '^(WorkspaceAccessTest|TouchWorkspaceTest|ControlCommandsSnapshot)$' > .../r2/logs/test-4-siblings.log` EXIT=0 (3 passed); gates `feature_check.py > .../r2/logs/feature-check.log` EXIT=0 - RESULT: PASS.
- Siblings: `cmake --build build --target zene WorkspaceAccessTest TouchWorkspaceTest -j4 > .../logs/build-6.log` EXIT=0; `ctest -R '^(WorkspaceAccessTest|TouchWorkspaceTest)$' > .../logs/test-6-siblings.log` EXIT=0 (2 passed)
- Canary: `ctest -R '^ControlCommandsSnapshot$' > .../logs/test-7-snapshot.log` EXIT=0 (passed)
- Gates: `python3 .../feature_check.py <worktree> > .../logs/feature-check.log` EXIT=0 - RESULT: PASS (8/8)

## Self-check
- REAL decision backed by code (above) and by the RED/GREEN runs.
- Regression test fails without the fix (EXIT=8, test-10-nofix.log) and passes with it (EXIT=0, test-11-green.log); no sleeps/timing.
- Fix at the cause, complete: every `window.appearance` caller (Workspace/Palette/Interface Zoom/Accessible Mode menus in `WorkspaceMenus.cpp:218-231`, HelpCenter "Appearance...", the control socket) goes through this one handler, so all paths gain the record identically.
- No collateral damage: undo behaviour, schemas, registration unchanged; the payload is four bounded config scalars, stripped from the wire result by `finishResult` (ControlSchema.cpp:247); old projects/configs unaffected.
- Realtime: GUI-thread only; nothing on the audio path. Undo stays exactly one honest step (same `addUndoStep`). No new control command (snapshot canary passed).
- GUI harness: the Interface Zoom menu entry was triggered; the proof manifest's screenshot shows the actual Appearance history-row tooltip ("action checkpoint: the recorded undo step writes the previous appearance back"), captured by showing that row's tooltip after driving the menu.
- Local TSan does not run on this box; the change is GUI-thread-only with no shared state beyond the existing appearance options.

- **Self-check answers (submit_check ASKs).**
  - *Regression fails without the fix / passes with it:* RED `ctest -R '^HelpAccessTest$'` EXIT=8 after `git apply -R logs/fix.patch` (`logs/test-10-nofix.log`; the first RED was `logs/test-1-red.log` EXIT=8) and GREEN EXIT=0 with the fix (`logs/test-11-green.log`; first GREEN `logs/test-3-green.log` EXIT=0).
  - *Deterministic:* the test triggers the menu action synchronously (`trigger()`), reads `control.transactions` back synchronously, and replays the recorded inverse; no sleeps, clocks, coalescing windows or network. `window.appearance` declares no `coalesceTarget` (`ControlReversibilityTableDevices.cpp:151`), so each change is its own record.
  - *Sibling commands in the changed file are consistent:* `app.help`, `app.tours` and `app.tour` in `ControlCommandsHelp.cpp` are `NotMutating` contract rows (`ControlReversibilityTableDevices.cpp:148-150`) whose handlers write nothing and were not touched; the full `HelpAccessTest` suite (29 cases, including their own help/tour cases) passes with the fix. The check's other `app.*` siblings are likewise `NotMutating` (`app.about`/`app.online_help` `ControlReversibilityTableShell.cpp:147,151`; `app.ask`/`app.whats_new`/`app.update_check_get`/`app.update_check_run` `ControlReversibilityTableW3Custom.cpp:62-74`; `app.version` `ControlReversibilityTablePassive.cpp:268`; `app.tasks`/`app.task_cancel` `ControlReversibilityTableW3Library.cpp:96-97`), except `app.update_check_set` (TrueInverse with its own payload, `ControlReversibilityTableW3Custom.cpp:70`), which this change does not touch. `window.appearance` is the only TrueInverse `addUndoStep` handler in `ControlCommandsHelp.cpp`.
  - *No collateral damage:* no limit or check was added; saved config/project data is byte-identical to before (the payload is an in-memory record stripped from the wire reply at `ControlSchema.cpp:247`, never persisted); old configs load through the same `appearance::options()` read path.
  - *ALREADY-FIXED/FALSE-POSITIVE:* not applicable - the verdict is FIXED.

## Other findings
None.

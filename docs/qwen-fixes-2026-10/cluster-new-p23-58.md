FALSE-POSITIVE

# Cluster new-p23-58: "arrangement.zoom claims a persisted setting but is classified not_mutating"

## Verdict

FALSE-POSITIVE. `arrangement.zoom` does not write the `ui/songeditorzoom`
setting at command time, and `NotMutating` is defined over project state,
which the command does not change. The row's mechanism already says
"no write to the project (arrangement.zoom_back restores)"
(`src/core/ControlReversibilityTableCustomisation.cpp:144-146`). No product
code or test file was changed.

## Evidence (file:line)

- `src/core/ControlReversibilityTableCustomisation.cpp:144` - the row is
  `RC::NotMutating` with reason "Interface state (the zoom is kept in the
  ui/songeditorzoom setting): no project data is written" and mechanism
  "no write to the project (arrangement.zoom_back restores)". The
  persistence parenthetical describes where the setting is kept generally;
  the mechanism is explicitly scoped to project writes.
- `include/ControlReversibility.h:61-62` - `NotMutating` is defined as
  "the command changes no project state; there is nothing to reverse".
  An interface/config value is outside this class by definition.
- `src/gui/ControlCommandsArrangerView.cpp:175-215` - `zoom()` only calls
  `gui::arrangerzoom::zoomAround`/`fitSpan` (`:188`, `:199`, `:208`) and
  `remember(before)` for the `zoom_back` history (`:210`). No
  `ConfigManager` call, no `addUndoStep`, no `__transaction` anywhere in
  the handler. Registration passes `mutating=false` at `:463`, and the
  sibling registrations `zoom_back`/`zoom_forward`/`zoom_toggle` pass
  `false` at `:464-477`.
- `src/gui/ArrangerZoom.cpp:154-160` - `zoomAround` does
  `editor->zoomingModel()->setValue(value)` (`:158`) plus scroll
  adjustment (`keepInPlace`, `:146-152`). No setting write. The same
  function is shared by wheel (`:196`) and pinch paths, so checkpointing
  only the command handler would leave GUI gestures writing the same
  eventual value uncheckpointed.
- `src/gui/editors/SongEditor.cpp:191` - `m_zoomingModel->setJournalling(false)`
  deliberately keeps zoom out of the project journal. `:193` reads
  `ui/songeditorzoom` as the init value. The only write is in the
  destructor at `:221`
  (`ConfigManager::inst()->setValue("ui", "songeditorzoom", ...)`),
  capturing whatever value is current at exit - deferred and indirect,
  not a command-time write. `zoomingChanged()` at `:806-817` (connected
  at `:192`) only updates pixels-per-bar/views; it never writes the setting.
- `src/core/ConfigManager.cpp:402-405` - `setValue()` only updates the
  in-memory `m_settings` map; persistence to file needs a separate
  `saveConfigFile()` call the zoom path never makes.
- Contrast `src/gui/UiConfigStore.cpp:43-47` - true config-writing
  commands do `setValue` plus `saveConfigFile()` in `store()`, and
  `recordWrite` at `:53-62` records an `addUndoStep` checkpoint.
  `arrangement.zoom` does neither, so it is not "like other
  config-writing commands". `uistore::write` (`:72`) also stores a
  `QJsonObject`, while `songeditorzoom` is a plain integer string
  (`SongEditor.cpp:193,221`), so it would not drop in.
- Precedent `src/gui/shell/Shell.cpp:347` - `Shell::apply()` calls
  `persist()` immediately, yet `window.set_view`
  (`src/core/ControlReversibilityTableWindow.cpp:80-84`) and
  `window.toggle` (`:50-56`) cite the `ui/shell.layout` setting the same
  way and are still `NotMutating`. Auto-persisted view state is
  consistently classified `NotMutating`. The sibling rows
  `arrangement.zoom_back`/`zoom_forward`/`zoom_toggle`
  (`ControlReversibilityTableCustomisation.cpp:147-154`) change the same
  model value the destructor persists and are likewise `NotMutating`;
  any reclassification would have to keep all four consistent.
- `tests/src/gui/ArrangerTimelineTestParts1.h:138-203` - existing tests
  exercise `arrangement.zoom` then `arrangement.zoom_back`/`zoom_forward`
  restoring exact model values (`:143-170`) and `zoom_toggle` swapping
  (`:178-203`), i.e. the documented manual inverse in the row mechanism
  works. `tests/src/core/ReversibilityContractTest.cpp:420-424` asserts
  no mutating command is classed `NotMutating` except documented refusals.

## Commands

- `cmake --build build --target ArrangerTimelineTest ReversibilityContractTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-58.r1/logs/build-1.log 2>&1` - EXIT=0
- `ctest -R 'ArrangerTimelineTest|ReversibilityContractTest' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-58.r1/logs/test-1.log 2>&1` (run from `build/tests`) - EXIT=0; both tests passed (ReversibilityContractTest 1.34 sec, ArrangerTimelineTest 6.43 sec, log `test-1.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-58 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-58.r1/logs/gates-1.log 2>&1` - EXIT=0; all gates PASS (result `PASS` in `gates-1.log`).
- No red/green pair: no product change to revert. Reverting an empty
  product diff would leave the existing tests passing identically, which
  the `test-1.log` run above already shows for the unmodified tree.

## Other findings

None.

## Self-check

- The regression test FAILS with your product change reverted and PASSES with it (exit codes): Not applicable - verdict is FALSE-POSITIVE, no product or test file changed, so there is no product hunk to revert (claim-only closure). The existing covering tests were built and run on the unmodified tree: `ArrangerTimelineTest` and `ReversibilityContractTest` both passed, EXIT=0 in `test-1.log`. The proof manifest carries `code-reference` artifacts instead of a regression-test artifact.
- The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses): No new test was added. The existing tests relied on are deterministic command-sequence tests (`ArrangerTimelineTestParts1.h:138-203` zoom/zoom_back/zoom_forward/zoom_toggle steps; `ReversibilityContractTest.cpp:416-425` table-vs-registration scan) with no sleeps or timing.
- The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent: There is no fix and nothing changed. Siblings checked and all consistent with `NotMutating`: `arrangement.zoom_back`/`zoom_forward`/`zoom_toggle` rows at `ControlReversibilityTableCustomisation.cpp:147-154` and registrations at `ControlCommandsArrangerView.cpp:464-477` (all `mutating=false`); `window.set_view`/`window.toggle` at `ControlReversibilityTableWindow.cpp:50-56,80-84` (same setting-citing pattern); shared `zoomAround` callers wheel/pinch at `ArrangerZoom.cpp:158,196` which also only set the non-journalling model.
- No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it: No product, save-format, command, or test file was touched; `ui/songeditorzoom` is app config read at `SongEditor.cpp:193`, not project XML, so no project-file format is at stake. No limit or check was added.
- If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it: FALSE-POSITIVE shown by `include/ControlReversibility.h:61-62` (NotMutating defined over project state), `src/core/ControlReversibilityTableCustomisation.cpp:144-146` (row scoped to "no write to the project"), `src/gui/ControlCommandsArrangerView.cpp:208,463` (handler only calls `zoomAround`, registered `mutating=false`), `src/gui/editors/SongEditor.cpp:191,221` (journalling off; the setting write is deferred to the destructor), and `src/gui/ArrangerZoom.cpp:158` (model set only, no write).

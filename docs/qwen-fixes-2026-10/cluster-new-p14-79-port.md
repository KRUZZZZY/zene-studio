ALREADY-FIXED

# Cluster new-p14-79-port: "Port: `plugin.load` undo and redo can add journal entries"

## Verdict: ALREADY-FIXED

The defect Luna named — an effect-load undo/redo writing a journal checkpoint of its own — is already
fixed on this branch. `control::journalEffectLoad()`'s two closures run with the journal paused
(`src/core/ControlStructuralSupport.cpp:785-798`: `JournalPause quiet;` at the top of both the undo and
the redo closure), so the chain's enabled-model switch that `EffectChain::removeEffect()` /
`appendEffect()` performs (`src/core/EffectChain.cpp:293`, `:339-342`) cannot push a checkpoint
(`src/core/AutomatableModel.cpp:507`, gated by `JournallingObject::addJournalCheckPoint()` at
`src/core/JournallingObject.cpp:71-78` and by `ProjectJournal::addJournalCheckPoint()` at
`src/core/ProjectJournal.cpp:260-263`). The fix landed as commit `62ae58d250`
("fix(gui-1203-session-add-the-first-device-to-an-empty-3b4bd1c257a9): effect-load undo and redo run
with the journal paused"), whose report is
`docs/qwen-fixes-2026-10/cluster-gui-1203-session-add-the-first-device-to-an-empty-3b4bd1c257a9.md`.
No product file changed in this lane.

## Evidence this session

- The pause is present: `src/core/ControlStructuralSupport.cpp:785-798` (read this session), and
  `git log --oneline -15 -- src/core/ControlStructuralSupport.cpp` shows `62ae58d250` in this branch's
  history (EXIT=0).
- Reversing that one hunk (removing both `JournalPause quiet;` lines) makes the existing regression
  `DeviceMovesUndoTest::anEffectLoadUndoWritesNoCheckpointOfItsOwn` fail: `Actual (journal->undoDepth()): 2`,
  `Expected (depth - 1): 1` at `tests/src/core/DeviceMovesUndoTest.cpp:151` (EXIT=1, `test-23.log`).
  Restoring it passes (EXIT=0, `test-24.log`). That is the red/green pair behind the already-present fix.
- The command path through `plugin.load` itself never shows the leak even without the pause, because
  `ControlRegistry::invoke()` merges everything a handler pushed into the command's one step
  (`src/core/ControlRegistry.cpp:541`, `mergeCheckpointsSince`), so the chain-switch checkpoint the undo
  writes is folded into the step being undone. Measured this session: with the pause removed, a two-load
  `plugin.load` shape through the raw journal still ended at the expected depths (EXIT=0, `test-15.log`,
  `test-22.log`) — the same observation the gui-1203 lane recorded. The defect is only observable where
  the step is recorded without a dispatcher merge (the direct `journalEffectLoad` call, whose two steps
  stay separate: depth 2 before the undo, `test-14.log`).

## Regression test added (committed)

`tests/src/core/DeviceMovesUndoTest.cpp`,
`aPluginLoadUndoAndRedoWriteNoJournalEntryOfTheirOwn()` (lines 154-200): two `plugin.load`s onto a fresh
mixer channel (the command path an agent drives), then raw `ProjectJournal::undo()` twice — the editor's
Ctrl+Z — asserting the depth drops by exactly one per undo, the redo stack grows by exactly one, and the
two `control.redo`s restore the depth with no entry of their own. Deterministic: no clock, sleep or
thread; the seam is the journal itself. It unloads its devices at the end because the sibling slot
`anEffectLoadUndoWritesNoCheckpointOfItsOwn` asserts channel 1's chain is empty. Note the honest limit:
this slot passes even with the pause reversed (the merge absorbs the leak on this path, see above), so
the red half of the pair is the sibling slot's failure (`test-23.log`); this slot pins the `plugin.load`
contract so a future change that breaks the merge or the pause is caught at the command level too.

## Test matrix

| Path | Where |
| --- | --- |
| Normal: `plugin.load` → undo → redo, depths exact | `aPluginLoadUndoAndRedoWriteNoJournalEntryOfTheirOwn` (this lane), EXIT=0 (`test-24.log`) |
| Direct recorder, no dispatcher merge | `anEffectLoadUndoWritesNoCheckpointOfItsOwn`: RED EXIT=1 without the pause (`test-23.log`), GREEN EXIT=0 with it (`test-24.log`) |
| Failure (step refused / chain gone) | existing sibling slots in the same file (`removeDevicesRecorded*`, `aWrappedChannelCanDisappearBeforeUndo`); family EXIT=0 (`test-25.log`) |
| Exhaustion / reconfiguration | not touched: no bound, cap or setting changed |
| Audio thread | not touched: test only, no product file changed |
| Supported platforms | Qt 5/6-agnostic test code; uses the existing `load()` helper and journal API |

## Commands and exit codes (this session; logs in the run's `logs/`)

- `cmake --build build --target DeviceMovesUndoTest -j4` → EXIT=0 (`build-1.log` … `build-19.log`)
- `ctest -R '^DeviceMovesUndoTest$' --output-on-failure` (from `build/tests`) → EXIT=0 (`test-1.log`,
  `test-16.log`, `test-21.log`, `test-24.log`)
- RED (pause reversed via `probe-revert.patch`): `./DeviceMovesUndoTest
  anEffectLoadUndoWritesNoCheckpointOfItsOwn` → EXIT=1 (`test-6.log`, `test-13.log`, `test-14.log`,
  `test-23.log`); `./DeviceMovesUndoTest
  aPluginLoadUndoAndRedoWriteNoJournalEntryOfTheirOwn` → EXIT=0 (merge absorbs it; `test-7.log`,
  `test-15.log`, `test-22.log`)
- GREEN (pause restored): `./DeviceMovesUndoTest` full suite → EXIT=0 (`test-21.log`, `test-24.log`)
- Family: `cmake --build build --target UndoHonestyTest UndoHonestyStateTest
  ScriptDawRemovalUndoTest DeviceToolsChainTest -j4` → EXIT=0 (`build-19.log`);
  `ctest -R 'UndoHonesty|ScriptDawRemovalUndo|DeviceToolsChain|DeviceMovesUndo'` → EXIT=0, 5/5 passed
  (`test-25.log`)
- Gate: `feature_check.py <worktree>` → EXIT=0 (`gate-1.log`: RESULT: PASS)

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is no
  product change in this lane (verdict ALREADY-FIXED), so no red/green pair is invented. The red/green
  pair for the underlying defect was demonstrated against the existing fix: reversing the two
  `JournalPause quiet;` lines fails `anEffectLoadUndoWritesNoCheckpointOfItsOwn` (EXIT=1, `test-23.log`)
  and restoring them passes (EXIT=0, `test-24.log`). The new slot pins the `plugin.load` contract; it
  passes with the pause reversed because the dispatcher's merge absorbs the leak on that path (measured,
  `test-15.log`), which the report states rather than hiding.
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the engine's own journal:
  depths are read before/after each undo/redo, the device is chosen by name from `plugin.list`, and the
  undo is `ProjectJournal::undo()` called directly. No skip is used anywhere.
- **The fix is at the cause and complete: already present, verified at every caller.** `journalEffectLoad`
  has three callers — `plugin.load` (`src/core/ControlCommandsPlugin.cpp:176`), `plugin.replace`
  (`src/core/ControlCommandsTrackPresets.cpp:136`), and the script queue's `applyLoadEffect`
  (`src/core/ScriptDawEdit.cpp:239`) — all get the pause from the one recorder. The sibling removal
  recorder already paused both closures (`src/core/ControlStructuralSupport.cpp:752`, `:773`).
- **No collateral damage.** No product file changed; saved data, limits and settings are untouched. The
  only repository change is one test slot in an existing fork test file (and this report).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) that shows it."** The
  pause: `src/core/ControlStructuralSupport.cpp:785-798`; the committing fix `62ae58d250`; the red/green
  evidence above. The new slot drives the exact `plugin.load` → undo → redo sequence the finding names
  and asserts no entry is added by either step.
- **Realtime/undo/commands:** nothing new on the audio thread; no allocation, lock or log added; undo
  stays one honest step; no control command added.

## Other findings

- The dispatcher's `mergeCheckpointsSince` (`src/core/ControlRegistry.cpp:541`) folds a checkpoint
  written during an undo into the step being undone, which masks this class of leak on every
  command-driven path. A recorder reached without a dispatcher (a script's queued edit, a direct
  `journalEffectLoad` call) has no such cover — which is why the pause in the recorder, not the merge,
  is the correct and only place for this rule. Noted for future recorder authors; no change made here.
- `anEffectLoadUndoWritesNoCheckpointOfItsOwn` asserts channel 1's chain is empty, so any earlier slot
  that leaves a device on channel 1 breaks it (observed this session when running two slots in one
  order). Outside this finding's scope; the new slot cleans up after itself.

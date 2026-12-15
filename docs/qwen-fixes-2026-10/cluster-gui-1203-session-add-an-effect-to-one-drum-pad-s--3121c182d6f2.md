FALSE-POSITIVE

# gui-1203-session-add-an-effect-to-one-drum-pad-s: "Pad effect additions are absent from the undo history"

Finding: `src/core/ProjectJournal.cpp:317` (now the guard in `addJournalAction`), tier `gui:needs_context`. The sweep
(050/m0-train-62, `b-drum-pad-effects-chain`) added Amplifier to the kick pad and to the snare pad from the Drum Rack
Pads panel, closed the panel, pressed Ctrl+Z, reopened the panel and saw both Amplifiers. Luna's stated cause: the
effect's inverse goes through `addUndoStep`, which `ProjectJournal` drops when journalling is off.

## Verdict: FALSE-POSITIVE on this branch

The workflow, driven through the panel's own Effects menu actions, records an undo step per add, and the call Ctrl+Z
makes (`ProjectJournal::undo()`) takes the snare's effect off the snare pad only and then the kick's off the kick pad
only. The stated cause does not hold: nothing in the tree leaves journalling off across a panel action, and the one
state in which a step is dropped is already reported as `reversible:false`, not as an undoable add.

What I could not establish: the sweep process's journalling state (its `zene log` is empty, the screenshots show only
the outcome). I did not reproduce the key press in a real window here (see "Unverified").

## Code evidence (file:line, read this session)

- The panel's Add Effect item runs `plugin.load` with the pad's channel: `src/gui/DrumRackPanel.cpp:262-264`
  (via `run()`, `:111-117`, which calls `ControlRegistry::invoke` and nothing else; no journal pause).
- `plugin.load` -> `loadEffect` records the step: `src/core/ControlCommandsPlugin.cpp:176`
  (`control::journalEffectLoad`) -> `src/core/ControlStructuralSupport.cpp:769-789` (undo/redo closures, each under
  `JournalPause`, the gui-1203 first-device fix already on this branch) -> `src/core/ControlReversibility.cpp:147-152`
  (`addUndoStep`) -> `src/core/ProjectJournal.cpp:314-329` (`addJournalAction`; its guard at `:317` is the line the
  finding names).
- The registry merges the model checkpoint the first add writes (chain switches on) into the call's one step:
  `src/core/ControlRegistry.cpp:541` (`mergeCheckpointsSince`). The step runs by `ProjectJournal::undo()`
  (`src/core/ProjectJournal.cpp:136-177`); Ctrl+Z is that call: `src/gui/MainWindow.cpp:1761`.
- If a step is not recorded, the claim is already corrected: `src/core/ControlRegistry.cpp:652-668` rewrites a journal
  inverse with `step == 0` to `reversible:false` ("no journal step was recorded for this inverse"). Pinned by
  `tests/src/core/UndoHonestyStateTest.cpp` (new-p14-81).
- Journalling is scoped, not leaked: the other `setJournalling(false)` sites in `src/` are scope guards that restore
  what they found (`ControlStructuralSupport.cpp:655-676`, `ControlCommandsDrumRack.cpp:152-159`, `SetupDialog`
  constructor/destructor `src/gui/modals/SetupDialog.cpp:192`/`:1004`); `stopAllJournalling()` is teardown only
  (`src/core/Engine.cpp:99`). The sibling report `cluster-gui-1202-session-add-the-first-device-to-an-empty-4a2f1a27cf19.md`
  reached the same conclusion for the same `plugin.load` step through the Device panel.

## Sweep evidence (read this session, `runs/m0-train-62/chunk-07`)

- The same sweep session's earlier Ctrl+Z presses (events 239 and 245, with the Drum rack panel open) also left the
  newly added snare track in place and the agent wrote "removed an earlier note edit instead"
  (`events.jsonl` item_124). So the key did not take back the most recent panel steps for the pad adds either; that is
  not specific to effect loads and is not explained by `plugin.load`'s recording.
- `windows` at that point lists one MAIN window and the panel, so the Ctrl+Z was pressed with the panel (a separate
  top-level) active; at the finding's own Ctrl+Z (event 268) the panel was closed and shots 128/129 are identical.
  Which widget had focus is not visible in the captures. A text field with its own undo history consumes Ctrl+Z, and
  the sweep agent itself notes unreliable focus after its earlier crash restart. This is a hypothesis, not a finding.

## Regression/probe test added (committed, green)

`tests/src/gui/DrumRackPanelTest.cpp`: `ctrlZTakesBackThePadEffectsOneAtATime`. A two-pad rack, the real panel opened
from the folder menu, `QVERIFY(journal->isJournalling())`, the real Effects > Add Effect > Amplifier action triggered on
pad 1 and on pad 2, both chains read through `track.drum_rack_get_state` (one effect each), `undoDepth()` asserted to
have grown, the panel closed, then `ProjectJournal::undo()` once: pad 2's chain is empty and pad 1's still has its
effect; a second undo empties pad 1's. No clock, sleep or thread. It uses only code on the base. The test is a probe
of present behaviour, not a red/green pair: the verdict is FALSE-POSITIVE, there is no product change and none is
invented (it passes on the unchanged base, `test-1.log`, `test-2.log`).

## Commands (logs in the run's `logs/`)

| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build --target DrumRackPanelTest -j4 > build-1.log 2>&1` | 0 |
| test | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > test-1.log 2>&1` | 0 (1/1 passed) |
| test slot | `cd build/tests && ./DrumRackPanelTest ctrlZTakesBackThePadEffectsOneAtATime > test-2.log 2>&1` | 0 (`PASS : ...ctrlZTakesBackThePadEffectsOneAtATime()`, 3 passed, 0 failed, 0 skipped) |
| gate | `python3 .../feature_check.py <worktree> > gate-1.log 2>&1` | 0, `RESULT: PASS` |

## Test matrix

| Path | Where |
|---|---|
| Normal: add on pad 1, add on pad 2, undo takes pad 2's only, undo again pad 1's | `ctrlZTakesBackThePadEffectsOneAtATime` |
| Add / bypass / remove undo and redo, pads independent | existing `thePanelEditsAPadsChainThroughTheCommands` |
| Journalling off: not reported as reversible | existing `UndoHonestyStateTest` (new-p14-81) |
| Exhaustion / reconfiguration | not treated: no bound, limit or setting touched |
| Audio thread | not touched: tests only |
| Platforms | Qt 5/6-agnostic test code using the existing helpers |

## Unverified

- The key press itself in a real window (Ctrl+Z -> `MainWindow` action -> `MainWindow.cpp:1761`) was not driven in
  this session; the test calls the journal method the action calls. The sibling report drove the key path for a
  parallel-chain add and found it reaches the journal.
- The sweep process's journalling state and focus at the Ctrl+Z are unknown.

## Self-check

- **Fails with the product change reverted, passes with it:** there is no product change (FALSE-POSITIVE), so no red
  run is claimed. The test passes on the unchanged base and asserts that steps were recorded before it undoes, so it
  cannot pass by proving nothing.
- **Deterministic:** no wall-clock timing, sleeps or races; the journal's own `undoDepth()`/`undo()` are the seam.
- **Cause and siblings:** `journalEffectLoad`'s callers and the `addJournalAction` guard were read; the structural
  recorders already answer "recorded" only when pushed (`ControlReversibility.cpp:170-177`) and the registry
  downgrades a claim without a step (`ControlRegistry.cpp:652-668`).
- **No collateral damage:** no product file changed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** the Code evidence section above (file:line) plus the passing probe.
- **Realtime/undo/commands:** nothing changed; no control command added.

## Other findings

- Ctrl+Z pressed while a panel line edit (or the inspector's name field) has focus is consumed by that field's own
  undo history; this may explain several sweep "Ctrl+Z did nothing" reports. Not verified here.

Delegation: Haiku ran the first build and ctest of `DrumRackPanelTest` (build-1.log, test-1.log). I ran the direct
test-slot run, the gate, the sweep-evidence reading and the code reading myself.

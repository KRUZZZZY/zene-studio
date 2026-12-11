FIXED

# gui-1211-session-add-the-first-device-to-an-empty-3aa183147ae4 - undoing the first parallel-chain effect only reversed the chain auto-enable

## Verdict: REAL

Luna's stated root cause holds, on the rack path she named (`src/core/EffectChain.cpp:293`):
appending the first effect switches the chain on through the journal
(`EffectChain::appendEffect` -> `m_enabledModel.setValue(true)`, `src/core/EffectChain.cpp:293` ->
`AutomatableModel::setValue` -> `addJournalCheckPoint()`, `src/core/AutomatableModel.cpp:507`), and the
effect-load step does not combine that flag write with itself, so the first Ctrl+Z reverses the enable
change and leaves the device in place.

Two sibling history facts on this branch, both read this session:

- The Device panel's button (`src/gui/shell/DevicePanel.cpp:405` -> `addDevice` -> `plugin.load`) is
  already one step: `ControlRegistry::runHandler` merges every checkpoint the call left
  (`src/core/ControlRegistry.cpp:541`, `mergeCheckpointsSince`) into the one action step
  `journalEffectLoad` pushed. Measured this session (`logs/test-probe1.log`, EXIT=0): depth 1 (add_chain)
  -> 2 (plugin.load, merged) -> one `ProjectJournal::undo()` empties the parallel chain. The earlier
  gui-1202 FALSE-POSITIVE report (`docs/qwen-fixes-2026-10/cluster-gui-1202-...4a2f1a27cf19.md`) and its
  committed `RackMenuTest::theChainAddStaysTheTopStepAcrossTheRedraw` pin the same path.
- The rack's own "Add effect" (`src/gui/EffectRackView.cpp:263-264`) called
  `controlInstantiateDevice()` directly and recorded nothing. On an empty switched-off chain the click
  therefore left ONLY the flag checkpoint from `appendEffect`: one Ctrl+Z switched the chain back off
  and left Amplifier in it - the finding's symptom verbatim. A fix for exactly this exists on an
  unmerged lane (`git merge-base --is-ancestor 7a3c250bf5 HEAD` -> not an ancestor, this session) and
  was never integrated; `src/gui/EffectRackView.cpp` on this branch has no `journalEffectLoad` call.

## Fix

The recorder now owns the flag, so one load is one Ctrl+Z on a switched-on and on a switched-off chain:

- `include/ControlStructuralSupport.h:197` - `journalEffectLoad(..., bool wasEnabledBeforeLoad)`, plus the
  new `loadDeviceAsOneStep()` declaration. `journalEffectLoad`'s undo removes the device and restores the
  flag as it was before the append; its redo re-instantiates and switches the chain on. Both closures run
  under the existing `JournalPause`, so neither pushes a checkpoint (`src/core/ControlStructuralSupport.cpp:769`).
- `loadDeviceAsOneStep()` (`src/core/ControlStructuralSupport.cpp:802`) captures the flag, pauses the
  journal for the instantiate (so `appendEffect`'s flag write is not a checkpoint of its own), then records.
- `src/gui/EffectRackView.cpp:265` - `addEffect()` uses `loadDeviceAsOneStep()`.
- Every existing caller captures the flag before its append and passes it: `plugin.load`
  (`src/core/ControlCommandsPlugin.cpp:180`), `plugin.replace`
  (`src/core/ControlCommandsTrackPresets.cpp:139`), a script's `loadEffect`
  (`src/core/ScriptDawEdit.cpp:242`). The two test callers pass the flag their fixture's chain had
  (`tests/src/core/DeviceMovesUndoTest.cpp:143` false, `tests/src/core/UndoHonestyTest.cpp:266` true).

No control command added; nothing on the audio thread (all calls are control/GUI thread; the flag write
is `setEnabledUnjournalled`, which already existed at `src/core/EffectChain.cpp:302`); saved data and
project files untouched. `ControlStructuralSupport.{cpp,h}`, the three command/script files and both core
test files are fork-owned (`tests/fork-sources.txt`); `src/gui/EffectRackView.cpp` is upstream-inherited
and already listed in `tests/upstream-modifications.txt`, so no new registration entry is needed - the
gate confirms (`logs/gate-3.log`, EXIT=0).

## Test matrix

| Path | Where |
| --- | --- |
| Normal: rack click on a fresh (empty, switched-off) chain -> one step -> one undo removes the device and restores the flag -> one redo restores both | `EffectRackAddTest::addEffectToAFreshChainIsOneUndoStep` (new) |
| Device panel / `plugin.load` into an empty parallel chain stays one step | `RackMenuTest::theChainAddStaysTheTopStepAcrossTheRedraw`, `anEmptyParallelChainHasItsOwnAddDeviceButton` (existing, green) |
| Failure: effect-load undo/redo write no checkpoint of their own | `DeviceMovesUndoTest::anEffectLoadUndoWritesNoCheckpointOfItsOwn`, `UndoHonestyTest::redoReportsLoadedEffectItCannotInstantiate` (existing, green) |
| Exhaustion / reconfiguration | no bound, limit or setting touched |
| Audio thread | untouched: no process/render code changed; flag restore is the existing unjournalled setter on the control thread |
| Supported platforms | Qt 5/6-agnostic code (`loadDeviceAsOneStep` uses only existing helpers); no Qt-6-only API |

The new case drives the real rack widget's "Add effect" button (picker answered through
`DevicePicker::setChooser`, the seam `EffectRackAddTest` already uses), asserts the journal grew by
exactly one step, then one `ProjectJournal::undo()` (the call Ctrl+Z makes) leaves the chain empty and
switched off, and one redo restores both. Deterministic: no clock, sleep, timer or thread.

## Commands (logs in the run's logs folder)

| Step | Command | EXIT |
| --- | --- | --- |
| Base family | build `DeviceMovesUndoTest RackMenuTest` (`build-1.log`); `ctest -R 'DeviceMovesUndoTest\|RackMenuTest'` (`test-1.log`) | 0, 0 |
| Probe (panel path is one step) | temporary slot in `DeviceMovesUndoTest`, run directly (`test-probe1.log`); probe reverted after | 0 |
| RED build (test in tree, no fix) | `cmake --build build --target EffectRackAddTest -j4` (`build-red1.log`) | 0 |
| RED test | `./EffectRackAddTest addEffectToAFreshChainIsOneUndoStep` (`test-red1.log`): `Actual (chain->effects().size()): 1, Expected (0)` at `EffectRackAddTest.cpp(426)` - the device stayed after one undo | 1 |
| GREEN build | `cmake --build build --target zene EffectRackAddTest DeviceMovesUndoTest UndoHonestyTest RackMenuTest -j4` (`build-green1.log`) | 0 |
| GREEN test | `ctest -R 'EffectRackAddTest\|DeviceMovesUndoTest\|UndoHonestyTest\|RackMenuTest'` (`test-green1.log`) | 0, 4/4 |
| Family | build `ScriptDawBindingTest ScriptDawRemovalUndoTest DeviceCopyTest` (`build-family1.log`); ctest (`test-family1.log`) | 0, 0 (3/3) |
| 4b: save patch | `git diff -- <8 product+caller-test files> > fix.patch` | 0 |
| 4b: revert | `git apply -R fix.patch` | 0 |
| 4b: RED build | `--target EffectRackAddTest` (`build-red4b2.log`) | 0 |
| 4b: RED test | `./EffectRackAddTest addEffectToAFreshChainIsOneUndoStep` (`test-red4b2.log`): same failure at `:426` | 1 |
| 4b: restore | `git apply fix.patch` | 0 |
| 4b: GREEN build+test | `--target zene EffectRackAddTest ...` (`build-final.log`); full family ctest (`test-final.log`): 7/7 passed | 0, 0 |
| Gate (first) | `feature_check.py <worktree>` (`gate-1.log`): FAIL `file-length ... ControlStructuralSupport.cpp (507)` - trimmed the new bodies to fit the ratchet, behaviour unchanged | 1 |
| Gate (after trim) | same (`gate-2.log`), re-confirmed after the proof-capture edit (`gate-3.log`): every gate PASS, `RESULT: PASS` | 0 |
| GUI proof | `ZENE_GUI_PROOF_DIR=<logs>/proof-shots ./EffectRackAddTest addEffectToAFreshChainIsOneUndoStep` (`test-shot2.log`): EXIT=0, screenshot written (see below) | 0 |

Final family (`test-final.log`): DeviceCopyTest, UndoHonestyTest, DeviceMovesUndoTest,
ScriptDawBindingTest, ScriptDawRemovalUndoTest, EffectRackAddTest, RackMenuTest - 7/7 passed.

## GUI proof

`logs/proof-shots/rack-one-step.png` (sha256
`ff35ea60cefe41593b9c0a30c0f8a72ae610e6db05612e8a95eb185745415cc2`), captured by the regression case itself
when `ZENE_GUI_PROOF_DIR` is set: after the click on the fresh rack's "Add effect", one undo, and one redo,
the rack shows the EFFECTS CHAIN card with the Amplifier tile (W/D and DECAY knobs, chain LED on) and the
"Add effect" button below it - the state the finding's Ctrl+Z must leave correct. The case first invokes
the product's `window.screenshot` command (`window: "active"`) and then saves the same widget render with
`QWidget::grab()`; the file on disk is that grab. An earlier capture (`test-shot1.log`) showed the main
window instead of the rack (the rack was not the active window) and was discarded for that reason.

## Self-check

1. **Fails reverted, passes with the fix.** RED EXIT=1 (`test-red4b2.log`, `Actual (chain->effects().size()): 1, Expected (0)`, `EffectRackAddTest.cpp(426)`); GREEN EXIT=0 (`test-final.log` 7/7, `test-green4b.log`).
2. **Deterministic.** No clock, sleep, timer or thread. The seam is the journal itself plus the picker's
   test chooser; the click is `QTest::mouseClick` on the real button and undo/redo are
   `ProjectJournal::undo()/redo()` directly.
3. **Cause and siblings.** The cause is the unrecorded rack append plus the append's journalled flag
   write. Checked every `journalEffectLoad` caller (`plugin.load`, `plugin.replace`, script `loadEffect` -
   all now pass the pre-append flag), the redo closure (re-switches the chain on), `journalRemovalDocument`
   (already pauses both closures and restores the flag - unchanged), and the other `appendEffect` callers
   (`ControlChainPresetSupport` stages on a muted scratch chain and re-appends under the command's own
   merged step; `ControlCommandsDocuments` builds recipes with journalling off - both left as they are).
4. **No collateral damage.** Only the journal recording of an effect load changes; a switched-on chain's
   load records the same one step as before (the flag restore is a no-op value-wise). Saved data, limits
   and replies are untouched; `plugin.load`'s irreversibility downgrade and reply shape are unchanged.
   Family run 7/7 passed (`test-final.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the defect was present on this branch (RED run
   above). The Device panel path was already one step; the rack path was not, and the proof is the RED
   failure on the real button.
6. **Realtime/undo/commands:** control/GUI thread only; nothing new allocates, locks or logs on the audio
   thread; undo stays one honest step; no control command added (the canary is unmoved).

## Other findings

- `EffectRackView::deletePlugin` / move buttons still record nothing (noted in the unmerged gui-1202 lane
  report too); outside this finding's scope.
- The unmerged lane fix `7a3c250bf5` duplicates this change; whichever integrates first, the other will
  conflict on `EffectRackView.cpp`/`ControlStructuralSupport.cpp` and should be dropped.

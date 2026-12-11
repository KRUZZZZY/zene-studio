ALREADY-FIXED

# gui-1211-session-add-the-first-device-to-an-empty-3aa183147ae4 - the Device panel parallel-chain add is one undo step on this branch

## Verdict: ALREADY-FIXED (the named workflow); the round-1 rack change is withdrawn as out of scope

Round 1 fixed a different workflow - the effect rack's own "Add effect"
(`src/gui/EffectRackView.cpp:265`) - which the reviewer correctly sent back as out of scope for this
finding, whose button is the Device panel's parallel-chain "Add device..." (`src/gui/shell/DevicePanel.cpp:405`,
connected to `addDevice(m_channel, c)` at `:405`, which runs `plugin.load` at `:190`). Round 2 removes
every round-1 product hunk (`git apply -R` of the `4f63319200` product patch, `fix-round1.patch` in the
run logs) and the round-1 rack test, and verifies the named workflow on the branch base. The named
workflow passes with no product change at all, including the post-undo visible state.

## Code evidence (file:line, read this session on the base)

- The finding's button: `src/gui/shell/DevicePanel.cpp:405` (`connect(button, &QToolButton::clicked, ... addDevice(m_channel, c))`, button created only while the chain is empty at `:394`), and
  `DevicePanel::addDevice` at `:181-190` runs the registered command `plugin.load` with `{target, device, chain}`
  through `runCommand` - "The same plugin.load the socket takes, one undo step" (`:189`).
- The one step: `plugin.load`'s effect half appends via `controlInstantiateDevice`
  (`src/core/ControlCommandsPlugin.cpp:165`, which `appendEffect`s at `src/core/ControlDeviceHosted.cpp:220`)
  and then records `control::journalEffectLoad(chain, effect, entry, index)`
  (`src/core/ControlCommandsPlugin.cpp:176` -> `src/core/ControlStructuralSupport.cpp:769`), pushing ONE
  action step through `addUndoStep` -> `ProjectJournal::addJournalAction` (`src/core/ProjectJournal.cpp:314`).
- Why Luna's flag checkpoint is not a second step here: `appendEffect()`'s `m_enabledModel.setValue(true)`
  (`src/core/EffectChain.cpp:293`) does push a checkpoint, but `ControlRegistry::runHandler` merges every
  checkpoint the call left into the one step before returning
  (`src/core/ControlRegistry.cpp:541`, `mergeCheckpointsSince(serialBefore)`), so one `plugin.load` call
  leaves exactly one undo step whose undo restores the flag and removes the device. (Outside a command
  frame there is no merge - which is why the rack path needed its own recorder; that path is out of scope
  here, see Other findings.)
- The undo that runs it: `ProjectJournal::undo()` (`src/core/ProjectJournal.cpp:136`), the call
  `MainWindow::undo()` makes for Ctrl+Z.

## Verification on the base (round-1 product hunks reversed)

| Step | Command | EXIT (log) |
| --- | --- | --- |
| Base build | `cmake --build build --target RackMenuTest EffectRackAddTest -j4` | 0 (`build-base1.log`) |
| **Named workflow, no product change** | `ctest -R '^RackMenuTest$' --output-on-failure` (from `build/tests`) | **0** (`test-base-rack.log`) - includes `theChainAddStaysTheTopStepAcrossTheRedraw` (click the real chain-1 button, redraw, one undo, chain empty) and `anEmptyParallelChainHasItsOwnAddDeviceButton` |
| Round-1 rack test on base (control) | `./EffectRackAddTest addEffectToAFreshChainIsOneUndoStep` | 1 (`test-base-effectrack.log`): `Actual (chain->effects().size()): 1, Expected (0)` at `:426` - the rack defect is real but separate, so its fix and test are withdrawn from this unit |
| New probe case (this round) | `ctest -R '^RackMenuTest$'` after adding `thePanelParallelChainAddIsOneUndoStep` | 0 (`test-3.log`): click the panel's own chain-1 button, device in chain 1 and its heading button gone (visible count 1), ONE undo, chain empty and BOTH visible heading buttons back (count 2) |
| Family after withdrawal | `ctest -R 'RackMenuTest\|EffectRackAddTest\|DeviceMovesUndoTest\|UndoHonestyTest'` | 0, 4/4 (`test-5.log`) |
| Gate | `feature_check.py <worktree>` | 0, `RESULT: PASS` (`gate-1.log`) |

The first run of the new probe case failed on my own assertion (`test-2.log`, EXIT=8): I counted all
`deviceAddToChain` buttons, including a replaced button the panel keeps hidden until its next
`deleteLater` sweep. The assertion now counts visible buttons only, which is what the finding describes
("the Add device button disappears" / reappears). No product code changed for that.

## GUI proof (post-undo visible state)

`logs/proof-shots/devicepanel-parallel-after-undo.png` (sha256
`57a6a37f567597c263a67369d48a4e508f451119382fe291618ec8c7d352b714`), captured by
`thePanelParallelChainAddIsOneUndoStep` itself (driver:
`ZENE_GUI_PROOF_DIR=<logs>/proof-shots ./RackMenuTest thePanelParallelChainAddIsOneUndoStep`, EXIT=0,
`test-shot2.log`). The image shows the Device panel after the click and ONE undo: "Mixer ch-3 -
Channel 1", then "Parallel chain 1" with its "Add device..." button and "Parallel chain 2" with its
"Add device..." button - no device card, both empty-chain buttons visible. It is captured in the
post-undo state (no redo follows it); the round-1 capture, taken after a redo with the device present
on the wrong widget, is discarded. `window.screenshot` refuses in this headless test ("requires an
interface: this instance has no main window", `test-shot.log`), so the case saves the panel widget's
own `grab()` - the same render the round-1 rack shot used.

## What this round changed

- Reverted all round-1 product hunks: `include/ControlStructuralSupport.h`,
  `src/core/ControlStructuralSupport.cpp`, `src/core/ControlCommandsPlugin.cpp`,
  `src/core/ControlCommandsTrackPresets.cpp`, `src/core/ScriptDawEdit.cpp`,
  `src/gui/EffectRackView.cpp`, and the two one-line test-caller updates in
  `tests/src/core/DeviceMovesUndoTest.cpp` / `tests/src/core/UndoHonestyTest.cpp`. After the revert the
  net change in those files against the branch base is empty.
- Removed the round-1 `EffectRackAddTest::addEffectToAFreshChainIsOneUndoStep` case and its
  `ProjectJournal.h` include (restored to the pre-round-1 file).
- Added `RackMenuTest::thePanelParallelChainAddIsOneUndoStep` (the finding's workflow through the real
  panel button, including the post-undo visible button state and the proof capture above). It passes on
  the base and with the product change absent - it is a probe of present behaviour, not a red/green pair,
  and none is claimed: there is no net product change in this round to revert.
- This report replaces the round-1 FIXED report.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it."** There is no net
   product change in this round, so no red/green pair exists and none is invented. The verdict is
   ALREADY-FIXED: the evidence is that the named workflow passes with the round-1 product hunks reversed
   (`test-base-rack.log` EXIT=0, and `test-3.log`/`test-5.log` EXIT=0 after the withdrawal). The round-1
   rack test does fail on the base (`test-base-effectrack.log` EXIT=1) and pass with its fix, but that
   defect is a separate workflow and is reported under Other findings, not fixed here.
2. **Deterministic.** No clock, sleep, timer or thread. The seam is the journal itself plus the picker's
   test chooser (`DevicePicker::setChooser`, the existing `PanelFixture` seam): the panel's real button
   is clicked, the redraw is driven by `processEvents()` + `rebuild()` (the panel's own 0 ms timer call),
   and undo is `ProjectJournal::undo()` directly.
3. **Cause and siblings.** No fix is applied. Every caller/sibling of the named path was checked instead:
   the panel button -> `plugin.load` (`DevicePanel.cpp:405`, `:190`); `plugin.load`'s recorder and the
   registry merge that folds the flag checkpoint into the same step (`ControlCommandsPlugin.cpp:176`,
   `ControlRegistry.cpp:541`); the sibling panel button (chain's own "Add device" -> same command);
   `journalRemovalDocument` (already pauses and restores the flag). All left unchanged.
4. **No collateral damage.** The only net repository changes are the revert commits' removal of round-1
   hunks (restoring base behaviour exactly), one new test case, and this report. No saved data, limits or
   checks touched; family 4/4 passed (`test-5.log`).
5. **ALREADY-FIXED evidence.** `DevicePanel.cpp:405` and `:190` (the button runs `plugin.load`),
   `ControlCommandsPlugin.cpp:176` (the recorded step), `ControlRegistry.cpp:541` (the merge that makes
   the flag write part of that step), plus the base-green runs above (`test-base-rack.log` EXIT=0).
6. **Realtime/undo/commands:** no product code changed; no control command added; undo behaviour is the
   base behaviour, verified one-step above.

## Other findings

- The rack's own "Add effect" (`src/gui/EffectRackView.cpp:264`) still records nothing on this branch:
  on an empty switched-off chain one Ctrl+Z reverses only the flag checkpoint and leaves the device
  (measured: `test-base-effectrack.log` EXIT=1). That is a real defect in a sibling workflow; the
  round-1 fix for it (record the device and the flag as one step) is sound but out of scope for this
  finding, so it should be re-filed under its own cluster rather than carried here.
- `window.screenshot` refuses without a main window, so headless panel tests capture with `grab()`
  instead; noted for future GUI-proof work.

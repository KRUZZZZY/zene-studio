FALSE-POSITIVE

# Cluster gui-1202-session-add-the-first-device-to-an-empty: "Ctrl+Z leaves the newly added parallel-chain effect in place"

Finding: `src/core/ProjectJournal.cpp:317`, tier `gui:needs_context`. The sweep (050/m0-train-60,
`b-rack-empty-parallel-chain-add`) added a parallel chain on the master channel, added the built-in Amplifier
from that chain's "Add device..." button on the Device panel, pressed Ctrl+Z, and saw the Amplifier stay
(`chunk-07/shot-27.png` before the key and `chunk-07/shot-28.png` after show the same device card under
"Parallel chain 1"/"Insert on ch-1"). Luna's stated root cause: "the effect load depends on an action-only
journal record, but addJournalAction silently drops that record when journalling is off; plugin.load can still
report itself reversible".

Verdict on this branch: **FALSE-POSITIVE**. The flow the finding describes records exactly one action step,
the panel's redraw records nothing, and one undo runs that step and takes the device out of the chain - driven
here through the Device panel's own button. The stated root cause does not hold either: a handler that claims
a journal inverse but left no step is already recorded as `reversible: false`
(`src/core/ControlRegistry.cpp:649-668`, the new-p14-81 rule), and `plugin.load`'s transaction is that shape
(its `inverse` carries no `applies`, so it is treated as `journal` at `:661`). No code path in the tree leaves
journalling off: see the list under "read this session".

What I could not establish: the sweep instance's journalling state. Its `zene log` is empty and its
screenshots show only the outcome, so I cannot say what was different in that process. What I can show is that
the product path is correct here, and that the one state in which the effect could not be taken back (a journal
that is not recording) is already reported honestly rather than claimed as reversible.

## Code evidence (file:line, read this session)

- The empty parallel chain's heading carries the button and runs `plugin.load` with its chain:
  `src/gui/shell/DevicePanel.cpp:392-408` (`deviceAddToChain`, connect at `:405`), `DevicePanel.cpp:181-194`
  (`addDevice` -> `runCommand(CommandCall{"plugin.load", {target, device, chain}})`, the same call the socket
  takes). The whole control sequence of the finding is one registered command, not a hand-rolled edit.
- The step: `src/core/ControlStructuralSupport.cpp:769-787` (`journalEffectLoad`) ->
  `src/core/ControlReversibility.cpp:147-152` (`addUndoStep`) -> `src/core/ProjectJournal.cpp:314-327`
  (`addJournalAction`), whose guard is the line the finding names (`:317`). One action step, pushed while the
  journal is recording.
- The undo that runs it: `src/core/ProjectJournal.cpp:136-175` (`undo()` pops the step and runs its recorded
  actions in reverse push order). Ctrl+Z is that call: `src/gui/MainWindow.cpp:1738-1741`
  (`void MainWindow::undo() { Engine::projectJournal()->undo(); }`), the action at `MainWindow.cpp:417-427`
  (declares `control.undo`, `Qt::ApplicationShortcut`), and its enabled state follows the journal's stacks
  (`MainWindow.cpp:519-530`).
- The honest record when nothing was recorded: `src/core/ControlRegistry.cpp:649-668`. A journal inverse with
  `step == 0` is rewritten to `reversible: false` with "no journal step was recorded for this inverse, so
  unwinding the journal now would take back an OLDER edit". The sibling contract is pinned by
  `tests/src/core/UndoHonestyStateTest.cpp:344-380` and `:387-441` (new-p14-81), and by
  `src/core/ControlReversibility.cpp:174` (`addStructuralUndoStep` answers "recorded" only when it was).
- Journalling is restored, not leaked: `src/core/Song.cpp:2402` re-enables it at the end of every load (and
  `:2161` on the refused-load branch), `Song.cpp:1776`/`:1937` restore what `clearProject()` found,
  `src/core/ImportFilter.cpp:95-102` and `src/core/ControlStructuralSupport.cpp:655-673` (`JournalPause`) are
  scope guards, `src/core/PresetPreviewPlayHandle.cpp:131-189` restores its flag on the one path it changes,
  and `stopAllJournalling()` is teardown only (`src/core/Engine.cpp:99`). In a real process started over the
  control socket, a fresh `rack.add_chain` pushes a step and one `control.undo` removes it
  (`logs/repro-2.log`, EXIT=0).

## Regression test added (committed, green)

`tests/src/gui/RackMenuTest.cpp`: `theChainAddStaysTheTopStepAcrossTheRedraw`. A fresh channel with two empty
parallel chains, the real chain-1 "Add device..." button clicked, the device lands on chain 1 (one new top
step), the panel's queued redraw runs (`processEvents()` + `rebuild()`) and the journal's top serial is
unchanged, then ONE `Engine::projectJournal()->undo()` - the call Ctrl+Z makes - and chain 1 is empty. It also
asserts that the load really pushed a step (`loaded != before`), so it cannot pass by proving nothing. No skip:
if the host cannot drive the button it fails loudly.

## The Ctrl+Z key path: a session probe (not committed, and why)

I also drove the key itself in the real window with a MainWindowTest case
(`ctrlZRemovesADeviceFromAParallelChain`): a device recorded on a created channel's parallel chain exactly as
`plugin.load`'s `chain` field records it, the panel redrawn, then Edit > Undo's own shortcut pressed at the
focused widget with the main window active. It passes (`logs/test-9.log`: whole suite EXIT=0, 18 passed;
`logs/test-4.log` and `logs/test-5.log`: standalone EXIT=0), and it proved two useful things:

- The key reaches `MainWindow::undo()` and the journal: the device leaves the chain.
- Its first run inside the full suite FAILED (`logs/test-6.log`, EXIT=8) because another test had left the
  application with no active window (`logs/test-8.log`: `active=none`, `mainActive=0`) and a Qt application
  shortcut only fires for the active window. With the window activated and asserted, the suite passes. That is
  a fixture property, not a product change - and it is exactly the shape of environment that can swallow a key
  press without any product defect.

It is not committed: `tests/src/gui/MainWindowTest.cpp` is at the file-length ratchet's ceiling (493 code lines
of 500; the case took it to 526, which the pre-submit gate reported as
`REGRESSION: new file over 500 lines: tests/src/gui/MainWindowTest.cpp (526)`, `logs/submit-1.log`), and a new
test file needs a new CMake target, which this lane's build tree refuses to configure
(`cmake -S . -B build` -> `bunny-guard: configuring is the parent's job`, `logs/configure-1.log`, EXIT=97). The
committed RackMenuTest case covers the same journal step through the same button; the key-to-action link is
already covered by `MainWindowTest::ctrlZUndoesAProgressionWrittenFromItsPanel`, which presses the same
action's shortcut.

## Test matrix

| Path | Where |
| --- | --- |
| Normal: chain button -> one step -> one undo | `RackMenuTest::theChainAddStaysTheTopStepAcrossTheRedraw` (committed) |
| Redraw is not an edit (no step after the load) | asserted in the same test (`topStepSerial()`), and in the session probe |
| Key path: Ctrl+Z -> Edit > Undo -> journal -> device gone | session probe (logs above); key-to-action link pinned by the existing progression case |
| No step recorded (journalling off) | existing `UndoHonestyStateTest::aJournalInverseWithoutARecordedStepIsNotReportedAsReversible` |
| Exhaustion / reconfiguration | not treated: no bound, limit or setting is touched (tests only) |
| Audio thread | not touched: tests only, no product file changed |
| Supported platforms | Qt 5/6-agnostic test code; the committed case only uses the existing `PanelFixture` and the journal API |

## Commands and exit codes (this session; logs in the run's `logs/`)

Build (worktree, `build/`):
- `cmake --build build --target RackMenuTest -j4` -> EXIT=0 (`build-1.log`, `build-9.log`)
- `cmake --build build --target MainWindowTest RackMenuTest -j4` -> EXIT=0 (`build-2.log`)
- `cmake --build build --target MainWindowTest -j4` -> EXIT=0 (`build-3.log` ... `build-7.log`)
- `cmake -S . -B build` -> EXIT=97 (refused: `configure-1.log`)

Tests (from `build/tests`):
- `ctest -R RackMenuTest --output-on-failure` -> EXIT=0 (`test-1.log`, `test-11.log`); `./RackMenuTest
  theChainAddStaysTheTopStepAcrossTheRedraw` -> EXIT=0 (`test-2.log`)
- The session probe: `./MainWindowTest ctrlZRemovesADeviceFromAParallelChain` -> EXIT=0 standalone
  (`test-4.log`, `test-5.log`); `./MainWindowTest` -> EXIT=0, 18 passed (`test-9.log`);
  `ctest -R 'RackMenuTest|MainWindowTest'` -> EXIT=8 (`test-6.log`) before the active-window fix, EXIT=0
  (`test-10.log`) after it
- A discarded first probe attempt: `./MainWindowTest ctrlZRemovesADeviceAddedFromTheParallelChainsButton` ->
  EXIT=1 (`test-3.log`, that host scans 0 plug-in files, so the real picker device could not be loaded)

Real binary over the control socket (`tests/control_socket_harness.py`):
- `python3 logs/repro-1.py build/zene` -> EXIT=1 (`repro-1.log`): no `ladspaeffect` host module without
  `LMMS_PLUGIN_DIR` (which the rules forbid setting), so `plugin.load` is refused; kept for the record
- `python3 logs/repro-2.py build/zene` -> EXIT=0 (`repro-2.log`): `rack.add_chain` pushes a step
  (`can_undo: true`) and `control.undo` removes it (`chain_count` 2 -> 1)

Gate:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0
  (`gate-3.log`: every gate PASS, `RESULT: PASS`; the pre-submit run over the same tree reported the same
  verdict, `submit-2.log`, and the earlier tree with the second case is `submit-1.log`)

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is no product
  change: the verdict is FALSE-POSITIVE, so there is no red/green pair to claim and none is invented. The
  committed test is a probe of the product's present behaviour, and it asserts that the load pushed a step
  before it asserts the undo removed the device, so it cannot pass vacuously (`test-11.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the engine's own journal: the test
  compares `topStepSerial()` before the load, after it, and after the panel's redraw, and drives the redraw
  with `QCoreApplication::processEvents()` plus `rebuild()` (the call the panel's 0 ms timer makes), not with a
  wait. The device is the first catalogue effect, chosen by `plugin.list`, so no timing decides what is loaded.
- **The fix is at the cause and complete: no fix.** Every caller and sibling of the mechanism was checked
  instead: `journalEffectLoad`'s three callers (`plugin.load`, `plugin.replace`, a script's `loadEffect`) all
  claim through the registry, which downgrades a claim with no step (`ControlRegistry.cpp:649-668`); the
  structural helpers already answer "recorded" (`ControlReversibility.cpp:174`,
  `journalTrackRemoval`, `journalChainRemoval`) and their contract is pinned by `UndoHonestyStateTest`.
- **No collateral damage.** No product file changed; nothing that reads old projects, limits or settings was
  touched. The only repository change is one test case in an existing fork test file (and this report).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) that shows it."** The evidence is
  in "Code evidence": the button runs `plugin.load` with a chain (`DevicePanel.cpp:405`, `:181-194`), the step
  is recorded (`ControlStructuralSupport.cpp:769-787` -> `ProjectJournal.cpp:314-327`), the key runs it
  (`MainWindow.cpp:1738-1741` -> `ProjectJournal.cpp:136-175`), and the no-step case is already honest
  (`ControlRegistry.cpp:649-668`). The committed test drives the first two end to end.

## Other findings

- `Song::loadProject`'s refused-load branch restores journalling with `setJournalling(true)`
  (`src/core/Song.cpp:2161`) instead of the state it found (which `clearProject()` at `:1937` does correctly).
  A load refused while the journal was deliberately off would switch it on. Outside this finding's scope.
- A Qt application shortcut does not fire when the application has no active window (observed in the probe:
  `active=none`). Any GUI test that presses Ctrl+Z after a dialog must activate its window first.
- This lane's build tree refuses `cmake -S . -B build` (`bunny-guard`), so a new test target cannot be added
  from a bug lane; a case that does not fit an existing test file has nowhere to go. Noted for the harness
  owners.

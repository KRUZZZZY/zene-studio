FALSE-POSITIVE

# Cluster gui-1202-session-add-the-first-device-to-an-empty: "Ctrl+Z leaves the newly added parallel-chain effect in place"

Finding: `src/core/ProjectJournal.cpp:317`, tier `gui:needs_context`. The sweep (050/m0-train-60,
`b-rack-empty-parallel-chain-add`) added a parallel chain on the master channel, added the built-in Amplifier
from that chain's "Add device..." button on the Device panel, pressed Ctrl+Z, and saw the Amplifier stay
(`chunk-07/shot-27.png` before the key, `chunk-07/shot-28.png` after: identical device card under
"Parallel chain 1"/"Insert on ch-1"). Luna's stated root cause: "the effect load depends on an action-only
journal record, but addJournalAction silently drops that record when journalling is off; plugin.load can still
report itself reversible".

Verdict on this branch: **FALSE-POSITIVE**. The flow the finding describes records exactly one action step,
one undo runs that step, and the device leaves the chain - driven here through the real window, the real
button and the real Ctrl+Z key. And the stated root cause does not hold: a handler that claims a journal
inverse but left no step is already recorded as `reversible: false` (`ControlRegistry.cpp:649-668`, the
new-p14-81 rule), and `plugin.load`'s transaction is that shape (no `inverse.applies`, so it defaults to
`journal`). Nothing in the tree leaves journalling off: every writer restores it (see "what I read" below).

## Code evidence (file:line, read this session)

- The Device panel's empty-chain heading carries the button and runs `plugin.load` with its chain:
  `src/gui/shell/DevicePanel.cpp:392-408` (`deviceAddToChain`, connect at `:405`),
  `DevicePanel.cpp:181-194` (`addDevice` -> `runCommand(CommandCall{"plugin.load", {target, device, chain}})`,
  the same call the socket takes).
- `plugin.load` records the inverse and claims it: `src/core/ControlCommandsPlugin.cpp:159-206`
  (`loadEffect`), call at `:176`, `transaction.insert("reversible", true)` at `:198`; the mechanism names the
  recorded step.
- The step itself: `src/core/ControlStructuralSupport.cpp:769-787` (`journalEffectLoad`) ->
  `src/core/ControlReversibility.cpp:147-152` (`addUndoStep`) -> `src/core/ProjectJournal.cpp:314-327`
  (`addJournalAction`), whose guard is the line the finding names (`:317`). With the journal recording, the
  step is pushed; when it is not, nothing is pushed - and the record is downgraded (next point).
- The claim is already made honest when no step exists: `src/core/ControlRegistry.cpp:649-668`. A journal
  inverse with `step == 0` is rewritten to `reversible: false` with "no journal step was recorded for this
  inverse, so unwinding the journal now would take back an OLDER edit". `plugin.load`'s inverse carries no
  `applies`, so it is treated as `journal` (`:661`) and is downgraded. The sibling contract is pinned by
  `tests/src/core/UndoHonestyStateTest.cpp:344-380` and `:387-441` (new-p14-81).
- The key runs the same step: `src/gui/MainWindow.cpp:417-427` (the Edit > Undo action declares
  `control.undo`, `Qt::ApplicationShortcut`), `MainWindow.cpp:1738-1741`
  (`void MainWindow::undo() { Engine::projectJournal()->undo(); }`), `MainWindow.cpp:519-530` (the action's
  enabled state follows the journal's stacks), `src/core/ProjectJournal.cpp:136-175` (`undo()` pops the step
  and runs its recorded actions).
- Journalling is not left off by anything a session does: `src/core/Song.cpp:2402` re-enables it at the end
  of every load (and `:2161`-`:2162` on the refused-load branch), `Song.cpp:1776`/`:1937` restore what
  `clearProject()` found, `src/core/ImportFilter.cpp:95-102` and
  `src/core/ControlStructuralSupport.cpp:655-673` (`JournalPause`) are scope guards, and
  `src/core/PresetPreviewPlayHandle.cpp:131-189` restores its flag on the one path it changes. In a real
  process started over the control socket, a fresh `rack.add_chain` pushes a step and one `control.undo`
  removes it (`logs/repro-2.log`).

## Regression tests added (both pass on this branch)

- `tests/src/gui/RackMenuTest.cpp`: `theChainAddStaysTheTopStepAcrossTheRedraw`. A fresh channel with two
  empty parallel chains, the real chain-1 "Add device..." button clicked, the device lands on chain 1, the
  panel's queued redraw runs (`processEvents()` + `rebuild()`) - the journal's top serial is unchanged, so the
  redraw is not an edit - then ONE `Engine::projectJournal()->undo()` (what Ctrl+Z calls) and chain 1 is
  empty.
- `tests/src/gui/MainWindowTest.cpp`: `ctrlZRemovesADeviceFromAParallelChain`. In the real window with the
  Devices panel open, a device is recorded on a created channel's parallel chain exactly as `plugin.load`'s
  `chain` field records it (`control::journalEffectLoad`; the display-less GUI host scans no plug-in module,
  so the device is a local `Effect`), the panel redraws, and the Edit > Undo action's own shortcut is pressed
  at the focused widget - as a real key press is - with the main window active; the device leaves the chain.
  Both tests assert that the redraw recorded nothing (`topStepSerial()` before/after).

Neither test has a skip. Both fail loudly (`QVERIFY2`) if the host cannot drive the flow.

## What I could not establish, and how the two tests were made honest

- The sweep instance's journalling state. Its `zene log` is empty and its screenshots show only the outcome,
  so I cannot say what was different in that process. What I can say is that the product path is correct here
  and that no code path leaves the journal off.
- One honest test artefact, kept in the record: the first run of the MainWindowTest case FAILED inside the
  full suite (`logs/test-6.log`, EXIT=8) while passing alone (`logs/test-4.log`, EXIT=0). The diagnosis
  (`logs/test-8.log`: `focus=lmms::gui::MainWindow active=none mainActive=0`) is that another test had left
  no active window, and Qt delivers an application shortcut only to the active window. A person pressing
  Ctrl+Z is in an active window; the test now activates it and asserts it (`isActiveWindow()`), and the whole
  suite passes (`logs/test-9.log`, `logs/test-10.log`). This is a fixture gap in the new test, not a product
  change, and it is the same class of environment effect that could explain a dropped key in the sweep.
- A discarded first attempt (`logs/test-3.log`, EXIT=1) tried to drive the real picker device through
  `plugin.load` in `MainWindowTest`; that host scans 0 plug-in files ("plugin.load refused: the LADSPA host
  plugin 'ladspaeffect' is not in this build"), which is why the device there is a local effect and the real
  button is driven in `RackMenuTest` (whose host does scan the modules).

## Test matrix

| Path | Where |
| --- | --- |
| Normal: chain button -> one step -> one undo | `RackMenuTest::theChainAddStaysTheTopStepAcrossTheRedraw` |
| Normal through the key: Ctrl+Z removes a parallel-chain device | `MainWindowTest::ctrlZRemovesADeviceFromAParallelChain` |
| Redraw is not an edit (no step pushed after the load) | asserted in both tests (`topStepSerial()`) |
| No step recorded (journalling off) | not driven by a test: the record's honest `reversible:false` is pinned by `UndoHonestyStateTest::aJournalInverseWithoutARecordedStepIsNotReportedAsReversible` (existing) |
| Exhaustion / reconfiguration | not treated: no bound, limit or configuration is touched (tests only) |
| Audio thread | not touched: tests only; no product file changed |
| Supported platforms | tests use Qt 5/6-agnostic API and the existing test harness; the local effect is a plain `Effect`, no plug-in module is needed for the key test |

## Commands and exit codes (this session, logs in the run's `logs/`)

Build (worktree, `build/`):
- `cmake --build build --target RackMenuTest -j4` -> EXIT=0 (`build-1.log`)
- `cmake --build build --target MainWindowTest RackMenuTest -j4` -> EXIT=0 (`build-2.log`)
- `cmake --build build --target MainWindowTest -j4` -> EXIT=0 (`build-3.log`, `build-4.log`, `build-5.log`,
  `build-6.log`, `build-7.log`)

Tests (from `build/tests`):
- `ctest -R RackMenuTest --output-on-failure` -> EXIT=0 (`test-1.log`)
- `./RackMenuTest theChainAddStaysTheTopStepAcrossTheRedraw` -> EXIT=0 (`test-2.log`, `PASS`)
- `./MainWindowTest ctrlZRemovesADeviceAddedFromTheParallelChainsButton` -> EXIT=1 (`test-3.log`, discarded
  attempt: no plug-in module in that host)
- `./MainWindowTest ctrlZRemovesADeviceFromAParallelChain` -> EXIT=0 standalone (`test-4.log`, `test-5.log`)
- `ctest -R 'RackMenuTest|MainWindowTest' --output-on-failure` -> EXIT=8 (`test-6.log`: the new case failed in
  the suite, active-window gap), then EXIT=1 with the diagnosis (`test-7.log`, `test-8.log`)
- `./MainWindowTest` (whole suite) -> EXIT=0, 18 passed (`test-9.log`)
- `ctest -R 'RackMenuTest|MainWindowTest' --output-on-failure` -> EXIT=0, 2/2 passed (`test-10.log`)

Reproduction attempts against the real binary (control socket, `tests/control_socket_harness.py`):
- `python3 logs/repro-1.py build/zene` -> EXIT=1 (`repro-1.log`): this build's plugin directory holds no
  `ladspaeffect` host module (no `LMMS_PLUGIN_DIR` set, as the rules require), so `plugin.load` is refused;
  the run is kept for the record.
- `python3 logs/repro-2.py build/zene` -> EXIT=0 (`repro-2.log`): a fresh real instance records `rack.add_chain`
  (`can_undo: true`) and `control.undo` removes it (`chain_count` 2 -> 1, `undone_command: rack.add_chain`), so
  journalling is on after startup and one undo runs the step it recorded.

Gate:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0
  (`gate-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length all PASS; `RESULT: PASS`).

## Self-check

- Proof manifest: `logs/proof.json` names the two tests as `test` artifacts (green EXIT 0) and the
  code references above (`ControlRegistry.cpp:649-668` for the honest record,
  `ControlStructuralSupport.cpp:769-787` + `ProjectJournal.cpp:136-175` for the step and its undo). No
  `regression-test` artifact: there is no product change, so there is no red/green pair to claim.
- No product file changed: the commit holds the two test files and this report only, so no registration entry,
  no undo/command change and no GUI entry point changed (no screenshot is owed; the sweep's own
  `chunk-07/shot-27.png`/`shot-28.png` are outside this repository and are cited as the finding's evidence,
  not as mine).

## Other findings

- `Song::loadProject`'s refused-load branch restores journalling with `setJournalling(true)`
  (`src/core/Song.cpp:2161`) instead of the state it found (`clearProject()` at `:1937` got this right). A
  load refused while the journal was deliberately off would switch it on. Not touched here: outside this
  finding's scope.
- A Qt application shortcut does not fire when the application has no active window (observed in the suite:
  `active=none`). Any GUI test that presses Ctrl+Z after a dialog must activate its window first; the new
  test asserts this instead of relying on it.
- `tests/src/gui/RackMenuTest.cpp` is not listed in `tests/fork-sources.txt` although it is a fork test (the
  registration gate passes, so it is not required for a change to it); worth a look by the lane that owns the
  list.

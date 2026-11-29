FALSE-POSITIVE

# gui-1129-session-view-midi-controller-reconnect: the Edit item is the interface, not a broken dialog

The finding reads the sweep's observation (a checkable Edit entry that shows no counts on an empty session)
as a defect: "MIDI Controller Reconnect is a status checkbox, not a dialog". The product's interface for this
feature is exactly that checkable Edit entry, and its text carries the counts the finding asks for — "(N bound,
M live, K lost)" — re-read from `midi.reconnect_status` every time the menu opens. No dialog exists or is
specified anywhere in the repository; the sweep's `expected` line is the sweep's own generated description of
what it thought the control should be, and its own triage had already scored the row `"real":false`
(`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-55/triage-0.md`, line 4).

## The evidence, file:line

1. **The interface is specified as a menu item.** `include/MidiReconnectAction.h:39-43`: "a checkable item
   added to `@a menu` that arms and disarms re-connection (`midi.reconnect_arm`) and, each time the menu
   opens, re-reads `midi.reconnect_status` into its text - how many ports are bound, live and lost - so a
   controller that went away shows as lost without a socket client."
2. **The counts are the item's text.** `src/gui/MidiReconnectAction.cpp:51-57` builds
   "MIDI Controller Reconnect (%1 bound, %2 live, %3 lost)"; `src/gui/MidiReconnectAction.cpp:66-70` re-reads
   the status after a toggle and on `QMenu::aboutToShow`, so the label is current whenever the user looks.
3. **Plain text at zero assignments hides nothing.** `src/gui/MidiReconnectAction.cpp:54` returns the plain
   label only when `assignment_count == 0`. `liveCount()`/`lostCount()` count over the same assignment list
   (`src/core/midi/MidiReconnect.cpp:257-276`), so `live + lost <= assignment_count`: with nothing bound,
   bound, live and lost are all zero and there is no number to withhold. The sweep ran a project with no
   controller bound — its capture shows the item unchecked with no counts
   (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-55/chunk-04/shot-4.png`).
4. **It is the shipping entry point, and the only one.** `src/gui/MainWindow.cpp:434` adds it to the Edit menu
   (`// Controller re-connection (midi.reconnect_*): armed state and what it holds, re-read on open.`); there is
   no second caller and no dialog class for reconnect anywhere in the tree.
5. **The intended contract is written down.** `docs/KNOWN-LIMITATIONS.md:2415-2419` (updated 2026-09-30 with
   the menu item): "**Edit ▸ MIDI Controller Reconnect** arms and disarms it (`midi.reconnect_arm`) and names
   what it holds - "(N bound, M live, K lost)" from `midi.reconnect_status` - each time the menu opens
   (`MidiReconnectActionTest`). Binding a port (`midi.reconnect_set`) is still socket-only."
6. **It was a deliberate deliverable.** Commit `71e2ffdd2a` "ui (M3): Edit > MIDI Controller Reconnect - arm
   it, and see what it holds" introduced `src/gui/MidiReconnectAction.cpp`, the header, the MainWindow call,
   `MidiReconnectActionTest`, the registries and the KNOWN-LIMITATIONS record in one commit.
7. **Both halves are pinned by the existing test.** `tests/src/gui/MidiReconnectActionTest.cpp:75-93`:
   `theTextNamesWhatIsBound()` asserts the plain label for `assignment_count == 0` and
   "MIDI Controller Reconnect (3 bound, 2 live, 1 lost)" for 3/2/1; `theItemArmsAndDisarms()` triggers the real
   action and checks `midi.reconnect_status`'s `enabled` follows it. Both passed this session (log `test-1.log`).

What the sweep saw is therefore the designed behaviour on a session with no bindings: a checkable item that
arms re-connection, with the counts appearing as soon as a controller is bound. Nothing is missing, disabled or
stale.

## Commands, with exit codes, run this session

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-view-midi-controller-reconnect-s-34b5e30a245f.r1/logs/`.
Builds and tests were run in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1129-session-view-midi-controller-reconnect-s-34b5e30a245f`;
ctest was run from `build/tests`.

| Step | Command | Result |
| --- | --- | --- |
| Build the GUI test and the product binary | `cmake --build build --target zene MidiReconnectActionTest -j4 > logs/build-1.log 2>&1` | EXIT=0; log ends "Built target MidiReconnectActionTest" |
| Run the area's own test, verbose | `ctest -R '^MidiReconnectActionTest$' -V > logs/test-1.log 2>&1` | EXIT=0; `1/1 Test #614: MidiReconnectActionTest ... Passed`; `Totals: 5 passed, 0 failed, 0 skipped`; `theTextNamesWhatIsBound()`, `theItemArmsAndDisarms()` PASS |
| Build the rest of the command family | `cmake --build build --target MidiReconnectTest ControlMidiReconnectSharedTest -j4 > logs/build-2.log 2>&1` | EXIT=0; "Built target ControlMidiReconnectSharedTest" |
| Run the whole reconnect family | `ctest -R 'MidiReconnect\|ControlMidiReconnect' --output-on-failure > logs/test-2.log 2>&1` | EXIT=0; `100% tests passed out of 4` (ControlMidiReconnectSharedTest, MidiReconnectTest, MidiReconnectActionTest passed; `ControlMidiReconnect` skipped — a pre-existing skip in that socket test, not mine) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | EXIT=0; every row PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`: "no new item in your files"); `RESULT: PASS` |

`git diff` is empty for product code: the only file this job adds is this report, so there is no product change
to revert and no RED/GREEN pair to record (procedure steps 3, 4 and 4b do not apply to a FALSE-POSITIVE
verdict). The behaviour the finding points at is covered by an existing regression test, which I ran rather
than re-wrote: `MidiReconnectActionTest`, 5 passed, EXIT=0.

## Scope check (callers and siblings)

- Only caller of `addMidiReconnectAction`: `src/gui/MainWindow.cpp:434`. No second path into it.
- The status source is `midi.reconnect_status` alone (`src/core/ControlCommandsMidiReconnect.cpp:182-185`),
  read-only and unchanged; its `live_count`/`lost_count` come from the same assignment list.
- Sibling Edit-menu items built the same way (arm + inline status, re-read on open): `addMpeInputAction` and
  `addMidiClockMenu`, both added just above/below at `src/gui/MainWindow.cpp:432-435`. Consistent by
  construction; nothing to change.
- No control command was added or altered, so the `ControlCommandsSnapshot` canary is untouched.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: this verdict makes no product change (`git diff` is empty; the commit adds this report only), so
  there is nothing to revert. The reported behaviour is the documented one and is already pinned by
  `MidiReconnectActionTest::theTextNamesWhatIsBound` and `::theItemArmsAndDisarms`, which passed in
  `logs/test-1.log` (EXIT=0, `Totals: 5 passed, 0 failed`).
- **The test is deterministic.** The tests I ran use fixed JSON objects and fixed byte strings in a
  `QTemporaryDir`; no timers, sleeps, threads or wall clock. I added no new test, so I added no new timing.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed; the caller
  (`src/gui/MainWindow.cpp:434`), the status source
  (`src/core/ControlCommandsMidiReconnect.cpp:182-185`) and the sibling menu items
  (`src/gui/MainWindow.cpp:432-435`) were read and are consistent with the documented contract.
- **No collateral damage.** No product file changed, so projects, config files and saved data load exactly as
  before; the malformed-config guard added by cluster `new-p12-2` in the same action is untouched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract.** Given above:
  `include/MidiReconnectAction.h:39-43`, `src/gui/MidiReconnectAction.cpp:51-57` and `:66-70`,
  `docs/KNOWN-LIMITATIONS.md:2415-2419`, `src/gui/MainWindow.cpp:434`,
  `tests/src/gui/MidiReconnectActionTest.cpp:75-93`, and commit `71e2ffdd2a`.

## Other findings

- **If a dialog is actually wanted, that is a new feature, not this bug fix.** It would replace the recorded
  interface (`docs/KNOWN-LIMITATIONS.md:2415-2419`), change `MidiReconnectAction.cpp` and its test, and need a
  GUI harness recording. Nothing in the repository asks for it today.
- **The sweep lost the tooltip.** Its record says `tooltip ''` for the item, but
  `src/gui/MidiReconnectAction.cpp:64-65` sets "Re-attach a MIDI controller that was unplugged and plugged back
  in to the tracks it was bound to". The sweep's accessibility capture is not reading `QAction` tooltips (or
  builds its own name from context: "View MIDI controller reconnect status" appears nowhere in the product).
  That is a sweep-side capture gap, worth fixing where the sweep enumerates menu actions.
- **The sweep's `expected` string is generated, not a spec.** It described a dialog, which no repository
  document mentions; the sweep should take expectations for menu items from the item's own recorded contract
  instead of inventing a control type.

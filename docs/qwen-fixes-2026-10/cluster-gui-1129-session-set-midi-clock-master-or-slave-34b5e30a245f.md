FIXED

# gui-1129: "Clock Source selects MIDI inputs; master is a separate control"

## Verdict and scope

Round 1 filed this as FALSE-POSITIVE: the sweep's expectation (an internal-master entry in Clock Source) is not the
contract. That part stands and is NOT changed here: Clock Source is the follower's input selector and never changes
master or slave mode (`src/gui/MidiClockMenu.cpp` `addSourceItem` still reads `slave.enabled` back and passes it
through unchanged; no internal-master entry was added).

The part of the report that IS real: after picking a source the status line gave no sign of the choice - it read
"Clock not sending, not following" before and after, and the line was not even refreshed until the menu was
opened again (the triggered lambda in `addSourceItem` did not call `showState`, and it dropped a refusal from
`clock.slave_set`). So the tester saw no state change. Fixed:

1. `midiClockStatusText` (`src/gui/MidiClockMenu.cpp`) appends ` (source: <port>)` when `slave.source_port` is
   non-empty, on all three branches (not following, following with no lock, locked). With "Any Input" (empty port)
   the text is byte-for-byte what it was. The branches moved into `followingText`, the suffix is `sourceSuffix`
   (keeps CCN low).
2. `addSourceItem`'s triggered lambda captures `items` and calls `showState(items, refusalOf(result))` after
   `clock.slave_set`, so the line refreshes at once and shows a refusal.
3. `data/manual/index.html:840-843` says choosing a port does not switch sending/following on and that the line
   names the chosen port. `tests/midi-clock-docs-gate.py` pins only "Clock Source", "Edit &gt; MIDI Clock",
   `drift bound`, `0-100 ms`, the Sync route and the socket-only sweep - not the status wording - so it is unchanged.

## Tests (`tests/src/gui/MidiClockMenuTest.cpp`)

- `theLineNamesTheChosenSource` - pure function: suffix on each of the three branches; empty `source_port` leaves the
  text exactly as the existing assertions (`:123-125`, `:140`) expect (those still pass, unmodified).
- `choosingASourceRefreshesTheLine` - GUI: sets a port through `clock.slave_set`, opens the menu (line shows
  `System:Timer`), changes the port behind the menu's back, triggers the real "Any Input" entry, and checks the line
  refreshed at once with no suffix and that `slave.enabled` stayed true and `master.enabled` is unchanged.
  Limitation (stated, not hidden): this run has no MIDI backend, so `midi.device_list` is empty and the submenu
  offers "Any Input" alone; a named entry cannot be triggered here, hence the named port is set through the command.
- `cleanup()` now also clears `source_port` (a leaked port makes later slots drop clock messages); this only
  tightens isolation, no assertion was changed or weakened.
- `saveShot` writes the rendered menu PNG only when `ZENE_MIDI_CLOCK_SHOT_DIR` is set (evidence for the manifest).

## Evidence (file:line)

- `src/gui/MidiClockMenu.cpp` `addSourceItem` / `midiClockStatusText` / `sourceSuffix` / `followingText` (see diff).
- `src/core/MidiClockState.cpp:94` - `clock.get_state` already reports `slave.source_port`.
- `src/core/ControlCommandsClock.cpp:300-311` - `source_port` names a readable client port; no internal source exists.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-set-midi-clock-master-or-slave-34b5e30a245f.r3/logs)

- GREEN: `cmake --build build --target MidiClockMenuTest -j4 > build-g1.log` EXIT=0;
  `cd build/tests && ctest -R MidiClockMenuTest --output-on-failure > test-g1.log` EXIT=0 (1/1 passed).
- Revert product change (`git diff -- src/gui/MidiClockMenu.cpp > fix2.patch && git apply -R fix2.patch`) EXIT=0;
  build (`build-r1.log`) EXIT=0; `ctest -R MidiClockMenuTest` (`test-r1.log`) **EXIT=8 (RED)**: 8 passed, 2 failed -
  `theLineNamesTheChosenSource` (Actual `Clock not sending, not following`, expected `... (source: System:Timer)`,
  MidiClockMenuTest.cpp:171) and `choosingASourceRefreshesTheLine` (line stayed `Clock not sending, following: no
  lock`, MidiClockMenuTest.cpp:197). The test builds and fails on behaviour with the product change reversed.
- Re-apply (`git apply fix2.patch`) EXIT=0; build (`build-g2.log`) EXIT=0; ctest (`test-g2.log`) EXIT=0 (GREEN).
- Earlier runs in the same folder (`test-red.log`, `test-green.log`, `test-red2.log`, `test-green2.log`) were
  superseded: they hit a bug in my first draft of the test (missing required `enabled` arg, and a leaked
  `source_port`); fixed before the runs above.
- `python3 feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check.log`).
- Screenshots (test-rendered menu, `shots/`): `clock-menu-named-source.png` sha256
  `3e99162421cd2153421a979dd90998c52e28883de81070ce740b46a83ca699ec` (line: "Clock not sending, following: no lock
  (source: System:Timer)"), `clock-menu-any-input.png` sha256
  `405de79e64222da7cccea965da6bd02cf00dbee4d61cf7e61818959e21423be2`.

## Self-check

- Red/green: with the product change reverted the test run exited 8 (2 slots failed on behaviour, test-r1.log); with
  it applied it exited 0 (test-g1.log, test-g2.log). The test builds without the fix (it uses only API on the base).
- Deterministic: the two new slots use no timers, sleeps or wall clock; they call the pure function with
  hand-built JSON and drive the menu synchronously (`QAction::trigger`, `aboutToShow`) against the in-process
  registry. (The existing `QTRY_COMPARE_WITH_TIMEOUT` in another slot is untouched.)
- Complete: the only caller of `midiClockStatusText` is `showState` (and tests); every `showState` path (menu open,
  Send/Follow/Follow Tempo toggles, and now the source choice) goes through it, so all show the suffix. The Sync
  form (`LibraryCommandMenus.cpp`) has no status line to keep consistent. The refusal of `clock.slave_set` is now
  shown like the sibling toggles' refusals (`refusalOf`).
- No collateral damage: UI text only; empty `source_port` leaves the text identical (existing exact-string
  assertions pass unmodified); no command, schema, saved-data, realtime or undo path touched (the source choice is
  still the same single `clock.slave_set` call). No control command added.
- Verdict is FIXED (round-1 FALSE-POSITIVE only rejected the internal-master expectation, which is kept rejected).

## Other findings

None.

Delegation: Haiku built and ran MidiClockMenuTest for the RED run, the first (superseded) revert cycle and the final
green/red/green cycle, and collected the screenshot hashes; I wrote and reviewed all code, tests and this report.

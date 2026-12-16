FIXED

# Cluster 1213: Disabling MIDI output forgets its configured ports

1213: FIXED

## Verdict and evidence (REAL)

- `src/core/ControlCommandsTrackMidiOut.cpp:57-65` (before the fix): `stopOutput()` unsubscribed
  every writable port of the track's `MidiPort` and then called `setWritable(false)`. The
  command's own contract, `src/core/ControlCommandsTrackMidiOut.cpp:92`, promises the opposite:
  "'enabled' false stops it and leaves every port".
- The loop alone was not the whole cause, which is why removing it alone would have changed
  nothing: `MidiPort::setWritable(false)` fires `m_writableModel`'s `dataChanged` into
  `MidiPort::updateMidiPortMode()` (`src/core/midi/MidiPort.cpp:505`, connections at `:102-105`,
  `Qt::DirectConnection`), and that function's `if( !isOutputEnabled() )` branch unsubscribed every
  writable port too. So every path that switched the output off (`track.midi_out`,
  `device.external_set`, the instrument track's "MIDI output" toggle) emptied the port.
- Reproduced before any change: `ExternalMidiDeviceTest` with the two new tests failed with
  `ports.size()` 0 where 1 was expected and `port ""` where `"Other:out"` was expected
  (`test-2-red.log`, EXIT=8). The re-enable path itself was never broken: `setWritable(true)`
  simply had nothing left to subscribe.

## Fix (at the cause)

- `src/core/midi/MidiPort.cpp:465` `withdrawWritablePorts()`: switching the output off still
  withdraws the subscriptions at the client - it must, because `MidiAlsaSeq::applyPortMode()`
  deletes its own sequencer port when the mode changes (`src/core/midi/MidiAlsaSeq.cpp:566-655`) -
  but the destinations stay the port's choice. `m_writablePortsBeforeOff`
  (`include/MidiPort.h:250`, helpers at `:252-257`) is captured only on the ON -> OFF transition, so a later update
  while it is already off (the input side changing) cannot overwrite it with the emptied map.
- `src/core/midi/MidiPort.cpp:478` `restoreWritablePorts()`: on the OFF -> ON transition it
  subscribes the kept destinations again, restricted to the ports the client still offers, so a
  device that went away while the output was off is not subscribed in its absence. The client's
  `subscribeWritablePort` therefore sees a real subscribe/unsubscribe pair, not a bookkeeping
  change (asserted).
- `src/core/midi/MidiPort.cpp:429-431`: a destination named while the output is off replaces what
  it held before (`setWritable(false)` then `device.external_set {port: B}` must not end up with
  the old port plus B).
- `src/core/midi/MidiPort.cpp:495` `clearWritablePorts()` (`include/MidiPort.h:197`): the
  forgetting path, used by `device.external_preset_recall` for a preset that names no port
  (`src/core/ControlCommandsExternalDevice.cpp:300`) - that command's existing contract and test
  (`anEmptyPortPresetRestoresOutputOff`) require the port to be empty there. The sibling's
  `stopOutput()` (`src/core/ControlCommandsExternalDevice.cpp:129`) is now the same
  "stop, keep the port" call as the reported command (`src/core/ControlCommandsTrackMidiOut.cpp:76`).
- Unchanged: `processOutEvent` (the audio path) and `~MidiPort`. `saveSettings`/`loadSettings`
  carried the kept destination only in memory in round 1 - the reviewer's send-back, fixed in
  "Round 2" below.

## Round 2 (reviewer send-back): the kept destination must survive save, open and undo

The reviewer was right. Round 1 kept the destination in the port's memory only: `MidiPort::saveSettings`
wrote `outports` only while the output was on and `loadSettings` restored it only when it was on, so a
disabled track was saved without it - and `ProjectJournal::addJournalCheckPoint`
(`src/core/ProjectJournal.cpp:268`) snapshots exactly that state (`jo->saveState`, reaching
`src/tracks/InstrumentTrack.cpp:1251` -> `MidiPort::saveSettings`).

- Defect, reproduced red before this round's change (`test-1-red2.log`, EXIT=8): off -> save -> open -> on
  left 0 destinations; off-A -> select-B -> undo -> on came back as `Other:out`; and an old
  `<midiport writable="0">` with no `outports` gained `Synth:out`.
- Fix `src/core/midi/MidiPort.cpp:276-286` (`saveSettings`): the written destinations are the enabled map,
  or `m_writablePortsBeforeOff` while the output is off. The attribute is written while the output is on
  (even empty, as before) or while a destination is kept, and never for a disabled port that keeps none -
  so a project that never switched the output off saves the same bytes it did.
- Fix `src/core/midi/MidiPort.cpp:362-373` (`loadSettings`): a disabled element's `outports` becomes the
  kept memory again, WITHOUT subscribing it (subscribing would switch the output on); an element that
  lists none keeps none, which is the old-project case.
- Tests in `tests/src/core/ExternalMidiDeviceMidiOutRetentionTest.h` (the class declares them and includes
  the header before `QTEST_MAIN`): `aDisabledOutputKeepsItsDestinationThroughSaveAndOpen`,
  `undoingADestinationChangeRestoresTheRetainedOne`, `aDisabledPortWithoutDestinationsLoadsWithNothingKept`.
  They were split out of `ExternalMidiDeviceTest.cpp` because that file reached 503 code lines against the
  500-line ratchet - the `tests/src/core/ExportWavDitherInterleavedTest.h` precedent, assertions unchanged.
  The header is registered in `tests/fork-sources.txt` and `tests/all-sources.txt`; the
  `src/core/midi/MidiPort.cpp` reason in `tests/upstream-modifications.txt` now states the save/load
  behaviour.

The `1213.r2/logs` folder was writable this round (checked before the first build), so every build, test and
gate log below is a numbered file there - nothing was written into the build tree for evidence.

Round 2 commands, in the order run (logs in `1213.r2/logs`):

```
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-1-red2.log 2>&1            EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-1-red2.log 2>&1    EXIT=8
  FAIL! aDisabledOutputKeepsItsDestinationThroughSaveAndOpen  Actual (ports.size()): 0  Expected 1
  FAIL! undoingADestinationChangeRestoresTheRetainedOne       Actual "Other:out"  Expected "Synth:out"
  FAIL! aDisabledPortWithoutDestinationsLoadsWithNothingKept  Actual 1  Expected 0
  Totals: 16 passed, 3 failed, 0 skipped
# ... the fix ...
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-2-green.log 2>&1            EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-2-green.log 2>&1   EXIT=0
cd build/tests && ./ExternalMidiDeviceTest aDisabledOutputKeepsItsDestinationThroughSaveAndOpen \
    undoingADestinationChangeRestoresTheRetainedOne aDisabledPortWithoutDestinationsLoadsWithNothingKept \
    > test-3-newtests-green.log 2>&1                                                            EXIT=0
  Totals: 5 passed, 0 failed, 0 skipped
# 4b: reverse this round's product change only, then restore it
git diff -- src/core/midi/MidiPort.cpp > fix.patch                                              EXIT=0 (53 lines)
git apply -R fix.patch                                                                          EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-3-reverted.log 2>&1        EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-4-reverted.log 2>&1  EXIT=8
  the same three FAIL! lines as test-1-red2.log (16 passed, 3 failed)
git apply fix.patch                                                                             EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-4-restored.log 2>&1        EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-5-restored.log 2>&1  EXIT=0
# the file-length ratchet, after moving the slots out: rebuild, rerun, gate
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-6-split.log 2>&1           EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-8-split-green.log 2>&1  EXIT=0
cd build/tests && ./ExternalMidiDeviceTest <the three slots> > test-9-newtests-split.log 2>&1   EXIT=0
  Totals: 5 passed, 0 failed, 0 skipped
python3 .../feature_check.py <worktree> > gate-2-feature-check.log 2>&1                        EXIT=0 (RESULT: PASS)
# 4b again, on the final files (product change reversed, then restored)
git apply -R fix.patch                                                                          EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-7-reverted-final.log 2>&1  EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-10-reverted-final.log 2>&1  EXIT=8
  the same three FAIL! lines (16 passed, 3 failed)
git apply fix.patch                                                                             EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > build-8-restored-final.log 2>&1  EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > test-11-restored-final.log 2>&1  EXIT=0
python3 .../feature_check.py <worktree> > gate-3-feature-check.log 2>&1                        EXIT=0 (RESULT: PASS)
```

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | enabled with a port -> off -> on without naming a port keeps it | `disablingTheMidiOutputKeepsItsPorts` |
| normal (sibling) | `device.external_set` off -> on keeps the port and the patch reaches the gear | `disablingTheDeviceKeepsItsPort` |
| reconfiguration | a port named while off replaces the old one | `aPortNamedWhileTheOutputIsOffReplacesTheOldOne` |
| reconfiguration | a port the client no longer offers is not subscribed again | `aPortGoneWhileTheOutputIsOffIsNotSubscribedAgain` |
| failure | unknown port refused; portless preset still empties the port | `aRefusedCallChangesNothing`, `anEmptyPortPresetRestoresOutputOff` (existing) |
| save / open | off -> project.save -> project.open -> on sends to the kept destination again | `aDisabledOutputKeepsItsDestinationThroughSaveAndOpen` |
| undo (journal) | off-A -> select B -> one undo -> on restores A, not B | `undoingADestinationChangeRestoresTheRetainedOne` |
| old project | `<midiport writable="0">` with no `outports` keeps nothing when switched on | `aDisabledPortWithoutDestinationsLoadsWithNothingKept` |
| exhaustion | none: a `MidiPort`'s writable map has no fixed capacity, so there is no exhaustion path to exercise | - |
| audio thread | `MidiPort::processOutEvent` is untouched; all new code runs from model slots / `loadSettings` / commands on the control thread, no allocation added there and nothing new on the render path | - |
| platform | no ALSA/Windows/macOS-specific code; the test uses the existing `RecordingMidiClient` seam (`rebindClientForTest`), so it runs on every platform without hardware | - |

The seven new slots are deterministic: no sleeps, no wall-clock reads, no threads; the client is a
recording stub and the states are read through `track.midi_out` / `device.external_set` /
`writablePorts()` / the saved project. Four are in `tests/src/core/ExternalMidiDeviceTest.cpp`
(lines 233, 266, 282, 296); the three save/open, undo and old-project slots are declared there
(lines 313-321) and defined in `tests/src/core/ExternalMidiDeviceMidiOutRetentionTest.h`
(lines 34, 68, 86), split out for the 500-code-line ratchet.

## Commands and exit codes (copied from the logs)

RED, against the unfixed product:

```
cd <worktree> && cmake --build build --target ExternalMidiDeviceTest -j4 > logs/build-2.log 2>&1
EXIT=0
cd <worktree>/build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > logs/test-2-red.log 2>&1
EXIT=8
  FAIL!  : disablingTheMidiOutputKeepsItsPorts  Actual (ports.size()): 0  Expected (1)
  FAIL!  : disablingTheDeviceKeepsItsPort      Actual (port): ""      Expected "Other:out"
  Totals: 14 passed, 2 failed, 0 skipped
```

GREEN, with the fix:

```
cd <worktree> && cmake --build build --target zene ExternalMidiDeviceTest -j4 > logs/build-3-green.log 2>&1
EXIT=0
cd <worktree>/build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > logs/test-3-green.log 2>&1
EXIT=0
cd <worktree>/build/tests && ./ExternalMidiDeviceTest disablingTheMidiOutputKeepsItsPorts \
    disablingTheDeviceKeepsItsPort aPortNamedWhileTheOutputIsOffReplacesTheOldOne \
    aPortGoneWhileTheOutputIsOffIsNotSubscribedAgain > logs/test-4-newtests-green.log 2>&1
EXIT=0   (Totals: 6 passed, 0 failed, 0 skipped)
```

Family (the other tests that reach the changed code):

```
cd <worktree> && cmake --build build --target MixerToolsTest ExternalDeviceCardTest -j4 > logs/build-4-family.log 2>&1
EXIT=0
cd <worktree>/build/tests && ctest -R "MixerToolsTest|ExternalDeviceCardTest" --output-on-failure > logs/test-5-family.log 2>&1
EXIT=0   (2/2 passed)
cd <worktree> && cmake --build build --target ControlMidiReconnectSharedTest ControllerScriptTest -j4 > logs/build-7-more-midi.log 2>&1
EXIT=0
cd <worktree>/build/tests && ctest -R "ControlMidiReconnectSharedTest|ControllerScriptTest" --output-on-failure > logs/test-8-more-midi.log 2>&1
EXIT=0   (2/2 passed)
```

4b, the fix reverted and restored:

```
git diff -- include/MidiPort.h src/core/midi/MidiPort.cpp \
    src/core/ControlCommandsTrackMidiOut.cpp src/core/ControlCommandsExternalDevice.cpp > logs/fix.patch
EXIT=0   (204 lines)
git apply -R logs/fix.patch
EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > logs/build-5-reverted.log 2>&1
EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > logs/test-6-reverted.log 2>&1
EXIT=8   (the same two regression tests fail)
git apply logs/fix.patch
EXIT=0
cmake --build build --target zene ExternalMidiDeviceTest -j4 > logs/build-6-restored.log 2>&1
EXIT=0
cd build/tests && ctest -R ExternalMidiDeviceTest --output-on-failure > logs/test-7-restored.log 2>&1
EXIT=0
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1
EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

Registration: `include/MidiPort.h` and `src/core/midi/MidiPort.cpp` are inherited files and are
listed in `tests/upstream-modifications.txt` (lines 6415-6416; the MidiPort.cpp reason was extended in
round 2 to state the save/load behaviour). The two command files and the test file are fork-new
(`tests/fork-sources.txt`). Round 2 adds one fork-NEW file, the companion test header
`tests/src/core/ExternalMidiDeviceMidiOutRetentionTest.h`, registered in `tests/fork-sources.txt` and in
`tests/all-sources.txt` (whose entry list is the output of its own published recipe).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `test-6-reverted.log` EXIT=8, both new tests fail on the reported symptom
  (`ports.size()` 0 / `port ""`). Restored: `test-7-restored.log` EXIT=0. The patch and both
  commands are in the section above; `git apply -R` and `git apply` both exited 0.
- **The test is deterministic.** No wall-clock, sleep, thread or ordering dependence: the client
  is `RecordingMidiClient` (a stub rebound with `MidiPort::rebindClientForTest`), events are pushed
  synchronously through `MidiPort::processOutEvent`, and every assertion reads the port's own state
  or the stub's recorded calls. No injected clock is needed because nothing is timed.
- **The fix is at the cause and complete.** Callers and siblings checked: `track.midi_out`
  (`src/core/ControlCommandsTrackMidiOut.cpp:76`), `device.external_set`'s `enabled:false`
  (`src/core/ControlCommandsExternalDevice.cpp:129`), `device.external_preset_recall`'s portless
  preset (kept as the forgetting path, `:300`), the instrument track's "MIDI output" toggle
  (`src/gui/tracks/InstrumentTrackView.cpp:367-371`: it calls the same `setWritable()`, so it reaches
  the same transition - read, not driven here, and no `src/gui` file changed), `MidiPort::loadSettings`/
  `saveSettings` (now carrying a kept destination through save and undo - Round 2) and `~MidiPort`
  (read), and the client hooks the new code calls:
  `MidiAlsaSeq::applyPortMode()` deletes its sequencer port while the output is off
  (`src/core/midi/MidiAlsaSeq.cpp:566-655`), which is why the restore must re-subscribe;
  `MidiWinMM::subscribeWritablePort()` refuses a subscribe while the output is off
  (`src/core/midi/MidiWinMM.cpp:144-153`), which the restore respects because it runs after the mode
  is enabled; `MidiClient`'s base and the dummy are no-ops (`src/core/midi/MidiClient.cpp:132-135`).
- **No collateral damage.** Saved data keeps its old shape wherever it had one: a port whose output
  is on writes `outports` exactly as before (including the empty attribute), a port that never
  switched its output off writes the same bytes, and a disabled port that keeps no destination
  writes no `outports` - only a disabled port that KEEPS one gains the attribute, which is the
  state this fix exists for. Reading is equally conservative: a file (or a journal checkpoint) that
  lists no `outports` while the output is off keeps nothing, so an old project loads exactly as
  before (`aDisabledPortWithoutDestinationsLoadsWithNothingKept`, and the existing
  `theDeviceSavesWithTheProject` which compares saved XML for a track that never used the feature).
  The one new check (`restoreWritablePorts` only subscribes ports the client still offers) cannot
  reject a legitimate caller: it decides nothing but whether a destination that may have vanished
  is re-subscribed, and a port the client does not offer could not be subscribed anyway.
  `anEmptyPortPresetRestoresOutputOff`, `oneUndoRestoresTheDevice`, `aDamagedPresetListIsBounded`,
  `aRefusedCallChangesNothing` and the rest of `ExternalMidiDeviceTest` still pass, as do
  `MixerToolsTest` (which owns the previous `track.midi_out` test), `ExternalDeviceCardTest`,
  `ControlMidiReconnectSharedTest` and `ControllerScriptTest`.
- **Undo.** `track.midi_out` and `device.external_set` still take exactly one Track checkpoint
  before they change anything; the new MidiPort code adds no model setter that journals and no
  command. Undo restores the saved `<midiport>` (writable + `outports`) and, through the same
  transition, leaves the port enabled with its destination again (`oneUndoRestoresTheDevice`).
  Since round 2 that snapshot also carries a KEPT destination: off-A -> select B -> one undo ->
  enable restores A, not B (`undoingADestinationChangeRestoresTheRetainedOne`, red 8 / green 0).
- **Realtime.** Nothing added runs on the audio thread: the new code is reached from
  `updateMidiPortMode` (model `dataChanged` slots, `loadSettings`, the commands - all control
  thread), and `MidiPort::processOutEvent` is byte-identical. No allocation, lock, wait, I/O or
  signal was added to a render-path function; `writablePortsChanged()` is emitted by the existing
  `updateMidiPortMode` after the state is consistent, exactly as before.
- **The reviewer's send-back (round 2) is closed.** Retained destinations are now part of the
  saved track state and of a journal checkpoint: `saveSettings` writes them while the output is off
  and `loadSettings` puts them back without switching the output on. Off -> save -> open -> on keeps
  the destination (`aDisabledOutputKeepsItsDestinationThroughSaveAndOpen`), off-A -> select-B -> undo
  -> on restores A (`undoingADestinationChangeRestoresTheRetainedOne`), and an old element without
  `outports` keeps nothing (`aDisabledPortWithoutDestinationsLoadsWithNothingKept`). All three fail
  with this round's product change reversed (`test-10-reverted-final.log`, EXIT=8) and pass with it
  (`test-11-restored-final.log`, EXIT=0); the round-1 addition still holds unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the defect
  was reproduced red on this branch before any product change (`test-2-red.log`, EXIT=8).
- **Sibling commands in the command files I changed**, one by one:
  - `track.midi_out` (`src/core/ControlCommandsTrackMidiOut.cpp:59-85`) - the reported command;
    its report, port, channel and NotFound paths are unchanged, only the disable path changed
    (`:76`), and its contract at `:92` now holds.
  - `device.external_get_state` (`src/core/ControlCommandsExternalDevice.cpp:217`) - reads the
    port map, channel, bank and program; unchanged, and while the output is off the map is still
    empty exactly as before.
  - `device.external_set` (`:225`) - `enabled:false` now stops the output and keeps the port
    (the same call as `track.midi_out`, `:129`); naming a port still leaves every other port and
    enables the output (`selectPort`, `:115-125`); channel and patch paths untouched. Proven by
    `disablingTheDeviceKeepsItsPort` plus the existing `aPortOrChannelChangeSendsNoPatchAndOutputIsOffWhenAsked`
    and `oneUndoRestoresTheDevice`.
  - `device.external_preset_save` (`:256`) - stores `selectedPort()` (`:56`), which is empty
    while the output is off, exactly as before; it never touches the writable model.
  - `device.external_preset_recall` (`:283`) - a preset with a port still selects it; a preset
    with NO port now goes through `MidiPort::clearWritablePorts()` (`:300`) instead of the old
    unsubscribe loop, so "no port" still means no destination (`anEmptyPortPresetRestoresOutputOff`
    passes).
  - `device.external_preset_remove` (`:314`) - the preset list only; unaffected.
  - `device.mpe_get_state` / `device.mpe_set` (`src/core/ControlCommandsDevice.cpp:121` and
    `:133`) - the MPE *input* switch, one atomic on `MpeExpression`; they never touch a `MidiPort`
    or its writable model, so this fix cannot affect them. They are in the sibling list only
    because they share the `device.` group prefix with `device.external_*`.
- **Qt 5.15 / MSVC / macOS.** Only `QStringList` (Qt 4-era API) and range-for were used; no
  Qt-6-only call, no `windows.h` name, no `std::filesystem`.

## Other findings

- `MidiPort::updateMidiPortMode()` still forgets *readable* ports when input is switched off
  (`src/core/midi/MidiPort.cpp:516-528`). That is the same shape as this bug on the input side,
  but no command promises otherwise there, so it is out of scope for this unit and untouched.
- `track.midi_out` validates a port name against `Engine::audioEngine()->midiClient()`
  (`src/core/ControlCommandsTrackMidiOut.cpp:68`) while `device.external_set` validates against
  the track port's own client (`src/core/ControlCommandsExternalDevice.cpp:106`). In production
  they are the same object; only the `rebindClientForTest` seam can tell them apart, which is why
  the regression test sets the port up through the port instead of by name. Not changed here.
- A device that is renumbered while a track's output is switched off is not re-attached on
  re-enable (`restoreWritablePorts` matches the recorded name against the client's current list).
  This is not a regression - the old code dropped the destination on disable - but a device that
  comes back under a new address while the output is off still needs the port re-selected.

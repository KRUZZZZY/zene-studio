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
- Unchanged: `processOutEvent` (the audio path), `saveSettings` (still writes `outports` only
  while the output is on) and `loadSettings` (still ignores `outports` while it is off), so saved
  projects are byte-identical and old projects load and render as before.

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | enabled with a port -> off -> on without naming a port keeps it | `disablingTheMidiOutputKeepsItsPorts` |
| normal (sibling) | `device.external_set` off -> on keeps the port and the patch reaches the gear | `disablingTheDeviceKeepsItsPort` |
| reconfiguration | a port named while off replaces the old one | `aPortNamedWhileTheOutputIsOffReplacesTheOldOne` |
| reconfiguration | a port the client no longer offers is not subscribed again | `aPortGoneWhileTheOutputIsOffIsNotSubscribedAgain` |
| failure | unknown port refused; portless preset still empties the port | `aRefusedCallChangesNothing`, `anEmptyPortPresetRestoresOutputOff` (existing) |
| exhaustion | none: a `MidiPort`'s writable map has no fixed capacity, so there is no exhaustion path to exercise | - |
| audio thread | `MidiPort::processOutEvent` is untouched; all new code runs from model slots / `loadSettings` / commands on the control thread, no allocation added there and nothing new on the render path | - |
| platform | no ALSA/Windows/macOS-specific code; the test uses the existing `RecordingMidiClient` seam (`rebindClientForTest`), so it runs on every platform without hardware | - |

The four new slots are in the existing area file `tests/src/core/ExternalMidiDeviceTest.cpp`
(lines 233, 266, 282, 296). They are deterministic: no sleeps, no wall-clock reads, no threads;
the client is a recording stub and the states are read through `track.midi_out` /
`device.external_set` / `writablePorts()`.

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
listed in `tests/upstream-modifications.txt` in the same commit (lines 6415-6416). The two command
files and the test file are already fork-new (`tests/fork-sources.txt`), so they need no new entry;
no file was added, so `tests/all-sources.txt` is unchanged.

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
  `saveSettings` and `~MidiPort` (read, unchanged), and the client hooks the new code calls:
  `MidiAlsaSeq::applyPortMode()` deletes its sequencer port while the output is off
  (`src/core/midi/MidiAlsaSeq.cpp:566-655`), which is why the restore must re-subscribe;
  `MidiWinMM::subscribeWritablePort()` refuses a subscribe while the output is off
  (`src/core/midi/MidiWinMM.cpp:144-153`), which the restore respects because it runs after the mode
  is enabled; `MidiClient`'s base and the dummy are no-ops (`src/core/midi/MidiClient.cpp:132-135`).
- **No collateral damage.** Saved data is untouched: `saveSettings` writes `outports` only while
  the output is on and `loadSettings` ignores them while it is off - both unchanged - so an old
  project loads exactly as before and a project saved while disabled still carries no
  `outports`. The one new check (`restoreWritablePorts` only subscribes ports the client still
  offers) cannot reject a legitimate caller: it decides nothing but whether a destination that
  may have vanished is re-subscribed, and a port the client does not offer could not be
  subscribed anyway. `anEmptyPortPresetRestoresOutputOff`, `oneUndoRestoresTheDevice`,
  `theDeviceSavesWithTheProject`, `aDamagedPresetListIsBounded`, `aRefusedCallChangesNothing` and
  the rest of `ExternalMidiDeviceTest` still pass, as do `MixerToolsTest` (which owns the previous
  `track.midi_out` test) and `ExternalDeviceCardTest`.
- **Undo.** `track.midi_out` and `device.external_set` still take exactly one Track checkpoint
  before they change anything; the new MidiPort code adds no model setter that journals and no
  command. Undo restores the saved `<midiport>` (writable + `outports`) and, through the same
  transition, leaves the port enabled with its destination again (`oneUndoRestoresTheDevice`
  passes).
- **Realtime.** Nothing added runs on the audio thread: the new code is reached from
  `updateMidiPortMode` (model `dataChanged` slots, `loadSettings`, the commands - all control
  thread), and `MidiPort::processOutEvent` is byte-identical. No allocation, lock, wait, I/O or
  signal was added to a render-path function; `writablePortsChanged()` is emitted by the existing
  `updateMidiPortMode` after the state is consistent, exactly as before.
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

FIXED

# cluster new-p23-36: track.midi_out did not mark the project modified

## Verdict: REAL
`midiOut` (`src/core/ControlCommandsTrackMidiOut.cpp`) wrote the track's MIDI output state - the writable
flag, the subscribed port and the output channel (`:85-91` before this change) - and never called
`Song::setModified()`. The three writes reach `Song::setModified()` only through other code, and only in
some configurations:

- `midi->setWritable()` is a `BoolModel` write. Its `dataChanged` runs `MidiPort::updateMidiPortMode()`
  (`src/core/midi/MidiPort.cpp:102-105`), whose LAST statement marks the song
  (`src/core/midi/MidiPort.cpp:488-491`). That fires only when the flag CHANGES, and never for a
  channel write or a port subscription.
- `midi->setOutputChannel()` writes `m_outputChannelModel` (`include/MidiPort.h:49`); no connection of
  that model marks anything.
- `midi->subscribeWritablePort()`/`stopOutput()` write `m_writablePorts`, a `QMap<QString, bool>`
  (`src/core/midi/MidiPort.cpp:422-443`), which no model sees.
- `track->addJournalCheckPoint()` itself does not mark (`JournallingObject::addJournalCheckPoint`,
  `src/core/JournallingObject.cpp:81-88` -> `ProjectJournal::addJournalCheckPoint`,
  `src/core/ProjectJournal.cpp:260-278`). It only marks *by accident* on a session where
  `InstrumentTrack::autoAssignMidiDevice()` flips the readable flag while the checkpoint saves the track
  (`src/tracks/InstrumentTrack.cpp:1239-1252` -> `:1544-1546`): that needs a raw engine MIDI client and
  `midi/midiautoassign` != `none`. With auto-assignment off, or any client that is not raw, the
  checkpoint writes no model and the project stays clean.

Measured this session, in that configuration: `track.midi_out` with only `channel` on a track that
already sends out returns ok, the channel really changes, and `Song::isModified()` stays **false**
(`logs/test-7-red.log`: `FAIL! ... 'song->isModified()' returned FALSE. (a channel change left the
project clean)`). A session whose only edit was that change therefore closed with no save prompt and the
setting was lost - the finding's impact, on the channel and port writes rather than on the whole
statement (enabling/disabling is marked, by `updateMidiPortMode`). The command itself marked nothing, so
the fix belongs in the command.

## Fix (at the cause: the one call that applies the settings)
`src/core/ControlCommandsTrackMidiOut.cpp:99` - `Engine::getSong()->setModified();` after the
apply block, plus `#include "Song.h"` (`:36`). One call covers all three writes (enable, port,
channel), so no write of this command is left depending on another subsystem's side effect.
The report-only form (`args.size() == 1`, `:77`) and the refused paths (`:73-80`: not an instrument
track, unknown port) return before it, so a clean project stays clean - asserted in the test.
No control command added, no reversibility row changed (the command is still one Track checkpoint =
one undo step), no save format, limit or check touched, and nothing on the audio thread: the handler is
main-thread command code.

## Regression test
`tests/src/core/ExternalMidiDeviceTest.cpp:501` `midiOutSettingsMarkTheProjectModified`:
marks the project clean with `Song::noteProjectSaved()` and then requires `isModified()` after
(i) enabling the output at a channel, (ii) a channel-only change on a port that already sends out,
(iii) `enabled: false`; and requires the project to stay clean after (iv) a refused port and (v) the
report-only call. No timing, sleeps or threads: the only seam is `Song::noteProjectSaved()` (the
product's own "this file holds everything" path) and `ConfigValueForTest`, an RAII setting of
`midi/midiautoassign` to `none` for the length of the test, which switches off the checkpoint's
readable-flag flip so what is asserted is the command's own marking.
Why not `tests/src/core/MixerToolsTest.cpp` (where `track.midi_out`'s functional test lives): the same
test there took that file to 547 code lines and the file-length ratchet failed it
(`logs/gates-1.log`: `FAIL file-length NEW: new file over 500 lines: tests/src/core/MixerToolsTest.cpp
(547)`); this file is the sibling test of the same MidiPort output settings and has room, so the
ratchet was not touched. `MixerToolsTest.cpp` is unchanged.
Not covered: the port-subscription write itself. The command only accepts a port the ENGINE's MIDI
client lists, and the test engine's dummy client lists none, so a port cannot be subscribed in a test
here; the same one `setModified()` now covers it, and the channel case proves the call is reached.
Nothing in `MixerToolsTest.cpp` was weakened or changed.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-36.r1/logs)
- First RED attempt, test in MixerToolsTest, DEFAULT config: `cmake --build build --target MixerToolsTest -j4`
  EXIT=0 (build-1.log); `cd build/tests && ctest -R MixerToolsTest --output-on-failure` EXIT=0
  (test-1-red.log) - it PASSED, which is how the masking above was found: the checkpoint's
  `autoAssignMidiDevice` flip dirties the project in the default configuration. The assertion was then
  measured with a gdb breakpoint on `Song::setModified(bool)`: `ProjectJournal::addJournalCheckPoint` ->
  `InstrumentTrack::saveTrackSpecificSettings` -> `autoAssignMidiDevice` -> `AutomatableModel::setValue`
  (gdb-cmds-1.txt, gdb-1.log).
- RED, test with the auto-assignment switched off, in MixerToolsTest: build EXIT=0 (build-2.log);
  `ctest -R MixerToolsTest` EXIT=8 (test-2-red.log) - `FAIL! ... 'song->isModified()' returned FALSE.
  (a channel change left the project clean)`, MixerToolsTest.cpp(458).
- GREEN: `cmake --build build --target zene MixerToolsTest -j4` EXIT=0 (build-3-green.log);
  `ctest -R "MixerToolsTest|ExternalMidiDeviceTest"` EXIT=8 (test-3-green.log) - MixerToolsTest passed,
  ExternalMidiDeviceTest was `Not Run` because its binary was not built. After building it
  (`--target ExternalMidiDeviceTest MixerToolsTest`, EXIT=0, build-4-family.log):
  `ctest -R "MixerToolsTest|ExternalMidiDeviceTest"` EXIT=0, 2/2 passed (test-4-green.log).
- 4b, first location: `git diff -- src/core/ControlCommandsTrackMidiOut.cpp > .../logs/fix.patch`
  EXIT=0; `git apply -R .../logs/fix.patch` EXIT=0; build MixerToolsTest EXIT=0 (build-5-revert.log);
  `ctest -R MixerToolsTest` EXIT=8 (test-5-revert.log) - the same FAIL; `git apply .../logs/fix.patch`
  EXIT=0; build zene + MixerToolsTest EXIT=0 (build-6-reapply.log); ctest EXIT=0, 2/2 (test-6-reapply.log).
- 4b, FINAL location (the committed test): `git apply -R .../logs/fix.patch` EXIT=0; build
  `--target ExternalMidiDeviceTest -j4` EXIT=0 (build-7-red.log); `cd build/tests && ctest -R
  ExternalMidiDeviceTest --output-on-failure` **EXIT=8** (test-7-red.log): `FAIL! :
  ExternalMidiDeviceTest::midiOutSettingsMarkTheProjectModified() 'song->isModified()' returned FALSE.
  (a channel change left the project clean)`. `git apply .../logs/fix.patch` EXIT=0; build
  `--target zene ExternalMidiDeviceTest MixerToolsTest -j4` EXIT=0 (build-8-green.log);
  `ctest -R "ExternalMidiDeviceTest|MixerToolsTest"` **EXIT=0**, 2/2 passed (test-8-green.log).
- Gates, first run: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT=1 - 7 rows PASS, `FAIL file-length NEW: new file over 500 lines: tests/src/core/MixerToolsTest.cpp
  (547)` (gates-1.log). That is why the test lives in the sibling file.
- Gates, final: same command EXIT=**0**, all 8 rows PASS - fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your
  files"), file-length ("no new item in your files") (gates-2.log). Run once more with this report in the
  tree (3 changed files): EXIT=**0**, the same 8 rows PASS (gates-3.log).

## Test matrix (step 3)
- normal path: enable the output at a channel -> ok, `outputChannel() == 3`, project modified.
- reconfiguration: channel change on a port that already sends out -> ok, `outputChannel() == 5`,
  project modified (THE regression); output switched off -> project modified.
- failure: unknown port -> `NotFound`, state unchanged, project stays clean; report-only call ->
  `enabled: false` reported, project stays clean.
- exhaustion: none - the command has no count/size bound (one port, one channel 0..16, schema-validated
  before the handler, `ControlRegistry.cpp:251`); nothing to exhaust, nothing added.
- audio thread: no change there. The handler runs on the UI thread (`ControlRegistry::runOnUiThread`),
  `Song::setModified()` only sets a bool and emits a queued-to-GUI signal; no allocation, lock, wait or
  log was added to any per-period path.
- platforms: no new file, no Qt-6-only API (`Song::setModified()` is an inherited slot), no
  `std::filesystem`, no POSIX path. The test uses `ConfigManager::setValue`, which is in-memory only
  (`src/core/ConfigManager.cpp:392-415`, no `saveConfigFile()`), so it writes no user file.

## Self-check
Answered in the order `submit_check.py` asks (logs/submit-1.log: RESULT PASS, no FAIL, these five asks).

1. The regression test FAILS with the product change reverted and PASSES with it: reverted
  `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (build-7-red.log), `ctest -R ExternalMidiDeviceTest`
  EXIT=**8** (test-7-red.log); restored `git apply fix.patch` EXIT=0, rebuild EXIT=0 (build-8-green.log),
  ctest EXIT=**0** (test-8-green.log).
2. Deterministic: no wall-clock timing, sleeps, threads or races. The seams are `Song::noteProjectSaved()`
  (clean flag) and `ConfigValueForTest`, which sets `midi/midiautoassign` to `none` for the duration and
  restores the previous value in its destructor (a failed QVERIFY returns early, hence RAII).
3. Complete / siblings checked inside `ControlCommandsTrackMidiOut.cpp` (the only file this command's
  writes go through): the report-only branch (`:77`) and the three refusals (`:73-80`) return before the
  new call; the enable branch (port subscribe, channel, writable) and the stop branch
  (`stopOutput`, `:59-66`) both fall through to it, so all three writes are covered by one call.
  The wider type the values flow into - `MidiPort` - was read for every write
  (`subscribeWritablePort` `:422-443`, `updateMidiPortMode` `:449-492`, `setOutputChannel` via
  `mapPropertyFromModel`, `include/MidiPort.h:49`). Other commands that write the same port
  (`device.external_set`, `device.external_preset_recall`, both in
  `src/core/ControlCommandsExternalDevice.cpp`) have the same missing mark and are NOT changed here -
  they are a separate finding, listed under Other findings.
4. No collateral damage: only a dirty flag is set after a successful apply; the save format, the
  journal step, the reversibility row (`src/core/ControlReversibilityTableDevices.cpp:273`) and every
  error path are unchanged; no limit or check was added, so no other caller can be rejected. Old
  projects load exactly as before (nothing on the load path changed; `Song::setModified(bool)` is a
  no-op while a project loads, `src/core/Song.cpp:1028-1034`).
5. Not ALREADY-FIXED and not FALSE-POSITIVE (so this ask is answered by the verdict, not needed as a
  claim): the command never marked the project, and a channel change on an already-sending track leaves
  it clean (test-7-red.log). The default configuration only masks that through
  `InstrumentTrack::autoAssignMidiDevice()` during the checkpoint's save (gdb-1.log).

- Undo: still one honest step - `track->addJournalCheckPoint()` is untouched and one `control.undo`
  still returns the port (`tests/src/core/MixerToolsTest.cpp:392-404`, passing).
- No control command ids were added or changed, so the `ControlCommandsSnapshot` canary does not move
  (gates-2.log: `no-upstream-regression` PASS).

## Other findings
- `device.external_set`, `device.external_preset_recall` and `device.external_preset_remove`
  (`src/core/ControlCommandsExternalDevice.cpp`) write the same `MidiPort` state and also never call
  `Song::setModified()`, so they share this defect and are masked the same way. Not changed here - a
  different command family, outside this finding's scope.
- `InstrumentTrack::saveTrackSpecificSettings()` (`src/tracks/InstrumentTrack.cpp:1239-1252`) writes
  the readable model (through `autoAssignMidiDevice`) while it SAVES a track for the journal
  checkpoint. That means a checkpoint can dirty the project and puts a model write inside a save; it
  is why the default configuration masked this bug (gdb-1.log).

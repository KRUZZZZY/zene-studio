FALSE-POSITIVE

Cluster new-p20-20, finding "BUG 8: MIDI output edits omit transaction metadata" (`src/core/ControlCommandsTrackMidiOut.cpp`, historical line 82). No product change was made, because the behaviour the finding says is missing is present and was measured on this branch's built binary.

## What the finding claims, and what is actually there

Three separate statements sit inside the finding. One is true, the other two do not hold:

| The finding says | Measured / read on this tree |
| --- | --- |
| "Mutations take a Track checkpoint but return no `__transaction` row." | **True.** `track->addJournalCheckPoint()` is at `src/core/ControlCommandsTrackMidiOut.cpp:82` and the handler inserts no `__transaction` (`:84-91`). |
| "The reply provides no reversibility information." | **Not a property of this command.** The private `__transaction` key is a handler-to-registry side channel that `control::finishResult` deletes from EVERY reply (`src/core/ControlSchema.cpp:247`). The public reversibility record is written centrally and does exist for this command - measured below. |
| (implied) the edit is not reversible | **It is**, through the Track checkpoint, and `control.undo` reverses it - measured below. |

## Evidence 1: the record exists and says the edit is reversible

`ControlRegistry::recordTransactionOf` records an honest transaction when a handler supplies no payload (`src/core/ControlRegistry.cpp:585-605`): the class comes from the contract table, and for a true-inverse command whose call left a journal step the record is reversible and the mechanism names the step (`:594-597`). `control.transactions` publishes `command`, `class`, `before`, `inverse`, `reversible` and `mechanism` per record (`src/core/ControlTransactions.cpp:132-150`). The contract row is `R("track.midi_out", RC::TrueInverse, true, ..., "Track journal checkpoint", "")` (`src/core/ControlReversibilityTableDevices.cpp:273`).

Measured against `build/zene` over its own control socket (`logs/measure-5.log`, script `logs/measure-midi-out-record.py`). The three long lines are wrapped here for the page; the log has each on one line:

```
mutation reply: {"id": 27, "ok": true, "result": {"channel": 3, "enabled": true, "ports": [], "track": "trk-9"}}
  the mutation reply carries no __transaction key (stripped by design) ok   keys=['channel', 'enabled', 'ports', 'track']
record: {"before": {}, "bytes": 90, "class": "true_inverse", "command": "track.midi_out", "commands": 1,
         "inverse": {}, "mechanism": "the undo step this call left on the journal (control.undo reverses it); ",
         "reversible": true, "step": 2}
  control.transactions records the edit                    ok
  the record's class is true_inverse                       ok
  the record says the edit is reversible                   ok
  the track-only report records no transaction (read-only) ok   records 2 -> 2
  control.undo accepts the edit                            ok   reply={'ok': True, 'result': {'undone': True,
                                                                 'undone_command': 'track.midi_out', 'undone_commands': 1, ...}}
report after undo: {"channel": 1, "enabled": false, "ports": [], "track": "trk-9"}
  undo puts the output back off                            ok   enabled=False
  undo puts the channel back                               ok   channel=1 (was 1)
```

So the edit reaches the caller as `reversible: true`, class `true_inverse`, step 2, with the mechanism naming the journal step, and one `control.undo` puts the output back off and restores the channel. The record is empty of a descriptive `before`, but it is not missing and it does not leave the edit unreversible.

## Evidence 2: the inverse is real, not just claimed

The checkpoint the handler takes is a Track checkpoint, and a Track's `<midiport>` carries `writable`, `channel` and `outports`. On restore, `MidiPort::loadSettings` subscribes the ports the saved element lists and UNSUBSCRIBES the ones it does not - its own comment names this command (`src/core/midi/MidiPort.cpp:354-368`: "restoring a track (an undo of device.external_set, track.midi_out) must be able to leave a port, not only join one"). So `control.undo` is a complete inverse here, including the multi-port states the command's own `port` argument could not express.

## Evidence 3: the read-only half of the finding is already the behaviour

The track-only report returns before the checkpoint (`src/core/ControlCommandsTrackMidiOut.cpp:76`), so it leaves no journal step, and `changedNothing` suppresses the record for a true-inverse command whose call left no step (`src/core/ControlRegistry.cpp:322-333`). Measured: the record count did not move across the report call (`records 2 -> 2`, `logs/measure-5.log`).

## Evidence 4: the existing test already pins the two properties the finding doubts

`MixerToolsTest::anInstrumentTracksMidiGoesOut` (`tests/src/core/MixerToolsTest.cpp:391-404`) sets a channel through `track.midi_out`, asserts the output is enabled, runs `control.undo` and asserts `!isWritable()` again. Run on this tree:

```
build EXIT 0     cmake --build build --target MixerToolsTest -j4 > logs/build-1.log 2>&1
test  EXIT 0     cd build/tests && ctest -R MixerToolsTest --output-on-failure > logs/test-1.log 2>&1
                 "1/1 Test #359: MixerToolsTest ... Passed", "100% tests passed out of 1"
function EXIT 0  ZENE_CONTROL_CHECK_RESULTS=1 ./MixerToolsTest anInstrumentTracksMidiGoesOut > logs/test-2.log 2>&1
                 "PASS : MixerToolsTest::anInstrumentTracksMidiGoesOut()", "Totals: 3 passed, 0 failed"
```

## Why this is not treated as a defect (the intended contract)

- Supplying no payload is an explicit option, not an omission: `src/core/ControlRegistry.cpp:581-584` - "A handler that supplies nothing still gets an honest record saying so, and the CLASS always comes from the contract table rather than from the handler"; `:592-593` - "a true-inverse command whose call left an undo step on the journal is reversed by that step (control.undo), payload or not".
- The same claim shape on `clip.remove_silence` was decided FALSE-POSITIVE with the same code references and is committed on this line (`docs/qwen-fixes-2026-10/cluster-3776.md`, first line `FALSE-POSITIVE`).
- A handler payload would have to describe an inverse this command cannot express: the schema takes one `port` and `:87` can only `subscribeWritablePort(port, true)`, while the previous state may list several ports or none. An `inverse` a caller could not replay is what `tests/src/core/ReversibilityUndoDeviceTest.cpp:240-253` polices ("`__transaction.inverse` promises a caller it can"), so adding one would be worse than the honest journal record.

## Commands run, with their exit codes

| Step | Command (cwd = worktree unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| Build the test target | `cmake --build build --target MixerToolsTest -j4` | 0 | logs/build-1.log |
| Run the family | `cd build/tests && ctest -R MixerToolsTest --output-on-failure` | 0 | logs/test-1.log |
| Run the exact case | `cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 ./MixerToolsTest anInstrumentTracksMidiGoesOut` | 0 | logs/test-2.log |
| Measure the live record | `cd tests && QT_QPA_PLATFORM=offscreen python3 <logs>/measure-midi-out-record.py <worktree>/build/zene` | 0 | logs/measure-5.log (earlier runs: measure-1.log to measure-4.log) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | logs/gate-1.log (before the commit), logs/gate-2.log, logs/gate-3.log, logs/gate-4.log |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-20` | 0 | logs/submit-1.log, logs/submit-2.log, logs/submit-3.log |

Gate table (`logs/gate-4.log`, the tree with this report committed; the later edits are to this file only): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in your files), file-length PASS (no new item in your files) - `RESULT: PASS`. The completion check reports `RESULT: PASS - submit` with no FAIL (`logs/submit-3.log`); its ASK items are answered below.

## Self-check

Every ASK item of `submit_check.py`, answered with the evidence above.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Not applicable: the verdict is FALSE-POSITIVE and no product hunk exists to revert. The evidence is the measurement of the unchanged product (`logs/measure-5.log`, EXIT 0) plus the already-committed behaviour test (`logs/test-1.log`, `logs/test-2.log`, both EXIT 0). The registry's own rule and the accepted FALSE-POSITIVE precedent for the identical claim shape are cited above.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The measurement script drives fixed values (an instrument track, channel 3) and asserts on state read back through the command surface; the only time-related code is the harness's bounded readiness poll (`control.ping` until `engine_ready`), which is a bound on a hang, not a delay the assertions depend on. No test was added to the tree, so nothing new can race in the train.
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** Nothing was changed, so no caller moved. The siblings of the changed file were checked and all keep the same contract: `device.external_set` takes a Track checkpoint the same way and likewise records through the registry fallback (`src/core/ControlCommandsExternalDevice.cpp:229-244`, row at `src/core/ControlReversibilityTableDevices.cpp:275-276`); `device.external_get_state`, `midi.device_list` and `track.get_state` are reads; the report path of `track.midi_out` itself records nothing (`logs/measure-5.log`, `records 2 -> 2`). All are consistent with the finding being a false positive, and none needed a change.
4. **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers.** No product, test, schema, table row or documentation of behaviour changed; the only added file is this report. Nothing to load differently, and no new limit.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `src/core/ControlRegistry.cpp:585-605` (the honest record, reversible from the journal step at `:594-597`), `src/core/ControlSchema.cpp:247` (`__transaction` stripped from every reply by design), `src/core/ControlTransactions.cpp:132-150` (`control.transactions` publishes it), `src/core/ControlReversibilityTableDevices.cpp:273` (the contract row) and `src/core/midi/MidiPort.cpp:354-368` (the restore that makes the journal step a complete inverse), plus the measurement in `logs/measure-5.log`.

## Other findings (not fixed here - outside this finding's scope)

1. **A repeat `track.midi_out` call that changes nothing still records a reversible transaction.** The handler takes the checkpoint unconditionally (`src/core/ControlCommandsTrackMidiOut.cpp:82`), so a no-op call leaves a journal step and gets a record; measured: `repeat (no-op) call: records 3 -> 4` (`logs/measure-5.log`). `track.set_monitor` avoids this by taking its checkpoint only inside `if (previous != mode)` (`src/core/ControlCommandsMonitor.cpp:73-78`). One `control.undo` after such a call therefore undoes nothing.
2. **The registry's fallback mechanism drops the contract row's mechanism text.** For a handler that supplies no payload the record's mechanism is the generic sentence (`src/core/ControlRegistry.cpp:596-597`) and the row's own text ("Track journal checkpoint") is not appended, so the record does not say WHAT the step restores. Measured: `mechanism='the undo step this call left on the journal (control.undo reverses it); '` (`logs/measure-5.log`).
3. **`device.external_set` has the same shape** (Track checkpoint, no payload, honest record via the registry fallback), so any decision taken for `track.midi_out` should be taken for it too.

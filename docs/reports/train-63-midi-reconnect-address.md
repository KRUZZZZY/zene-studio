# Train 63 MIDI reconnect address fixture

The failed train reused `130:0` for the replacement controller, despite the
test's address holder: concurrent clients can change which free number ALSA
assigns. The fix opens a candidate under a temporary name, keeps it alive if
it acquired the old client number, and promotes a different-numbered candidate.
The existing new-address, subscription, delivery, and undo assertions remain.

Changed files: `tests/control-midi-reconnect.py` implements candidate selection;
`tests/midi_reconnect_probe.py` adds the rename handshake;
`tests/midi_reconnect_flows.py` corrects the holder comment;
`tests/midi_reconnect_flows_test.py` exercises allocation and rename; and
`tests/fork-sources.txt` records the reason for the fork test changes.

Verification from the repair checkout:

- `cmake -S . -B build`: exit 0 (repair configure guard).
- `cmake --build build --target zene -j12`: exit 2 because the default ccache
  directory is read-only in the build jail; the retry uses
  `CCACHE_DIR="$PWD/build/ccache" cmake --build build --target zene -j12`: exit 0.
- `ctest -R '^MidiReconnectFlowsTest$' --output-on-failure` from `build/tests`,
  with the new regression and the original control script: exit 8, missing
  `start_distinct_replug`; with the repair: exit 0, 1/1 passed.
- `python3 -m py_compile tests/control-midi-reconnect.py tests/midi_reconnect_probe.py tests/midi_reconnect_flows.py tests/midi_reconnect_flows_test.py`: exit 0.
- `bash tests/no-upstream-regression-gate.sh`: exit 0; `bash tests/evidence-gate.sh`: exit 0.
- `python3 tests/midi_reconnect_probe.py --name probe --ready-file build/seq-check.ready`:
  exit 77, `open /dev/snd/seq failed: No such file or directory`.
- `ctest -R '^(ControlMidiReconnect|MidiReconnectFlowsTest)$' --output-on-failure`
  from `build/tests`: exit 0; the regression passed and the live test was
  skipped because the engine could not use ALSA sequencer.

The repair environment has no `/dev/snd/seq`; the train log supplies the live
failure evidence, while the replacement-client regression runs without ALSA.

FIXED

# gui-1201: Pin Connector on a 5.1/7.1 channel names speakers, not "Channels 1-2"

## Verdict: REAL

`PinConnector::rebuildChannelsMenu()` (src/gui/PinConnector.cpp, was :206-221) built every entry from the host bus's channel
count alone (`Channels %1-%2`), and `PinConnector::trackChannelName()` numbered the matrix rows. The surround layout's
speaker names were never read, although `surround::speakerNames()` (include/MixerSurround.h:178) and
`controlHostBusChannels()` (src/core/ControlCommandsPorts.cpp:430) already existed. Reproduced by the RED run below:
on a 5.1 channel the first entry read "Channels 1-2".

## Fix

- `controlHostBusSpeakers(targetId)` (new, include/ControlDeviceSupport.h, src/core/ControlCommandsPorts.cpp): the
  speaker names of a named layout wider than a pair (5.1, 7.1, quad, LCR), empty for stereo, mono, discrete-N and any
  non-mixer host.
- `PinConnector::setControlAddress` stores them (only when their count equals the bus width);
  `busChannelText(channel)` returns the speaker or the 1-based number.
- Channels menu: named layout -> "L / R", "C / LFE", "Ls / Rs" (odd tail: the lone speaker); every other bus keeps
  "Channels N-M" / "Channel N" exactly as before (discrete-64 slot still asserts "Channels 41-42").
- Matrix rows (`trackChannelName`) use the same labels (screenshot below); numbered on every other bus.
- The `port.set_pins` pins an entry sends are unchanged (still by channel index), so no command, schema, save format or
  audio path changed. Nothing runs on the audio thread. Undo is untouched (still one `port.set_pins` step).

## Regression test

`WidePinRoutingGuiTest::aSurround51BusShowsItsSpeakers` (tests/src/gui/WidePinRoutingGuiTest.cpp): the three entries must
read "L / R", "C / LFE", "Ls / Rs" (the last entry's old assertion "Channels 5-6" was updated to the new label; the
trigger / undo assertions are unchanged). The slot is driven through the real DeviceCard pins button. It also writes the
connector PNG when `ZENE_PIN_SHOT` is set (review screenshot; no effect otherwise).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-a-5-1-or-7-1-channel-s-plug-in-c-005dcb217181.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (new test, old product) | `cmake --build build --target zene WidePinRoutingGuiTest amplifier -- -j4` (build-1.log) | 0 |
| RED test | `cd build/tests && ctest -R '^WidePinRoutingGuiTest$' --output-on-failure` (test-1.log): `Actual "Channels 1-2" / Expected "L / R"` | 8 |
| GREEN build | `cmake --build build --target zene WidePinRoutingGuiTest PinConnectorTest WidePinRoutingTest amplifier -- -j4` (build-2.log, after one try with a non-existent target `ControlPortsCommands`, exit 2 "No rule to make target") | 0 |
| GREEN test | `ctest -R '^(WidePinRoutingGuiTest\|PinConnectorTest\|WidePinRoutingTest\|ControlPortsCommands)$'` (test-2.log): all four passed; `SurroundDevicePathTest` is not built on this tree (not run, unrelated) | 8 (only because that one was Not Run) |
| 4b revert | `git diff -- include/ControlDeviceSupport.h include/PinConnector.h src/core/ControlCommandsPorts.cpp src/gui/PinConnector.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 / 0 |
| 4b revert build | `cmake --build build --target zene WidePinRoutingGuiTest amplifier -- -j4` (build-3-reverted.log) | 0 |
| 4b revert test | `ctest -R '^WidePinRoutingGuiTest$'` (test-3-reverted.log): FAIL `Channels 1-2` vs `L / R` | 8 |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b restore build | `cmake --build build --target zene WidePinRoutingGuiTest PinConnectorTest WidePinRoutingTest amplifier -- -j4` (build-4-restored.log) | 0 |
| 4b restore test | `ZENE_PIN_SHOT=logs/pin-connector-5.1.png ctest -R '^(WidePinRoutingGuiTest\|PinConnectorTest\|WidePinRoutingTest)$'` (test-4-restored.log): 3/3 passed | 0 |
| Gates | `python3 .../feature_check.py <worktree>` (gates-1.log): all 8 PASS | 0 |

The reverted test builds and fails on its behaviour assertion (it uses only code on the branch base).

## Screenshot

`logs/pin-connector-5.1.png` (sha256 69602993cc5d7d9150f2e210bc4074644939af4d55e50138852bd92122d99991): the Pin
Connector of an Amplifier on a 5.1 channel, opened by clicking the device card's pins button. Its rows read L, R, C,
LFE, Ls, Rs. The Channels menu entries are asserted by the test (a popup menu is not part of the connector's grab).
Driver: `ZENE_PIN_SHOT=<png> ctest -R '^WidePinRoutingGuiTest$'` from build/tests (exit 0). No socket command opens the
connector, so the existing socket harnesses cannot show this state.

## Self-check

- Real defect, reproduced by RED (test-1.log), fixed at the cause (menu text and row labels now read the layout).
- Test fails with the product change reversed (exit 8) and passes with it (exit 0).
- Siblings: row labels and menu share `busChannelText`; discrete-N, mono, stereo and non-mixer hosts unchanged
  (discrete-64 slot passes, PinConnectorTest and WidePinRoutingTest pass).
- No audio-thread code, no new control command, no save-format change.
- Reverted/restored: RED exit 8 (test-3-reverted.log) with the four product files reverted, GREEN exit 0 (test-4-restored.log).
- Deterministic: the test reads menu action texts after a click on a real widget; no timing, sleeps or threads. The
  screenshot write is skipped unless `ZENE_PIN_SHOT` is set.
- Complete: the only readers of the bus width are `setControlAddress` (one caller of the new helper) and the commands in
  ControlCommandsPorts.cpp; labels are display-only.
- Collateral: no saved data or project format is touched; stereo, mono, discrete-N and non-mixer hosts return empty
  speakers and render exactly as before.
- Sibling commands: `port.get_state`, `port.set_pin` and `port.set_pins` are unchanged (new function is an addition
  outside the registered commands; they still address pins by channel index, which the menu entries pass unchanged).
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.
- Not verified: 7.1 / quad / LCR labels by a test (same code path, speakerNames()); audible processing across pairs
  (the finding did not verify it either).

## Other findings

- `SurroundDevicePathTest` has no built executable in this build tree (ctest "Not Run").

Delegation: Haiku ran the RED build/test, the GREEN build/test and the 4b revert/restore/screenshot sequence and reported exit codes, which I checked against the logs; I wrote the fix, test and report.

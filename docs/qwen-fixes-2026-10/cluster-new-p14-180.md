FIXED

# Cluster new-p14-180: WinMM device refresh drops active subscriptions

new-p14-180: FIXED

## Verdict: REAL

`MidiWinMM::updateDeviceList()` (`src/core/midi/MidiWinMM.cpp`) was `closeDevices()` + `openDevices()`, and on the base `closeDevices()` cleared `m_inputSubs` and `MidiWinMMOutput::clearDevices()` cleared the output subscriptions, so a refresh left every port showing a selection that no longer sent or received MIDI. Round 2's review found the remaining gap: nothing but a private, uncalled method reached the refresh, and the refresh did not bring the subscriptions, the ports' selections and the reconnect memory back into agreement.

## Round 3 fix (on top of rounds 1-2)

The cause is that the WinMM refresh did not do what a port-list change must do in this engine: MidiAlsaSeq's poll emits the port-list signals and then runs `m_reconnect.reconcile()` (`src/core/midi/MidiAlsaSeq.cpp:1178-1192`). A MidiPort drops a selection whose name left the client's list (`src/core/midi/MidiPort.cpp:497-544`), and `MidiReconnect::reconcile()` re-subscribes a lost assignment when its device is back (`src/core/midi/MidiReconnect.cpp:195-254`). The WinMM refresh now follows the same three steps:

- `include/MidiWinMMDeviceRefresh.h` (new, portable): `MidiWinMMDeviceRefresh::apply(client, inputSubs, emitChanged)`. (a) It keeps the input subscriptions whose device is still in `client.readablePorts()` and erases the rest (`retainPresent`). (b) It emits `readablePortsChanged()`/`writablePortsChanged()`. (c) It runs `client.reconnect().reconcile(readablePorts(), writablePorts())`.
- `include/MidiWinMMOutput.h`: `setDevices()` drops the output subscriptions of devices that are not in the new list (`dropSubscriptionsOfAbsentDevices()`), so the output follows the same rule; a device that stays keeps its route on its new handle.
- `src/core/midi/MidiWinMM.cpp`: `updateDeviceList()` is `closeDevices()`, `openDevices()` (opens and publishes, inputs not started), `MidiWinMMDeviceRefresh::apply(*this, m_inputSubs, ...)`, then `startInputDevices()`. Every edit of `m_inputSubs` (the prune, and the reconcile's re-subscribe through `MidiPort::subscribeReadablePort`) therefore happens while no reopened input is started, so no WinMM callback reads the map mid-edit. The constructor calls `openDevices()` then `startInputDevices()`, as before.
- `include/MidiWinMM.h`: `noticesPortChanges()` returns true. The `MidiClient.h`/`MidiReconnect.h` comments that said only ALSA does now name MidiWinMM's device-list poll too.
- Trigger (kept from round 2): `MidiWinMMDeviceWatch` and the 2 s `QTimer` on the GUI thread; WinMM has no device-change callback.

To get a red run that fails on an assertion instead of a missing symbol, the work is in two commits. `08d7df9cf1` is behaviour-neutral: it adds the hook, with a body that only emits the two signals, as `updateDeviceList()` did, and it adds `startInputDevices()`. The fix commit then gives the hook its behaviour, adds the output pruning and the `noticesPortChanges()` override, and updates the comments. Step 4b reverses only that fix diff.

Realtime: nothing new runs on the audio thread. `MidiWinMMOutput::processOutEvent()` is untouched. The pruning edits the GUI-side `m_subscriptions` and republishes through the existing `publishRoutes()` atomic routing. The refresh, the prune and the reconcile all run on the GUI thread that owns the timer. TSan does not run on this box, so the threading is reasoned from the code, not measured.

Old projects and saved data: no format is touched. A steady device list never refreshes, so nothing changes until the list actually changes.

## Test matrix

New target `MidiWinMMDeviceRefreshTest` (`tests/src/core/MidiWinMMDeviceRefreshTest.cpp`). `FakeWinMMClient` is a `QObject` + `MidiClient` with a scripted driver list. It uses the real `MidiWinMMDeviceWatch`, the real `MidiWinMMOutput` (non-threaded pump), the same `MidiWinMMDeviceRefresh::apply()` and MidiWinMM's own close/open/apply sequence. A real Duplex `MidiPort` is connected through `connectRPChanged`/`connectWPChanged`, with `Engine::init(true)` as in `MidiReconnectTest`. There are no timers, sleeps or threads: `poll()` is called directly.

| Path | Test |
| --- | --- |
| steady list: no refresh, queued output kept | `steadyDeviceListDoesNotRefresh` |
| device added: selections and routes kept, new handle used | `addedDeviceKeepsSelections` |
| device unplugged: selection, input and output subscriptions dropped, loss counted | `unpluggedDeviceDropsItsSubscription` |
| **reported workflow**: unplug then replug restores the selection, input subscription and output route (new handle) | `replugRestoresSelectionAndRoutes` |
| reconnect switched off: replugged device stays unselected and unrouted (no hidden routing) | `replugWithReconnectOffStaysUnselected` |
| one of two devices leaves: the other keeps its route | `refreshKeepsUnrelatedDeviceRoutesWhenOneLeaves` |
| supplement: the Windows client calls the hook and overrides `noticesPortChanges()` | `windowsClientDelegatesToTheRefresh` |

`MidiWinMMShortMessageTest` keeps the round-1 output regression `subscriptionSurvivesDeviceRefresh` unchanged. Its second case is now `subscriptionDroppedWhenDeviceLeaves` (`goneDeviceDropsItsSubscription`) under the new contract: the output layer drops a gone device's subscription, and the reconnect memory above it restores it. The round-2 `ScriptedClient` cases and the source-grep check were replaced by the target above, as the review asked. The `new-p9-276` mutation patch offsets in `tests/mutations/new-p9-276/` were moved for the two lines added above them in `MidiWinMMOutput.h`. `git apply --check` passes for all seven patches.

Supported platforms: `MidiWinMM.cpp` is compiled only with `LMMS_HAVE_WINMM`. It was type-checked here against a stub `windows.h`/`mmsystem.h`, which is weaker evidence than a Windows build.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-180.r3/logs`)

- RED, first run (tests written on top of hook commit `08d7df9cf1`, with no fix in the tree): `cmake --build build --target rebuild_cache` EXIT=0 (`configure-2.log`; the new target was not known yet). Then `cmake --build build --target MidiWinMMDeviceRefreshTest MidiWinMMShortMessageTest -j4` EXIT=0 (`build-1-red.log`), and `cd build/tests && ctest -R '^MidiWinMM(DeviceRefresh|ShortMessage)Test$' --output-on-failure` EXIT=8 (`test-1-red.log`).
- Windows body type check: `c++ -I<logs>/winmm-shim -DLMMS_HAVE_WINMM -fsyntax-only <flags from shim-cmd.txt> src/core/midi/MidiWinMM.cpp` EXIT=0 (`build-3-winmm-typecheck.log`, empty). The same command with `-E` shows the compiled body contains `MidiWinMMDeviceRefresh::apply` (1), `startInputDevices` (4) and the `noticesPortChanges() const override` (1), so the hook template is instantiated on `MidiWinMM`'s `SubMap`. This is a stub, not a Windows build.
- GREEN: `cmake --build build --target zene MidiWinMMDeviceRefreshTest MidiWinMMShortMessageTest MidiReconnectTest MidiInputGateTest -j4` EXIT=0 (`build-2-green.log`). `cd build/tests && ctest -R '^(MidiWinMMDeviceRefreshTest|MidiWinMMShortMessageTest|MidiReconnectTest|MidiInputGateTest)$' --output-on-failure` EXIT=0, `100% tests passed out of 4` (`test-2-green.log`).
- 4b, where `fix.patch` = `git diff -- include/MidiClient.h include/MidiReconnect.h include/MidiWinMM.h include/MidiWinMMDeviceRefresh.h include/MidiWinMMOutput.h` (162 lines, sha256 `10293b4d…1850`):
  - `git apply -R fix.patch` EXIT=0.
  - `cmake --build build --target zene MidiWinMMDeviceRefreshTest MidiWinMMShortMessageTest -j4` EXIT=0 (`build-4-reversed.log`).
  - ctest on the two targets EXIT=8, `0% tests passed, 2 tests failed out of 2` (`test-4-reversed.log`). The failures:
    - `MidiWinMMDeviceRefreshTest::unpluggedDeviceDropsItsSubscription()` `'rig.client.inputSubscribers(kKeys).isEmpty()' returned FALSE`
    - `replugRestoresSelectionAndRoutes()` `'rig.readSelected(kKeys)' returned FALSE`
    - `replugWithReconnectOffStaysUnselected()` `'rig.client.inputSubscribers(kKeys).isEmpty()' returned FALSE`
    - `windowsClientDelegatesToTheRefresh()` (the `noticesPortChanges` assertion)
    - `MidiWinMMShortMessageTest::subscriptionDroppedWhenDeviceLeaves()` (Actual 1, Expected 0)
  - `git apply fix.patch` EXIT=0.
  - The same build EXIT=0 (`build-5-green.log`).
  - ctest EXIT=0, `100% tests passed out of 2` (`test-5-green.log`).
- Mutation patches: `git apply --check -v` EXIT=0 for all seven `tests/mutations/new-p9-276/*.patch` after the offset update. The mutation runner itself was not re-run.
- Gates: `python3 .../feature_check.py <worktree>` first gave EXIT=1 (`gate-1.log`): `fork-sources`/`all-sources-reproduce` failed only because the new test file was untracked and the manifests derive from git. After commit `7261f24466` it gave EXIT=0, RESULT PASS, with every row PASS and complexity/file-length "no new item in your files" (`gate-2.log`).

## Self-check

- **Fails without the fix, passes with it:** with `fix.patch` (the five product headers) reversed, the ctest run on `MidiWinMMDeviceRefreshTest` + `MidiWinMMShortMessageTest` exits 8. It fails on the reported behaviour: after unplug and replug, `rig.readSelected(kKeys)` is FALSE (`test-4-reversed.log`), and an unplugged device's input subscription stays in the client. With the patch re-applied it exits 0 (`test-5-green.log`). The red build succeeded (`build-4-reversed.log` EXIT=0), so the failures are assertions, not missing symbols. The hook that the test calls was committed behaviour-neutral in `08d7df9cf1`, and only the behaviour is reversed.
- **Deterministic:** the seams are `MidiWinMMDeviceWatch::poll()`, called directly with a scripted driver list (`FakeWinMMClient::setDriver`), and `MidiWinMMOutput` in non-threaded mode drained by `drainForTesting()`. Handles are counters from `0x100`, and the reconnect mode is set with `reconnect().setEnabled()`, so no config file is read. There are no timers, sleeps, threads or waits. The 2 s `QTimer` exists only in the Windows client and is not run by any test.
- **At the cause and complete:**
  - `updateDeviceList()` is the only path that closes and reopens devices, and its only caller is the device watch (`MidiWinMM.cpp` constructor).
  - `MidiWinMMDeviceRefresh::apply` has that one production caller. `MidiWinMMOutput::setDevices()` has one production caller, `openDevices()` (`MidiWinMM.cpp:333`); the others are tests.
  - Input and output follow the same rule: input via `retainPresent`, output via `dropSubscriptionsOfAbsentDevices`.
  - The ALSA sibling already does signals then reconcile (`MidiAlsaSeq.cpp:1178-1192`), and WinMM now matches it, including `noticesPortChanges()`.
  - `noticesPortChanges()` feeds `noticeName()` (`ControlCommandsMidiReconnectShared.h:75`), so a WinMM build now reports `polled`, which is the honest answer now that it polls. `ControlMidiReconnectSharedTest.cpp:100` asserts `none` for the dummy client, which is unchanged.
  - `removePort()`/`applyPortMode()` are unchanged.
  - The Windows TU was only type-checked against a stub. It was not built or run on Windows.
- **No collateral damage:**
  - No project or saved-data format is touched.
  - A steady device list never refreshes (`steadyDeviceListDoesNotRefresh`), so behaviour is unchanged until the list changes.
  - No limit or check was added. `MidiReconnectTest`, `MidiInputGateTest` and `MidiWinMMShortMessageTest` still pass (`test-2-green.log`).
  - Nothing new runs on the audio thread, and no control command was added.
  - The round-2 output case was renamed to `subscriptionDroppedWhenDeviceLeaves`. Its contract changed on purpose, as the review asked, because a gone device's subscription is now dropped. The unchanged round-1 case `subscriptionSurvivesDeviceRefresh` still passes.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is FIXED.

## Other findings

- `MidiWinMM::subscribeReadablePort()`/`removePort()`/`applyPortMode()`, called from the GUI at any time, still edit `m_inputSubs` while a started input's WinMM callback may read it in `handleInputEvent()`. This race predates the cluster (new-p9-277) and is not changed here. The refresh itself now edits the map only while no reopened input is started.
- Whether `midiInGetNumDevs()` changes live on hot-plug on every Windows version was not verified (no Windows host). If it does not, the poll sees no change and nothing happens.
- A device that fails `midiInOpen` (in use elsewhere) is absent from `readablePorts()`, so a refresh drops a subscription to it, exactly as a gone device's. The reconnect memory restores it when it opens again.
- Follow-up suggestion (not done here): every client that answers `noticesPortChanges()` true must emit then reconcile. A small shared `MidiClient` helper used by both MidiAlsaSeq and MidiWinMM would make that impossible to forget.

Delegation:
- Sonnet wrote `MidiWinMMDeviceRefreshTest.cpp` from my design, did its CMake, fork-sources, all-sources and upstream registration, updated the companion header and its wrappers, and ran the first red build and test.
- Haiku ran the green build and ctest (`build-2`/`test-2`), and then the 4b reversal: patch, reversed build and test, re-apply, green build and test.
- I wrote the product fix, the hook commit and the mutation offsets, reviewed the test and changed `unplug`/`replug` to return bool, ran the stub type check and the gates, and verified every reported exit code and FAIL line against the logs.
- DeepSeek was unavailable this session.

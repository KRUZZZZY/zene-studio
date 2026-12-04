FIXED

# Cluster new-p14-180: WinMM device refresh drops active subscriptions

## Verdict: REAL (two defects, both fixed)

1. **Subscriptions dropped by the refresh** (round 1, commit 2731571c43). `updateDeviceList()` = `closeDevices()` + `openDevices()` (`src/core/midi/MidiWinMM.cpp`); `closeDevices()` cleared `m_inputSubs` and `MidiWinMMOutput::clearDevices()` cleared `m_subscriptions` (`include/MidiWinMMOutput.h`), and reopening never restored them. Both maps are keyed by device *name*, so they now survive; `removePort()`/`applyPortMode()` still drop a port's entries.
2. **No path ever called the refresh** (round 2, review point `missing-path`). `updateDeviceList()` is private (`include/MidiWinMM.h`) and had no caller, so a device-list change was never noticed and the refresh could not run at all.

## Round 2 fix (notification -> refresh)

WinMM has no device-change callback, so the client polls (a WM_DEVICECHANGE hook would need a native window/event filter, which cannot be tested here):

- `include/MidiWinMMDeviceWatch.h` (new, portable): `MidiWinMMDeviceWatch(probe, refresh)`. `prime()` remembers the list the client just opened; `poll()` compares a fresh reading with it and calls `refresh` once on a difference, nothing on an identical list (so a steady list never closes a device or discards queued output).
- `include/MidiWinMM.h` / `src/core/midi/MidiWinMM.cpp`: `MidiWinMM` owns the watch and a `QTimer` (`DeviceWatchIntervalMs` = 2000). The constructor primes the watch after `openDevices()` and polls it from the timer; the destructor stops the timer before `closeDevices()`. The probe `probeDeviceNames()` returns `in:`/`out:` prefixed names of every WinMM device (prefixes so a name moving between input and output counts as a change); the refresh is `updateDeviceList()`, which then emits `readablePortsChanged()`/`writablePortsChanged()` as before.
- Safe refresh: everything runs on the GUI thread that owns the timer (the same thread that already runs `subscribe*`/`removePort`); nothing runs on the audio thread. `openDevices()` now calls `midiInStart` only after the device map is complete (previously each input was started while later ones were still being inserted into `m_inputDevices`, which the WinMM callback thread reads); with refreshes now happening while MIDI flows, that window is closed. TSan does not run here: this is reasoning, not a measurement.

## Test matrix (`tests/src/core/MidiWinMMShortMessageTest.cpp`, bodies in `tests/src/core/MidiWinMMSubscriptionRefreshTest.h`)

| Path | Test |
| --- | --- |
| subscription survives refresh (round 1, kept) | `subscriptionSurvivesDeviceRefresh` |
| device gone / returns / explicit unsubscribe (round 1, kept) | `subscriptionFollowsDeviceAcrossRefresh` |
| steady list: no refresh, queued output kept | `steadyDeviceListDoesNotRefresh` |
| notification -> refresh -> route kept, event on the new handle | `deviceListChangeRefreshesAndKeepsRoutes` |
| real client owns the watch, polls it from a timer, refreshes via `updateDeviceList()`, primes it | `clientPollsTheWatchAndRefreshes` |

The two new behaviour tests drive `MidiWinMMDeviceWatch::poll()` with scripted name lists on a `ScriptedClient` (probe = a name list the test sets, refresh = `clearDevices()` + `setDevices()` on the production `MidiWinMMOutput`, non-threaded pump): no timers, sleeps or threads. `MidiWinMM.cpp` is compiled out on Linux (`LMMS_HAVE_WINMM`), so `clientPollsTheWatchAndRefreshes` is a source-wiring check (whitespace-stripped text of `MidiWinMM.cpp` via `ZENE_SOURCE_DIR`, the shape p14-179 used). It is the only test that fails on the red run, and it fails on its content assertion; the behaviour tests cannot fail on the base because the watch is new code, which is the honest limit of the red proof.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-180.r2/logs`)

- RED (watch header + tests present, `MidiWinMM.{h,cpp}` not yet wired): `cmake --build build --target MidiWinMMShortMessageTest -j4` EXIT=0 (`build-1-red.log`); `cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure` EXIT=8 (`test-1-red.log`): `FAIL! clientPollsTheWatchAndRefreshes() 'text.contains(...m_deviceWatch([this]{returnprobeDeviceNames();}...)' returned FALSE`; 18 passed, 1 failed.
- Windows body type check against a stub of `windows.h`/`mmsystem.h` (`winmm-shim/`, flags from compile_commands.json, `-DLMMS_HAVE_WINMM -fsyntax-only`): EXIT=0 (`build-2-winmm-typecheck.log`, empty). Weak evidence: a stub, not a Windows build.
- GREEN: `cmake --build build --target zene MidiWinMMShortMessageTest -j4` EXIT=0 (`build-3-green.log`); `cmake --build build --target MidiInputGateTest -j4` EXIT=0 (`build-4-gate.log`); `cd build/tests && ctest -R 'MidiWinMM|MidiInputGate' --output-on-failure` EXIT=0, 2/2 passed (`test-4-green.log`). A first run (`test-3-green.log`) exited 8 only because `MidiInputGateTest` was not built yet ("Not Run").
- 4b (`git diff -- include/MidiWinMM.h src > logs/fix.patch`): `git apply -R logs/fix.patch` EXIT=0; build EXIT=0 (`build-5-reversed.log`); ctest EXIT=8 (`test-5-reversed.log`, 18 passed, 1 failed: `clientPollsTheWatchAndRefreshes`); `git apply logs/fix.patch` EXIT=0; build `zene MidiWinMMShortMessageTest` EXIT=0 (`build-6-green.log`); ctest EXIT=0 (`test-6-green.log`).
- Round-1 evidence (kept, other log folder `new-p14-180.r1`): the subscription tests failed on the base (exit 8, `drainForTesting()` 0, expected 1) and passed with the fix.

## Other findings

- WinMM may not report hot-plugged devices to a running process until its handles are closed or the process restarts on some Windows versions; whether `midiInGetNumDevs()` changes live was not verified (no Windows host). If it does not, the poll sees no change and behaves as before.
- `MidiWinMM::handleInputEvent` (WinMM callback thread) still reads `m_inputSubs` while the GUI thread edits it (cluster new-p9-277, BLOCKED there); not changed.
- Devices that fail `midiInOpen` (in use elsewhere) are in the probe but not in `m_inputDevices`; they are retried on the next real list change only.

Delegation: none. Haiku was unavailable (plan limit); the builds, test runs and edits were small and done directly. DeepSeek was not used.

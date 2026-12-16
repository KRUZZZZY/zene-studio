FIXED

# Cluster new-p9-275: JACK can read an input port before it is registered

**Verdict: FIXED.** `MidiJack`'s constructor published the client to `AudioJack` before registering its ports, and `JackMidiRead()` passed that (possibly null) port to `jack_port_get_buffer()` unconditionally. The client is now published only after its ports exist, and the read returns when there is no input port.

Round 1's regression was sent back as test-proves-nothing: it assumed no port could be registered (a host JACK server registers one, and the test then failed on the fix), and it never reached the publication the finding names. Both points are addressed below with two deterministic tests and a live-server run.

## What round 2 changed

- The constructor's JACK work now has a one-shot stand-in (`include/MidiJack.h:83-89`, `src/core/midi/MidiJack.cpp:185-191`): it supplies the ports `jack_port_register()` would have returned and, optionally, the `AudioJack` the construction publishes into, opening no client and activating nothing. It is applied at the registration point (`:136-143`), so a test holds "both ports exist" and "no port yet" on any box, server or not.
- The publication step is the private `publishToAudioJack()` (`src/core/midi/MidiJack.cpp:169-182`) with a probe at `:174` that records the ports visible at that instant.
- `AudioJack::addMidiClient()` publishes behind `publishesMidiClients()` (`include/AudioJack.h:163-168`, used at `src/core/audio/AudioJack.cpp:167`): `m_client != nullptr` in the product, and openable for a test (`acceptMidiClientForTesting`, `:91`). So the order test observes the real store (`midiClientForTesting()`, `:93`), not a stand-in for it. Nothing fake reaches libjack: the published client registers no ports, so `~MidiJack` never calls `jack_port_unregister()`, and the device's `m_client` is genuinely null.
- The old slot `jackReadWithoutARegisteredInputPortTouchesNothing` is replaced by `jackReadWithoutAnInputPortTouchesNothing` (`tests/src/core/MidiInputGateTest.cpp:163`) and `publishesToAudioJackOnlyAfterBothPortsExist` (`:179`).

## The defect, with line evidence (line numbers before this cluster)

- `src/core/midi/MidiJack.cpp:83` (base): `m_jackAudio->addMidiClient(this);` — in shared-audio mode the client became visible to `AudioJack` here, before any port existed.
- `src/core/audio/AudioJack.cpp:169`: that call stores into `std::atomic<MidiJack*> m_midiClient` (`include/AudioJack.h:160`), and `src/core/audio/AudioJack.cpp:440-443` runs `m_midiClient.load()->JackMidiRead(nframes)` from the process callback as soon as it is non-null.
- `src/core/midi/MidiJack.cpp:102-110` (base): `m_input_port` was registered only after the publication, and `jack_activate()` follows regardless of whether registration succeeded.
- `src/core/midi/MidiJack.cpp:191` (base): `void* port_buf = jack_port_get_buffer(m_input_port, nframes);` — no null check, while its sibling `JackMidiWrite()` has guarded its own port since the E25 work (`:260` base, `:271` now).
- `src/3rdparty/jack2/common/JackAPI.cpp:358-369`: `jack_port_get_buffer()` answers a null port with `jack_error("jack_port_get_buffer called with an incorrect port %ld")` and returns NULL — an I/O call from the realtime callback on every cycle; a libjack without that check dereferences it.
- The destructor (`src/core/midi/MidiJack.cpp:131`) has always removed the client *before* unregistering. The constructor did the opposite; that teardown order is the contract it now follows (`:166`).

Reachability, honestly: the publication window at `:83` base needs `AudioJack`'s client to be active while `MidiJack` is constructed, and I found no path on this branch that does that (`AudioEngine::initDevices()` orders device-then-MIDI-client, `src/core/AudioEngine.cpp:794-810`, and activation comes later in `AudioJack::startProcessingImpl()`, `src/core/audio/AudioJack.cpp:333-340`). The half that is open on every path is the null read: `jack_port_register()` returns NULL when it fails and the constructor activates anyway, so from the first callback on, `JackMidiRead()` handed that null port to JACK. The RED runs below execute exactly that.

## Test matrix

| Path | Coverage |
| --- | --- |
| Normal path (a registered port is read) | Body unchanged when a port exists; `MidiOutQueueTest` and `MidiJackOutScheduleTest` still pass. Not driven here: no server in the fixture, and a real port cannot be fabricated safely. |
| Failure path (no port: failed registration / publication window) | `jackReadWithoutAnInputPortTouchesNothing`, with the stand-in holding "no port" on any box. |
| Reconfiguration (shared-audio publication order) | `publishesToAudioJackOnlyAfterBothPortsExist`: a real `AudioJack`, the real `addMidiClient()` store, and the probe's ports at that instant. |
| Exhaustion | Not applicable: the added check is one pointer compare before any buffer access; nothing new is queued or bounded. |
| Audio-thread constraints | `JackMidiRead()` runs in the JACK callbacks. The check is a load and a compare; it removes a `jack_error()` (I/O) the old path produced per cycle. No allocation, lock, wait or log added. |
| Supported platforms | Both tests live in the file's existing `#ifdef LMMS_HAVE_JACK` block; the seams are `#ifdef LMMS_TESTING` (compiled into `lmmsobjs` only when `BUILD_TESTING`, `tests/CMakeLists.txt:11-13`). No Qt-6-only API. |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-275.r2/logs/`. Every ctest ran from `build/tests` and executed the named tests (never zero). `JACK_DEFAULT_SERVER=zene-np9275-dummy` points at an isolated `jackd -d dummy` I started and stopped; `jack_probe.py` reported `client_open: OK`, `sample_rate: 48000` while it ran, and `FAILED` once it was stopped.

| Stage | Command | Exit |
| --- | --- | ---: |
| Build after the seam (`zene`, test) | `cmake --build . --target zene MidiInputGateTest MidiJackOutScheduleTest MidiOutQueueTest -j4` → `build-1.log` | 0 |
| GREEN, no server | `ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-1.log` | 0 |
| GREEN, live dummy server | `JACK_DEFAULT_SERVER=zene-np9275-dummy ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-2-live-jack-server.log` | 0 |
| GREEN, functions, live server | `JACK_DEFAULT_SERVER=… ./MidiInputGateTest jackReadWithoutAnInputPortTouchesNothing publishesOnlyAfterBothPortsExist jackReadAfterStopInputTouchesNothing` → `test-3-functions-with-live-server.log` (5 passed, 0 failed) | 0 |
| Strengthened seam build | `cmake --build . --target zene MidiInputGateTest -j4` → `build-4-stronger-seam.log` | 0 |
| GREEN, final tests, no server | `ctest -R '^MidiInputGateTest$'` → `test-11-green-stronger-seam.log` | 0 |
| GREEN, final tests, live server | `JACK_DEFAULT_SERVER=… ctest -R '^MidiInputGateTest$'` → `test-13-green-live-server-stronger-seam.log`; all functions → `test-14-all-functions-live-server.log` (9 passed, 0 failed) | 0 |
| Reversal written | `git diff -- src/core/midi/MidiJack.cpp > …/logs/unfix.patch` (`DIFF_EXIT=0`) | 0 |
| RED build (publication moved back before the ports, guard removed) | `cmake --build . --target MidiInputGateTest -j4` → `build-5-red-final.log` | 0 |
| RED, no server | `ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-15-red-no-server-final.log` | **8** |
| RED, live server | `JACK_DEFAULT_SERVER=… ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-16-red-live-server-final.log` | **8** |
| RED, functions, live server | `JACK_DEFAULT_SERVER=… ./MidiInputGateTest <the two tests>` → `test-17-red-functions-final.log` (2 passed, 2 failed) | **2** |
| Fix restored | `git apply -R …/logs/unfix.patch` (`RESTORE_EXIT=0`) | 0 |
| GREEN build (`zene` + 3 tests) | `cmake --build . --target zene MidiInputGateTest MidiJackOutScheduleTest MidiOutQueueTest -j4` → `build-6-green-final.log` | 0 |
| GREEN, no server | `ctest -R '^MidiInputGateTest$'` → `test-18-green-no-server-final.log` | 0 |
| GREEN, live server | `JACK_DEFAULT_SERVER=… ctest -R '^MidiInputGateTest$'` → `test-19-green-live-server-final.log` | 0 |
| GREEN, functions, live server | `JACK_DEFAULT_SERVER=… ./MidiInputGateTest <the two tests>` → `test-20-green-functions-final.log` (4 passed, 0 failed) | 0 |
| Family (3 tests) | `ctest -R '^(MidiInputGateTest\|MidiJackOutScheduleTest\|MidiOutQueueTest)$'` → `test-21-green-family-final.log` | 0 |
| Gates | `python3 …/qwen/feature_check.py <worktree>` → `feature-check-1.log` (`RESULT: PASS`, 8/8 rows) | 0 |

RED output (identical in both environments, `test-15` and `test-16`):

```
FAIL!  : MidiInputGateTest::jackReadWithoutAnInputPortTouchesNothing() 'client.inputReadsForTesting() == 0' returned FALSE. (JackMidiRead dispatched with no input port)
FAIL!  : MidiInputGateTest::publishesToAudioJackOnlyAfterBothPortsExist() 'record.input == standInInput' returned FALSE. (the client was published before "MIDI in" was registered)
0% tests passed, 1 tests failed out of 1
TEST_EXIT=8
```

In the reversed state the order test still passes `midiClientForTesting() == &client` and `record.calls == 1`, and fails only on the ports — i.e. the store happened while the ports were still null, which is the reported defect.

## Self-check

1. **The regression tests FAIL with the product change reversed and PASS with it.** Reversed (`unfix.patch`: `publishToAudioJack()` moved ahead of the registration, null guard removed; the seams stay): build `EXIT=0`, `ctest` `TEST_EXIT=8` with no server and `TEST_EXIT=8` with the live dummy server; the two functions alone exit `2`. Restored (`git apply -R`, `EXIT=0`), rebuilt (`EXIT=0`): `TEST_EXIT=0`, `TEST_EXIT=0` with the live server, functions `EXIT=0`. Both RED failures are the new assertions, not build or link errors.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** Both tests are single-threaded and open no JACK client. The seam injects the exact state (`useStandInForNextConstruction`), the probe is a plain function pointer with a `void*` context, and the device construction is pinned to a server name nobody runs (`JACK_DEFAULT_SERVER` saved and restored inside the test, `AudioJackPortRestartTest`'s convention), so `AudioJack` cannot open one. Proven in both environments: no server (`test-11`, `test-18`) and a live dummy server (`test-13`, `test-19`), the second being the state that broke round 1's test.
3. **The fix is at the cause and complete.** The publication is the last step of the constructor (`src/core/midi/MidiJack.cpp:166`), matching the destructor's remove-then-unregister order (`:131`). Callers of `JackMidiRead()` — the standalone callback (`:45-56`), `AudioJack::processCallback` (`src/core/audio/AudioJack.cpp:440-443`) and the tests — all meet the guard at `:272`. `addMidiClient()` has one caller (`:180` in `publishToAudioJack()`), so the reorder cannot reach anything else. Siblings: `JackMidiWrite()` already had the same output guard (`:271`), so input and output agree; `AudioJack::addMidiClient` keeps its product behaviour exactly (`m_client != nullptr`, `AudioJack.cpp:167`).
4. **No collateral damage.** No save format, model, project field, command or undo path changed. No new limit exists, so no caller can be newly rejected; with a real port the read body is unchanged. Verification: `MidiInputGateTest`, `MidiJackOutScheduleTest`, `MidiOutQueueTest` all pass (`test-21`, `EXIT=0`) and `zene` links (`build-6`, `EXIT=0`). The only behavioural diffs are the publication position and the null-port early return.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED runs show the defect executing in the product's own publication path and input dispatch.

## Other findings

- `src/core/midi/MidiJack.cpp:134`: the destructor unregisters `m_input_port` without the `!= nullptr` test its output sibling uses (`:138`). Harmless with jack2 (it validates the id and returns `-1`), but it prints a misleading "Failed to unregister jack midi input" in the failure mode this cluster hardens. Left unchanged to keep behaviour outside the bug as it was.
- `src/core/audio/AudioJack.cpp:140-146` (`restartAfterZombified`): a zombified client is replaced and reactivated, but `MidiJack` re-registers nothing, so its ports belong to the closed client and are handed to the new one. A stale-port defect, not a null-port one; the guard here does not cover it.
- The finding's `when` (a callback between `addMidiClient()` and port registration) was not reproduced: no path on this branch has `AudioJack`'s client active while `MidiJack` is constructed. Both halves are fixed; the ordering one is held by the order test, not by a reproduced crash.

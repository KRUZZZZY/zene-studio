FIXED

# Cluster new-p21-239: MidiClient destructor touches ports that may already be destroyed

Verdict: FIXED. The sequential-teardown claim in the finding is FALSE-POSITIVE on this code, but the registration pairing it depends on was one duplicate-add away from being real: `MidiClient::addPort` pushed unconditionally while `removePort` erased only the first match, so a double registration stranded one dangling entry that `~MidiClient` later dereferenced. The base now keeps add/remove strictly one-to-one.

## Evidence

Normal (non-duplicated) teardown is already safe, which is why this needed the duplicate path to reproduce:

- `src/core/midi/MidiClient.cpp:41` - `~MidiClient` calls `port->invalidateCilent()` on every registered port. Survivors are rebound to the static dummy at `src/core/midi/MidiPort.cpp:648` (`m_midiClient = &s_dummyClient;`, `s_dummyClient` at `MidiPort.cpp:45`), so a late `~MidiPort` removes from the dummy, not freed memory. `src/core/MidiClock.cpp:115` documents that the never-destroyed clock port relies on exactly this.
- `src/core/midi/MidiPort.cpp:77` - every port self-registers in its constructor (`m_midiClient->addPort(this)`); `MidiPort.cpp:143` - every port self-unregisters in its destructor (`m_midiClient->removePort(this)`), preceded by `reconnect().forgetPort(this)` at `:140`.
- `src/core/Engine.cpp:130` - `s_song->clearProject()` destroys track-owned ports while the client is still alive; `~AudioEngine` (`src/core/AudioEngine.cpp:625`) deletes `m_midiClient` only afterwards, and `Engine::destroy` calls `stopInput()` (`Engine.cpp:122`) and `McuSurface::disconnect()` (`Engine.cpp:126`) before that.

The concrete defect (the only path that breaks the pairing):

- `src/core/midi/MidiClient.cpp:100` (before fix) - `addPort` was an unconditional `push_back`; `removePort` erased only the first `std::find` match. A second `addPort` of the same pointer left one entry behind after the destructor's single `removePort`, and `~MidiClient` then called `invalidateCilent()` on freed memory. No current caller double-adds (only `MidiPort.cpp:77` and the test seam `MidiPort.cpp:635` call `addPort`, each exactly once per registration), so this is hardening of the load-bearing pairing, not a live crash.

Fix (`src/core/midi/MidiClient.cpp`, both functions):

- `addPort`: refuse a duplicate registration (`std::find` check before `push_back`), so add/remove stay one-to-one.
- `removePort`: erase every entry for the port (`std::remove` + range erase) instead of only the first, so any pre-existing duplicate is cleared too. Subclass dispatch is untouched: `MidiAlsaSeq::removePort` (`src/core/midi/MidiAlsaSeq.cpp:750`), `MidiApple::removePort` (`src/core/midi/MidiApple.cpp:157`) and `MidiWinMM::removePort` (`src/core/midi/MidiWinMM.cpp:107`) all still funnel into the base.

Registration: `src/core/midi/MidiClient.cpp` is an inherited file, recorded in `tests/upstream-modifications.txt` in the same commit; the file ends with a newline.

## Regression test

`tests/src/core/MidiReconnectTest.cpp` - new slot `aDoubleRegisteredPortLeavesNoDanglingEntry` (plus a `registrationsOf()` probe on the existing `FakeMidiClient`, reading the protected base list through the derived test class). The slot registers a port (constructor add), adds it again, performs the single `removePort` the destructor would make, and asserts zero registrations remain. Deterministic, no timing, no sleeps, no threads.

Red/green proof (procedure step 4b), recorded with exact commands:

- `git diff -- src/core/midi/MidiClient.cpp > .../logs/fix.patch` then `git apply -R .../logs/fix.patch` - EXIT=0; rebuild `cmake --build build --target MidiReconnectTest -j4` - BUILD_EXIT=0; run `QT_QPA_PLATFORM=offscreen ./MidiReconnectTest -v2 aDoubleRegisteredPortLeavesNoDanglingEntry` - EXIT=1, `Actual (client.registrationsOf(address)): 1 / Expected (0)` (`.../logs/test-red-proof.log`).
- `git apply .../logs/fix.patch` - EXIT=0; rebuild - BUILD_EXIT=0; same run - EXIT=0, PASS (`.../logs/test-green-proof.log`).

Family suite (run from `build/tests`): `ctest -R 'MidiReconnectTest|MidiSurfaceInputTest|MidiAlsaSeqShutdownTest' --output-on-failure` - EXIT=0, 3 passed (`.../logs/test-family-final.log`). `zene` rebuilt clean - EXIT=0 (`.../logs/build-final.log`). Gates: `python3 .../feature_check.py <worktree>` - EXIT=0, all 8 rows PASS (`.../logs/feature-check-1.log`).

## Self-check

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." Done as above: red EXIT=1 (`test-red-proof.log`), green EXIT=0 (`test-green-proof.log`), both after a full rebuild of `MidiReconnectTest`.
- "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)." The slot is single-threaded synchronous code over a synthetic `FakeMidiClient`; the seam is the `registrationsOf()` probe on the derived test client reading `m_midiPorts` directly. No clocks, no sleeps, no threads.
- "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent." Callers of `addPort`: `MidiPort.cpp:77` (constructor) and `MidiPort.cpp:635` (`rebindClientForTest`, which removes before adding at `:633`) - both register exactly once, and the dedupe is a no-op for them. Callers of `removePort`: `MidiPort::~MidiPort` (`:143`) and the three subclass overrides (`MidiAlsaSeq.cpp:750`, `MidiApple.cpp:157`, `MidiWinMM.cpp:107`), all of which still call the base; virtual dispatch is unchanged. No subclass overrides `addPort`. `invalidateCilent` semantics are untouched, so `MidiClock`'s leaked output port (`MidiClock.cpp:159`) and surviving surface ports (`include/MidiSurfaceInput.h:63`) keep their dummy-rebind behaviour.
- "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it." No saved-data or project-format change; the change only affects in-memory registration bookkeeping. The duplicate refusal cannot hit a legitimate caller because no caller registers a port twice (verified by the greps above), and `removePort`'s erase-all is a superset of the old first-match erase for the normal single-entry case.
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it." Verdict is FIXED, not either of those; the normal-order safety evidence is cited above under "Evidence" regardless.

Realtime/undo/commands: nothing added runs on the audio thread; `addPort`/`removePort` run on construction/destruction (main/UI thread), and the change adds no allocation, lock, I/O or signal there beyond the existing `push_back`/`erase`. No control command added; no undo interaction.

## Other findings

- Concurrent dispatch window (not fixed here, out of scope): `m_midiPorts` has no lock, and `MidiClientRaw::processParsedEvent` (`src/core/midi/MidiClient.cpp:325`) iterates it on the reader thread while `~MidiPort` erases on the main thread. Shutdown safety comes from `stopInput()`/worker-join, which explicitly does not cover `MidiOss`/`MidiSndio` (`include/MidiClient.h:154`). That is a separate threading concern from this finding's destructor-order claim.

FIXED

# Cluster new-p9-275: JACK can read an input port before it is registered

**Verdict: FIXED.** `MidiJack`'s constructor published the client to `AudioJack` before it registered its ports, and `JackMidiRead()` passed that (possibly null) port to `jack_port_get_buffer()` unconditionally. The client is now published only after its ports exist, and the read returns when there is no input port. The regression fails without the product change (`TEST_EXIT=8`, and libjack2 itself answers `jack_port_get_buffer called with an incorrect port 0`) and passes with it (`TEST_EXIT=0`).

## The defect, with line evidence (line numbers before the fix)

- `src/core/midi/MidiJack.cpp:83` (before): `m_jackAudio->addMidiClient(this);` — in shared-audio mode the client handed itself to `AudioJack` here, before any port existed.
- `src/core/audio/AudioJack.cpp:165-171`: `addMidiClient()` stores that pointer in `std::atomic<MidiJack*> m_midiClient` (`include/AudioJack.h:150`).
- `src/core/audio/AudioJack.cpp:440-443`: the JACK process callback runs `m_midiClient.load()->JackMidiRead(nframes)` as soon as that pointer is non-null.
- `src/core/midi/MidiJack.cpp:102-110` (before): `m_input_port` was registered only after the publication, and `jack_activate()` follows it regardless of whether the registration succeeded.
- `src/core/midi/MidiJack.cpp:191` (before): `void* port_buf = jack_port_get_buffer(m_input_port, nframes);` — no null check, while its sibling `JackMidiWrite()` has guarded its own port since the E25 work (`src/core/midi/MidiJack.cpp:260` before, `:271` now: `if( m_output_port != nullptr )`).
- `src/3rdparty/jack2/common/JackAPI.cpp:358-369`: `jack_port_get_buffer()` answers a null port with `jack_error("jack_port_get_buffer called with an incorrect port %ld")` and returns NULL — an error from the realtime callback on every cycle, plus a null buffer handed to `jack_midi_get_event_count()`. A libjack without that check (jack1) dereferences the port instead.
- `src/core/midi/MidiJack.cpp:131` (now), the destructor, has always removed the client *before* unregistering the ports. The constructor and destructor disagreed about the order; that teardown order is the contract the constructor now follows.

Reachability, stated honestly. The publication window at `:83` (ports at `:102-110`) can only be *observed* by a callback that runs while the constructor is between those two statements, and that needs the shared client to be active at construction time. On this branch I could not build that case: `AudioEngine::initDevices()` (`src/core/AudioEngine.cpp:794-810`) builds the audio device before the MIDI client, and the shared client is only activated afterwards, in `AudioJack::startProcessingImpl()` (`src/core/audio/AudioJack.cpp:333-340`), so the cold-start window happens to be closed. The second half of the same defect is not closed on any path: `jack_port_register()` returns NULL when it fails, and the constructor activates the client regardless (`src/core/midi/MidiJack.cpp:102-110`), so from the first callback on, `JackMidiRead()` hands that null port to `jack_port_get_buffer()`. The RED run below is exactly this state, and libjack's own log line proves the null port reached the API. The finding is therefore REAL as a null-port read on the product's own realtime callback path; the publication order is fixed too — it is the other way the same null is observed, and publishing after registration is what gives the port writes their happens-before edge to the callback thread.

## The fix

- `src/core/midi/MidiJack.cpp:113-122`: `addMidiClient(this)` moved after port registration and activation, with the reason in a comment. Publishing last is also what makes the port pointers visible to the callback thread: `m_midiClient` is a `std::atomic<MidiJack*>` whose store (`AudioJack.cpp:169`) and load (`AudioJack.cpp:441`) use the default sequentially consistent order, so the registration happens-before the callback that observes the pointer.
- `src/core/midi/MidiJack.cpp:194-197`: `JackMidiRead()` returns when `m_input_port == nullptr`, mirroring the existing output guard in `JackMidiWrite()`. One pointer compare: no allocation, no lock, no log, no wait — realtime safe, and it removes libjack's `jack_error()` from the realtime callback, which the pre-fix path triggered every cycle.
- `tests/src/core/MidiInputGateTest.cpp`: new slot `jackReadWithoutARegisteredInputPortTouchesNothing()`. It runs in the existing JACK input test file (already registered in `tests/fork-sources.txt:2489`); no new test file, no CMake change.
- `tests/upstream-modifications.txt:111`: the inherited `src/core/midi/MidiJack.cpp` entry now carries the cluster note and the test name.

## Test matrix

| Path | Coverage |
| --- | --- |
| Normal path (a registered port is read and its events parsed) | Body unchanged when the port exists; `JackMidiWrite()` shows the same shape and `MidiOutQueueTest`/`MidiJackOutScheduleTest` still pass. Not driven here: no JACK server on this box, and a fabricated port pointer would be undefined behaviour with a real libjack. |
| Failure path (no port: publication window, or `jack_port_register()` failed) | New regression `jackReadWithoutARegisteredInputPortTouchesNothing`. RED without the fix, GREEN with it. |
| Exhaustion | Not applicable: the guard is a single pointer compare before any buffer access; nothing new is bounded or queued. |
| Reconfiguration (shared-audio publication order) | Code contract: publish after register (`MidiJack.cpp:113-122`), matching the destructor's existing remove-then-unregister order (`:131`). Needs a live JACK server, so it is not driven by a test on this box. |
| Audio-thread constraints | `JackMidiRead()` runs in `AudioJack::processCallback` and the standalone JACK callback. The added check is a load and a compare; it removes a `jack_error()` (I/O) that the old path produced per cycle. The test asserts no dispatch, so no JACK call is reached. |
| Supported platforms | The test is inside the file's existing `#ifdef LMMS_HAVE_JACK` block, so Windows/macOS builds without JACK compile it out. No header changed, so no new include surface. |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-275.r1/logs/`. `ctest` was always run from `build/tests`; every run executed 1 test (the family), never zero.

| Stage | Command | Exit |
| --- | --- | ---: |
| Baseline build (no changes) | `cd build && cmake --build . --target MidiInputGateTest -j4` → `build-baseline-1.log` | 0 |
| Baseline test | `cd build/tests && ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-baseline-1.log` | 0 |
| RED build (test added, product code original) | `cd build && cmake --build . --target MidiInputGateTest -j4` → `build-red-2.log` | 0 |
| RED test | `cd build/tests && ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-red-2.log` | **8** |
| GREEN build | `cd build && cmake --build . --target MidiInputGateTest -j4` → `build-green-3.log` | 0 |
| GREEN test | `cd build/tests && ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-green-3.log` | 0 |
| Reverse the product change | `cd <worktree> && git diff -- src/core/midi/MidiJack.cpp > …/logs/fix.patch` (`DIFF_EXIT=0`) then `git apply -R …/logs/fix.patch` (`REVERSE_APPLY_EXIT=0`) | 0 / 0 |
| Reversed-source rebuild | `cmake --build . --target MidiInputGateTest -j4` → `build-4b-without-fix.log` | 0 |
| Reversed-source test | `ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-4b-without-fix.log` | **8** |
| Restore the product change | `git apply …/logs/fix.patch` (`APPLY_EXIT=0`) | 0 |
| Restored rebuild | `cmake --build . --target MidiInputGateTest -j4` → `build-4b-with-fix.log` | 0 |
| Restored test | `ctest -R '^MidiInputGateTest$' --output-on-failure` → `test-4b-with-fix.log` | 0 |
| Family build (`zene` + neighbours) | `cmake --build . --target zene MidiInputGateTest MidiJackOutScheduleTest MidiOutQueueTest -j4` → `build-family-5.log` | 0 |
| Family test (3 tests) | `ctest -R '^(MidiInputGateTest\|MidiJackOutScheduleTest\|MidiOutQueueTest)$' --output-on-failure` → `test-family-5.log` | 0 |
| Gates | `python3 …/qwen/feature_check.py <worktree>` → `feature-check-6.log` (`RESULT: PASS`, all 8 rows PASS) | 0 |

Observed RED output (`test-red-2.log`):

```
jack_port_get_buffer called with an incorrect port 0
FAIL!  : MidiInputGateTest::jackReadWithoutARegisteredInputPortTouchesNothing() 'client.inputReadsForTesting() == 0' returned FALSE. (JackMidiRead dispatched with no input port registered)
   Loc: [../../tests/src/core/MidiInputGateTest.cpp(144)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 2358ms
TEST_EXIT=8
```

GREEN (`test-green-3.log`, `test-4b-with-fix.log`): `1/1 Test #169: MidiInputGateTest ... Passed`, `100% tests passed out of 1`, `TEST_EXIT=0`; the `incorrect port` line is absent from both.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted: `git apply -R` of `fix.patch` (`REVERSE_APPLY_EXIT=0`), rebuild `BUILD_EXIT=0`, `TEST_EXIT=8` (`build-4b-without-fix.log`, `test-4b-without-fix.log`). Restored: `git apply` (`APPLY_EXIT=0`), rebuild `BUILD_EXIT=0`, `TEST_EXIT=0` (`test-4b-with-fix.log`). The RED failure is the new assertion, `tests/src/core/MidiInputGateTest.cpp:144`, not a build or link error.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It is single-threaded, starts no JACK server, and injects the state directly: `Engine::init(true)` gives the dummy device, so `AudioJack` is absent and `jack_client_open()` fails, which is precisely "the ports were never registered" (`m_input_port == nullptr`). The seam is the existing test-only counter `inputReadsForTesting()` (`include/MidiJack.h:81`), incremented at the one point that is immediately followed by `jack_port_get_buffer(m_input_port, …)` (`src/core/midi/MidiJack.cpp:199` then `:202`). No `sleep`, no thread, no timing.
3. **The fix is at the cause and complete; every caller and sibling was checked.** Callers of `JackMidiRead()`: the standalone JACK callback (`MidiJack.cpp:45-56`), `AudioJack::processCallback` (`AudioJack.cpp:440-443`) and the tests — all now meet the guard. `addMidiClient()` has exactly one call site (`MidiJack.cpp:121`), so the reorder cannot affect anything else. Siblings: `JackMidiWrite()` already had the identical output guard (`:271`), so input and output now agree; the destructor already had the correct remove-then-unregister order (`:131`), which the constructor now matches. The one remaining asymmetry, the unguarded input `jack_port_unregister()` at `:134`, is pre-existing, is not a read, and libjack2 answers it with an error and `-1` rather than a dereference, so it is left alone deliberately (see Other findings) to keep behaviour outside the bug unchanged.
4. **No collateral damage.** No saved format, model, project field or command changed: the diff is the JACK client's startup order plus one early return in the JACK input dispatch. No new limit exists, so no other caller can be rejected; with a real port the function body is byte-for-byte the same as before. Old projects load and render unchanged because nothing in song/project/undo/transport code was touched. Verification run this session: `MidiInputGateTest`, `MidiJackOutScheduleTest` and `MidiOutQueueTest` all pass, and `zene` links (`build-family-5.log`, `test-family-5.log`, `TEST_EXIT=0`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED run above shows the defect executing in the product's own callback path.

## Other findings

- `src/core/midi/MidiJack.cpp:134`: the destructor unregisters `m_input_port` without the `!= nullptr` test its output sibling uses (`:138`). Harmless with jack2 (`jack_port_unregister()` checks the id and returns `-1`), but it prints a misleading "Failed to unregister jack midi input" in exactly the failure mode this cluster hardens. Left unchanged here to keep the diff inside the reported bug; worth its own cluster.
- The finding's `when` (a callback between `addMidiClient()` and port registration) was not reproduced: I found no path on this branch that has `AudioJack`'s client active while `MidiJack` is being constructed, because `initDevices()` orders device-then-MIDI-client and activation comes later. The demonstrable half is the null port reaching `jack_port_get_buffer()` from the realtime callback, which the RED run shows on libjack's own log line. Both halves are fixed; the ordering one is fixed by contract, not by a failing test.
- `src/core/audio/AudioJack.cpp:140-146` (`restartAfterZombified`): a zombified client is replaced by a new one and reactivated, but `MidiJack` re-registers nothing, so its `m_input_port`/`m_output_port` belong to the closed client and are handed to the new one. That is a stale-port defect, not a null-port one, and the guard added here does not cover it. Not fixed here.

FIXED

# cluster new-p9-570-port — JACK MIDI removal can race the process callback

Ported cluster `new-p9-570` onto the train branch (`6eb5ab5b31`) while keeping the train's
`new-p9-275`/`new-p9-279` JACK work intact: the stand-in and publication seams, the
`publishesMidiClients()` gate in `AudioJack::addMidiClient()`, `publishToAudioJack()`,
`stopWorker()`, `m_stopEvent`, and the existing target tests. The read hold is placed at the very
start of `MidiJack::JackMidiRead()`, before `MidiInputGate` and before the
`m_input_port == nullptr` early return.

## Verdict: REAL

The base commit `6eb5ab5b31` had the defect:

- `src/core/audio/AudioJack.cpp:440-443` and `:481-484` (base) loaded `m_midiClient` twice per
  MIDI step (`if (m_midiClient && ...) { m_midiClient.load()->... }`); a removal between the two
  loads turned the second into a null dereference.
- `include/AudioJack.h:83` (base) defined `removeMidiClient() { m_midiClient = nullptr; }`: it
  cleared the slot and returned without waiting for a callback that had already taken the client.
- `src/core/midi/MidiJack.cpp:213-228` — `~MidiJack()` calls `removeMidiClient()`, then
  unregisters its ports; once the destructor returns the client object is freed.
- `src/core/AudioEngine.cpp:684-686` — `~AudioEngine` runs `delete m_midiClient;` before
  `delete m_audioDev;`, while the JACK client is still open.
- `src/core/audio/AudioJack.cpp:378-380` — `stopProcessingImpl()` is empty, and
  `src/core/Engine.cpp:103-108` / `:120` call `stopProcessing()` before the engine teardown; JACK
  keeps the process callback alive while its client is active, so the callback can still be inside
  the MIDI client during that `delete`.

## Fix (current tree)

- `include/AudioDevice.h:212-225` — `onStopWait()`'s comment covers the backend removal wait;
  `waitForOpenCallbacks()` moved from `private` to `protected` so `AudioJack::removeMidiClient()`
  can wait for open `CallbackScope`s.
- `include/AudioJack.h:83-86` — `removeMidiClient()` declared out of line. The train's
  `publishesMidiClients()` gate stands at `:164-172` and still gates `addMidiClient()` at
  `src/core/audio/AudioJack.cpp:165-172`.
- `src/core/audio/AudioJack.cpp:174-183` — `removeMidiClient()` atomically exchanges the MIDI slot
  to null and, only when a client was published, calls `waitForOpenCallbacks()`. The wait runs on
  the control thread only.
- `src/core/audio/AudioJack.cpp:448-458` and `:496-499` — `processCallback()` takes the slot once
  after its `CallbackScope`, into `MidiJack* const midiClient`, and uses that pointer for both
  `JackMidiRead()` and `JackMidiWrite()`. The audio thread therefore does one atomic load instead
  of two, with no new lock, allocation, wait or log.
- `include/MidiJack.h:81-87` and `src/core/midi/MidiJack.cpp:294-324` — `LMMS_TESTING` read hold
  `setReadHoldForTesting()` (one relaxed load of a null pointer in a normal run, absent from
  non-testing builds), executed at the very start of `JackMidiRead()` before the input gate and
  the missing-port return. The train's `useStandInForNextConstruction()`,
  `setPublicationProbeForTesting()`, `publishToAudioJack()` and `stopWorker()`/`m_stopEvent` code
  is preserved.
- `tests/src/core/AudioJackPortRestartTest.cpp:204-302` — three handshake-only regressions:
  `removalWaitsForTheCallbackInFlight` (callback scope open, removal waits),
  `removalWithoutAClientDoesNotWait` (nothing published, no wait), and
  `removalWaitsForTheMidiClientUseOfTheProcessCallback` (drives the production
  `AudioJack::processCallback()` through the friend helper at `:301-302` and holds it inside
  `MidiJack::JackMidiRead()` via the read seam while removal runs).
- `tests/upstream-modifications.txt` — train entries preserved; new-p9-570 entries added for
  `include/AudioJack.h`, `src/core/audio/AudioJack.cpp`, `include/AudioDevice.h`,
  `include/MidiJack.h` and `src/core/midi/MidiJack.cpp`.

## Test matrix

| path | test | expectation |
| --- | --- | --- |
| normal, production callback held inside `JackMidiRead()` while removal runs | `removalWaitsForTheMidiClientUseOfTheProcessCallback` | removal waits; returns only after the read ends; slot null |
| normal contract: open callback body, published client | `removalWaitsForTheCallbackInFlight` | removal waits for the body |
| failure/no-client: callback open, nothing published | `removalWithoutAClientDoesNotWait` | returns at once, no wait |
| exhaustion | not applicable: one atomic pointer, no pool or queue |
| reconfiguration/add → remove → add | not drivable without a live JACK server; `addMidiClient()` refuses with no client (`AudioJack.cpp:167`), covered by existing `MidiInputGateTest`/`MidiJackOutScheduleTest` |
| audio-thread constraints | `processCallback()` uses one atomic load, no new allocation/lock/wait/log; seam is a relaxed null load in `LMMS_TESTING` only; wait is control-thread only |
| platforms | product edits inside `LMMS_HAVE_JACK` except the access/comment change in `AudioDevice.h`; existing JACK-gated test target |

Determinism: no sleeps, timers, wall-clock limits or RDTSC. The handshakes are the existing
`AudioDevice::onStopWait()` seam plus the deterministic `LMMS_TESTING` read hold; every loop waits
for either end state and the held read is explicitly released.

## Commands and EXIT codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-570-port.r3/logs/`.

RED before the product fix (seam + tests only):

```
cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/build-1-seam-red.log 2>&1
  EXIT=0
cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/test-1-seam-red.log 2>&1
  EXIT=8   (7 passed, 2 failed: removalWaitsForTheCallbackInFlight and
            removalWaitsForTheMidiClientUseOfTheProcessCallback)
```

GREEN after the fix:

```
cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/build-2-fix-green.log 2>&1
  EXIT=0
cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/test-2-fix-green.log 2>&1
  EXIT=0
```

4b — product fix reverted, then restored (read seam/test commit stays in place, so RED is a
runtime test failure rather than a compile failure):

```
git diff -- include/AudioDevice.h include/AudioJack.h src/core/audio/AudioJack.cpp \
  > logs/fix.patch; echo DIFF_EXIT=$?
  DIFF_EXIT=0
git apply -R logs/fix.patch; echo REVERSE_APPLY_EXIT=$?
  REVERSE_APPLY_EXIT=0
cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/build-3-red.log 2>&1
  EXIT=0
cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/test-3-red.log 2>&1
  EXIT=8   (FAIL! removalWaitsForTheCallbackInFlight at AudioJackPortRestartTest.cpp(235)
            and removalWaitsForTheMidiClientUseOfTheProcessCallback at :292)
git apply logs/fix.patch; echo APPLY_EXIT=$?
  APPLY_EXIT=0
cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/build-4-green.log 2>&1
  EXIT=0
cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/test-4-green.log 2>&1
  EXIT=0
```

Family tests (the first family run reported four Not Run because those test binaries had not been
built; built them and reran):

```
cmake --build build --target zene MidiInputGateTest CapturePublisherTest MidiJackOutScheduleTest \
  AudioDeviceDiagnosticsTest AudioJackPortRestartTest -j4 > logs/build-5-family-targets.log 2>&1
  EXIT=0
cd build/tests && ctest -R "AudioJack|MidiJack|MidiInputGate|CapturePublisher|AudioDevice" \
  --output-on-failure > logs/test-6-family.log 2>&1
  EXIT=0   (7/7 passed: MidiInputGateTest, CapturePublisherTest, MidiJackOutScheduleTest,
            AudioDeviceDiagnosticsTest, AudioJackPortRestartTest, ControlNoAudioDevice,
            ControlHeadlessNoAudioDevice)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-570-port \
  > logs/gates-1.log 2>&1
  EXIT=0
```

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** The product
  fix alone was reversed (`logs/fix.patch`), rebuilt (`build-3-red.log` EXIT=0) and run:
  `test-3-red.log` EXIT=8 with the two failing assertions at
  `AudioJackPortRestartTest.cpp(235)` and `:292`. Restored (`APPLY_EXIT=0`), rebuilt
  (`build-4-green.log` EXIT=0) and rerun: `test-4-green.log` EXIT=0; family `test-6-family.log`
  EXIT=0 (7/7).
- **The test is deterministic.** No wall-clock timing, sleeps, timers or assumed scheduling: it
  uses the existing `AudioDevice::onStopWait()` test seam and the new `LMMS_TESTING` read hold
  (`setReadHoldForTesting`, `include/MidiJack.h:84-87`, `src/core/midi/MidiJack.cpp:304-317`).
  Threads synchronise by atomic handshake flags and the held read is released explicitly.
- **The fix is at the cause and complete; every caller and sibling checked.** The only caller of
  `removeMidiClient()` is `~MidiJack()` (`src/core/midi/MidiJack.cpp:219`); the other free path is
  `delete m_midiClient` in `~AudioEngine` (`src/core/AudioEngine.cpp:685`), which reaches that
  destructor. `addMidiClient()` (`src/core/audio/AudioJack.cpp:165-172`) publishes a pointer and
  needs no wait; the existing `publishesMidiClients()` gate is preserved. `waitForOpenCallbacks()`
  also serves the unchanged `AudioDevice::stopProcessing()` stop path
  (`src/core/audio/AudioDevice.cpp:141`). `processCallback()` has no remaining `m_midiClient`
  load outside the single one at `AudioJack.cpp:452`.
- **No collateral damage.** The only format/model/undo/command change is none; the
  `AudioDevice.h` edit is an access specifier plus comments, and the `MidiJack` seam is
  `LMMS_TESTING`-only and null in normal builds. No limit or check was added to reject callers;
  only a removal that actually held a published client waits.
- **Realtime / undo / commands.** The audio thread gained one atomic load and lost one (single
  pointer for both MIDI steps, `AudioJack.cpp:452`), with no new allocation, free, lock, wait or
  log. The wait runs only on the control thread in `removeMidiClient()`; no undo or control
  command was added.
- **Verdict FIXED**, not ALREADY-FIXED or FALSE-POSITIVE; the base defect and fixed locations are
  cited above.

## Other findings

1. `MidiJack` publishes itself to `AudioJack` before registering its ports
   (`src/core/midi/MidiJack.cpp` publication path); the train's `new-p9-275` stand-in and
   `JackMidiRead()` missing-port guard cover the read side.
2. `AudioJack::m_client` is a plain pointer written by `shutdownCallback()` and read from the
   control thread by `MidiJack::jackClient()`/`AudioJack::captureBlockFrames()`; it is not atomic.
3. `AudioDevice::waitForOpenCallbacks()` spins with `yield()` and relies on a gap between
   callbacks; true today because `AudioJack::stopProcessingImpl()` is empty.

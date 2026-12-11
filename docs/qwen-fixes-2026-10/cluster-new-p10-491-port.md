FIXED

## Verdict

REAL. An input-only PortAudio stream crashed the process. The regression test
segfaulted on the unfixed code (RED, `AudioPortAudioInputPathTest (SEGFAULT)`) and
passes with the fix (GREEN). The fix is proved by revert/re-apply below.

## Evidence

- `src/core/audio/AudioPortAudio.cpp:178-179` (pre-fix): the output parameter handed
  to `Pa_OpenStream` is `nullptr` when the configured output device name no longer
  matches any enumerated device (`outputDeviceIndex == paNoDevice`). PortAudio then
  passes a null output buffer to the stream callback (PortAudio documents this:
  https://www.portaudio.com/docs/v19_d003da.html).
- `src/core/audio/AudioPortAudio.cpp:251-257` (pre-fix `processCallback`): the
  stopped branch did `std::fill_n(outputBuffer, frameCount * channels, 0.f)` and the
  running branch called `renderNextBuffer({outputBuffer, channels, frameCount})`
  (`include/AudioEngine.h:733-748`) - both dereferenced the null buffer. The
  configuration that triggers this is realistic: `outputchannels` keeps its last
  saved value (2) while the output device name is stale, so `channels()` is 2 with
  a null buffer, not 0.
- The input side was already guarded (`input != nullptr && m_inputChannels > 0`,
  `src/core/audio/AudioPortAudio.cpp:260` pre-fix); the output side was not. The
  sibling direction was checked too: an output-only stream passes a null input
  buffer, which the existing guard already handles, and `renderNextBuffer` into a
  real buffer is unaffected.

## Fix

- `include/AudioPortAudio.h`: declares `m_inputOnly` (the opened stream has no
  output side) and `m_discardOutput`, the constructor-sized discard buffer.
- `src/core/audio/AudioPortAudio.cpp` constructor: when the output parameter is
  null, sizes `m_discardOutput` to `framesPerBuffer * outputDeviceChannels`
  (off the audio thread, before the stream starts).
- `src/core/audio/AudioPortAudio.cpp` `processCallback`: when the callback's
  output buffer is null, renders into `m_discardOutput` instead. The engine still
  advances (so its capture staging is drained and the input block is published by
  the existing `publishCaptured` call), and the stopped branch silences the
  discard buffer rather than writing through null. Nothing allocates, locks or
  logs on the callback path; the buffer write is bounded by the constructor sizing
  (PortAudio calls with `framesPerBuffer`-sized blocks for this stream). No
  control commands were added; duplex and output-only behaviour is unchanged.

## Tests

Extended `tests/src/core/AudioPortAudioInputPathTest.cpp` (the existing fake
PortAudio harness for this backend; no sound hardware needed):

- `inputOnlyStreamDoesNotDereferenceNullOutput`: stale output device name with a
  saved `outputchannels` of 2; asserts the stream opens input-only, the stopped
  callback returns `paComplete` without publishing, the running callback returns
  `paContinue`, publishes the block (`framesCaptured` advances), and the block
  reaches the engine input bus. Fails (segfault) without the fix.
- `outputOnlyStreamIgnoresNullInput`: sibling direction; null input buffer is
  rendered past normally.
- `duplexStreamRendersAndCaptures`: ordinary duplex stream untouched.

Commands (from the worktree; ctest from `build/tests`):

| Step | Command | EXIT |
| --- | --- | --- |
| baseline build | `cmake --build build --target AudioPortAudioInputPathTest -j4 > logs/build-1-baseline.log 2>&1` | 0 |
| baseline test | `ctest -R AudioPortAudioInputPath --output-on-failure > logs/test-1-baseline.log 2>&1` | 0 |
| RED build | `cmake --build build --target AudioPortAudioInputPathTest -j4 > logs/build-3-red.log 2>&1` | 0 |
| RED test | `ctest -R AudioPortAudioInputPath --output-on-failure > logs/test-2-red.log 2>&1` | 8 (SEGFAULT) |
| GREEN build | `cmake --build build --target AudioPortAudioInputPathTest zene -j4 > logs/build-4-green.log 2>&1` | 0 |
| GREEN test | `ctest -R AudioPortAudioInputPath --output-on-failure > logs/test-5-green3.log 2>&1` | 0 |
| 4b revert | `git diff -- include/AudioPortAudio.h src/core/audio/AudioPortAudio.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b revert test | `ctest -R AudioPortAudioInputPath --output-on-failure > logs/test-6-revert.log 2>&1` | 8 (SEGFAULT) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b re-applied test | `ctest -R AudioPortAudioInputPath --output-on-failure > logs/test-7-reapplied.log 2>&1` | 0 |
| sibling tests | `ctest -R "AudioPortAudio\|CapturePublisher\|RecordingLatency\|RecordingRealtime\|AudioEngineTeardown\|AudioDeviceDiagnostics" --output-on-failure > logs/test-9-siblings.log 2>&1` | 0 (6/6 passed) |
| feature gates | `python3 .../feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 (all PASS) |

Registration: `tests/upstream-modifications.txt` gains one entry each for
`src/core/audio/AudioPortAudio.cpp` and `include/AudioPortAudio.h` naming this
cluster. No new product file, so `tests/fork-sources.txt` is unchanged.

## Self-check

- RED/GREEN: the new input-only case segfaults without the product change (logs
  `test-2-red.log`, `test-6-revert.log`) and passes with it (`test-5-green3.log`,
  `test-7-reapplied.log`). The siblings (output-only, duplex, and the three
  pre-existing cases) pass in both states.
- Realtime: the callback change adds one null comparison and a conditional buffer
  choice; the discard buffer is allocated in the constructor only. `publishCaptured`
  is the pre-existing allocation-free publisher.
- Collateral: `zene` rebuilt (log `build-8-reapplied.log`, EXIT 0); the duplex and
  output-only paths, config keys, and saved settings are unchanged; channel count
  reported for the input-only stream is the configured `outputchannels` exactly as
  before (it is now only used to size the discard buffer, which is then discarded).
- No undo/commands touched; no new control commands.
- Gates: `feature_check.py` RESULT PASS (log `feature-check-1.log`, EXIT 0).

## Other findings

- The constructor assigns `setChannels(outputDeviceChannels)` even when there is
  no output device (the stale-config value). That is what made the null-buffer
  dereference write `frameCount * 2` samples; with the discard buffer it is now
  harmless, but arguably the device should report 0 output channels for an
  input-only stream. Left unchanged here to keep the fix minimal; worth a
  follow-up if the channel count is ever surfaced for such a stream.

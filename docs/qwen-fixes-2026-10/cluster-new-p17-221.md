FIXED

# cluster new-p17-221: PDC can mark delayed audio as silent

## Verdict: REAL

`AudioBusHandle::doProcessing()` (src/core/AudioBusHandle.cpp) measured the bus quiet flags only inside
`if (m_bufferUsage)` (:267-276), i.e. before `m_compensation.processInPlace()` (:291). The bus is reset by
`m_bus.silenceAllChannels()` at :234 (all flags quiet). Once a track's play handle is gone, `m_bufferUsage`
is false, so the flags stay all-quiet while the delay line still emits up to `delayFrames()` frames of held
audio. `mixToChannel` (src/core/Mixer.cpp:2159/2166) then merges those stale flags into the channel
(`quiet &= bus.quietChannels()`), so the channel's effects see "no input" for the delayed tail.
The sibling path `InstrumentOutputBuses::send` already does it right: `delay.processInPlace` then
`audio.updateAll()` then `mixToChannel` (src/core/InstrumentOutputBuses.cpp:304-308).

## Fix

src/core/AudioBusHandle.cpp, right after `m_compensation.processInPlace(...)`:
`if (m_compensation.delayFrames() > 0) { m_bus.updateAll(); }` (scan only; no allocation/lock/log on the
audio thread; a zero delay stays an exact no-op). Mixer.cpp, the play-handle queue and the 5467 work are untouched.

## Regression test

tests/src/core/PdcMixerTest.cpp `handleInputPathTailIsNotMarkedSilent` (helpers `renderChannelOnePeriod`,
`anyNonZero`). A LatentDelayEffect on a latent handle sets channel 1's input latency to kLatency; a dry handle
with a RampPlayHandle feeds channel 1 for 4 periods; `removePlayHandle` makes m_bufferUsage false; before the
silent period `mixerChannel(1)->m_bus.silenceAllChannels()` runs, then `dry.doProcessing()`. Asserts the delayed
samples in m_buffer are non-zero and `quietChannels()[0]`/`[1]` are false. Deterministic: no timing, no sleeps.

## Commands (copied from logs)

- RED: `cmake --build build --target PdcMixerTest -j4` EXIT=0 (logs/build-red.log); `cd build/tests && ctest -R PdcMixerTest --output-on-failure` EXIT=8 (logs/test-red.log): 13 passed, 1 failed:
  `handleInputPathTailIsNotMarkedSilent '!quiet[0] && !quiet[1]' returned FALSE` at PdcMixerTest.cpp:740 (the non-zero-samples premise passed).
- GREEN: `cmake --build build --target zene PdcMixerTest AudioBusHandleTest AudioBusTest AudioBusPlayHandleQueueTest MixerConcurrencyTest InstrumentLatencyPdcTest InstrumentLowLatencyMonitorTest RecordingLatencyTest MixerInsertLatencyTest MixerLatencyTextTest -j4` EXIT=0 (logs/build-green.log);
  `ctest -R "Pdc|AudioBus|InstrumentOutput|MixerConcurrency|Latency|Compensation"` EXIT=0, 12/12 passed (logs/test-green.log), incl. PdcMixerTest, AudioBusTest, AudioBusHandleTest, MixerConcurrencyTest, InstrumentLatencyPdcTest, ControlPdcCommands.
- 4b: `git diff -- src > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0 (logs/build-4b-red.log); `ctest -R PdcMixerTest` EXIT=8, same failure at :740 (logs/test-4b-red.log).
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (logs/build-4b-green.log); `ctest -R PdcMixerTest` EXIT=0, 1/1 passed (logs/test-4b-green.log).
- Gates: `feature_check.py <worktree>` EXIT=0, RESULT: PASS (all 8 rows PASS; logs/feature-check.log).

## Self-check

- Realtime: the added call is `AudioBus::updateAll`, a scan of the period buffer; nothing allocates, locks, waits or logs. Race reasoning: it touches only this handle's own `m_bus`, as the existing updateAll at :275 does (local TSan does not run on this box).
- Siblings: `InstrumentOutputBuses::send` already refreshes after delay; the muted branch returns before any mixing. No other AudioBusHandle path mixes after compensation.
- Collateral: with delay 0 the new line is skipped, so uncompensated tracks are bit-identical. With a delay, flags become exact instead of stale-quiet (can only wake a channel that really receives delayed audio).
- No control commands added; no skips (QSKIP etc.) in the test; new functions have CCN <= 10 (gate: complexity PASS).
- Registration: tests/upstream-modifications.txt has a new line for src/core/AudioBusHandle.cpp (ends with newline); PdcMixerTest.cpp is already in tests/all-sources.txt.
- src/core/Song*/Record*/Undo*/Transport*/AudioEngine* and src/gui are not touched, so no state-sequence or screenshot is needed.

Delegation: Haiku ran every build and ctest (RED, GREEN with adjacent tests, 4b reverted and reapplied) and reported exit codes and failing names; I read the logs' tails myself, wrote the test and fix, and ran the gates.

## Other findings

None.

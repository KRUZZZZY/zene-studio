# Q050-359-forward-port - a refused instrument load keeps the current instrument (port to current train)

Branch `bugs/qwen-Q050-359-forward-port-port`. Ported onto train base `6eb5ab5b31` (`050/m0-train-83`) by replaying the Q050-359
forward product/test/documentation commits `a85bf4fd73`..`d672ff2fb3` (excluding the old `b2feaef15d` snapshot commit). Report with
commands and exit codes: `docs/qwen-fixes-2026-10/cluster-Q050-359-forward-port.md`.

## The unit

`InstrumentTrack::loadInstrument` destroyed the track's instrument before it knew whether the requested module could be created, so a
refusal (a module this build does not have, a Carla host with no runtime, a plug-in binary not installed) cost the musician the device.
The first fix built the candidate before the swap, but a hosted instrument registers its `InstrumentPlayHandle` in its constructor and
sweeps all of its track's instrument handles in its destructor, so the old instrument's teardown took the candidate's stream:
a CLAP instrument rendered silence and `InstrumentLatencyPdcTest` died with SIGSEGV. The forward fix builds the candidate first and
retains the stream of the instrument that must survive each step.

## What was built

- `src/tracks/InstrumentTrack.cpp` - `loadInstrument` = `trialInstrument` (build and judge the candidate with the live instrument still
  playing) then `adoptInstrument` or `refuseLoad`; `refused` reports the outcome unambiguously.
- `include/InstrumentTrack.h` - `retainStreamOf` / `retainsStreamOf` / `suspendsStreamOf` (one relaxed atomic pointer) and the
  `loadInstrument(..., bool* refused = nullptr)` contract.
- `src/core/InstrumentPlayHandle.cpp` - `isFromTrack` skips the retained stream (compared by address, never dereferenced); `play` returns
  early while the track retains another instrument's stream. Audio-thread safe: no allocation, lock, wait or signal.
- `include/Instrument.h`, `src/core/Instrument.cpp` - the instrument records its own last reported latency and writes the track's source
  latency only while it is the track's instrument (or the track has none).
- Readers of a refusal use the outcome instead of the answer: the file browser, instrument window, arranger drop, preset previewer,
  browser load and drum-rack pad loader load a file only when `!refused`; `plugin.load` reports `Refused` even when the kept
  instrument and requested device share a module name. No control command was added; no saved data changed.

## Acceptance

| Criterion | Test | Result |
| --- | --- | --- |
| 1 - a refused load keeps the instrument, its name and answers it | `InstrumentLoadRefusalTest::aRefusedLoadKeepsTheInstrumentAndItsName` | red 8 without the product diff, green 0 with it |
| 2 - a refused load leaves the live stream and its latency alone | `InstrumentLoadRefusalTest::aRefusedLoadLeavesTheLiveStreamAndLatency` | red 8 / green 0 |
| 3 - an accepted load keeps its own stream across the old hosted teardown | `InstrumentLoadRefusalTest::anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown`, `InstrumentLatencyPdcTest` | green 0 |
| 4 - a refused first load still answers a placeholder; an empty request still clears | `aRefusedFirstLoadStillAnswersAPlaceholder`, `anEmptyRequestStillClearsTheInstrument` | green 0 |
| 5 - no new control command, no audio-thread allocation or lock | reasoned in the report Self-check; audio path is one relaxed atomic load and a compare | - |
| 6 - a refused replacement does not load the file into the kept instrument (browser, instrument window) | `InstrumentLoadRefusalGuiTest::aRefusedDropLeavesTheSamplersSample`, `aRefusedBrowserLoadLeavesTheSamplersSample` | red 8 without the product diff, green 0 with it |
| 7 - `plugin.load` reports a refusal for a device of the kept instrument's own module | `InstrumentLoadRefusalGuiTest::pluginLoadReportsARefusalForTheSameModule` | red 8 / green 0 |
| 8 - an accepted load still delivers the file to the new instrument | `InstrumentLoadRefusalGuiTest::anAcceptedBrowserLoadStillReachesTheModule` | green 0 |

The commands snapshot was regenerated live from this tree's `build/zene` (target-generated 941 commands in 78 groups, surface identical
to the train's 941-command file; `ControlCommandsSnapshot` passed).

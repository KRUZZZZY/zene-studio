# Q050-359-forward - a refused instrument load keeps the current instrument

Branch `bugs/qwen-Q050-359-forward`. Owner decision 2026-12-01: forward fix, not a revert. Report with the commands and
exit codes: `docs/qwen-fixes-2026-10/cluster-Q050-359-forward.md`.

## The unit

`InstrumentTrack::loadInstrument` destroyed the track's instrument before it knew whether the requested module could be
created, so a refusal (a module this build does not have, a Carla host with no runtime, a plug-in binary that is not
installed) cost the musician the device. The first fix (`2e56348fb6`) built the candidate first, but a hosted instrument
registers its `InstrumentPlayHandle` in its constructor and sweeps all of its track's instrument handles in its
destructor, so the old instrument's teardown also removed the candidate's stream: a CLAP instrument rendered silence and
`InstrumentLatencyPdcTest` died with SIGSEGV. This fix keeps the first fix's order and makes each step retain the stream
of the instrument that must survive it.

## What was built

- `src/tracks/InstrumentTrack.cpp` - `loadInstrument` = `trialInstrument` (build and judge the candidate with the live
  instrument still playing) + `adoptInstrument` (swap, removing only the old instrument's handles) or `refuseLoad`.
- `include/InstrumentTrack.h` - `retainStreamOf` / `retainsStreamOf` / `suspendsStreamOf` (one atomic pointer).
- `src/core/InstrumentPlayHandle.cpp` - `isFromTrack` skips the retained instrument's handle; `play` waits while the
  track retains another instrument's stream.
- `include/Instrument.h`, `src/core/Instrument.cpp` - the instrument records its own reported latency and writes the
  track's source latency only while it is the track's instrument (or the track has none).

A refusal answers the track's unchanged instrument (the placeholder on a track that has none), never null, and says so through
`loadInstrument`'s optional `bool* refused` out-parameter. Round 2: the readers use that outcome instead of the answer - the file
browser, the instrument window, the arranger drop, the preset previewer, `browser.load` and the drum-rack pad loader load a file
only when `!refused` (an AudioFileProcessor kept by a refusal keeps its sample), and `plugin.load` reports a refusal even when the
kept instrument and the requested device share a host module (two CLAP devices). No control command was added; no saved data changed.

## Acceptance

| Criterion | Test | Result |
| --- | --- | --- |
| 1 - a refused load keeps the instrument, its name and answers it | `InstrumentLoadRefusalTest::aRefusedLoadKeepsTheInstrumentAndItsName` | red 8 without the fix, green 0 with it |
| 2 - a refused load leaves the live stream and its latency alone | `InstrumentLoadRefusalTest::aRefusedLoadLeavesTheLiveStreamAndLatency` | red 8 / green 0 |
| 3 - an accepted load keeps its own stream across the old hosted teardown | `InstrumentLoadRefusalTest::anAcceptedLoadKeepsItsOwnStreamAcrossTheOldTeardown`, `InstrumentLatencyPdcTest` | green 0 (mutation without the retention: SIGSEGV and FAIL) |
| 4 - a refused first load still answers a placeholder; an empty request still clears | `aRefusedFirstLoadStillAnswersAPlaceholder`, `anEmptyRequestStillClearsTheInstrument` | green 0 |
| 5 - no new control command, no audio-thread allocation or lock | not applicable / reasoned (see the report) | - |
| 6 - a refused replacement does not load the file into the kept instrument (browser, instrument window) | `InstrumentLoadRefusalGuiTest::aRefusedDropLeavesTheSamplersSample`, `aRefusedBrowserLoadLeavesTheSamplersSample` | red 8 without the round-2 diff, green 0 with it |
| 7 - `plugin.load` reports a refusal for a device of the kept instrument's own module | `InstrumentLoadRefusalGuiTest::pluginLoadReportsARefusalForTheSameModule` | red 8 / green 0 |
| 8 - an accepted load still delivers the file to the new instrument | `InstrumentLoadRefusalGuiTest::anAcceptedBrowserLoadStillReachesTheModule` | green 0 |

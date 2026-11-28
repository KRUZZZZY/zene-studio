ALREADY-FIXED

# Cluster 2547: large timeline ticks wrap during SMF conversion

## Verdict and evidence

The wrapping `quint32` narrowing the report describes is not in the tree. Commit `a2426a9105`
("a gap the SMF format cannot carry is refused, not wrapped") is an ancestor of HEAD
(`git merge-base --is-ancestor a2426a910 HEAD` printed ANCESTOR).

- `src/core/SmfInterchange.cpp:256-263` (`trackBody`): each tick is
  `static_cast<qint64>(event.tick) * SmfTicksPerLmmsTick`, 64-bit throughout the walk.
- `src/core/SmfInterchange.cpp:216-240` (`appendDelta(qint64 cursor, qint64 tick)`):
  - refuses a tick above `SmfMaxFileTicks` (`include/SmfInterchange.h:133`, `0xFFFFFFFF`) at :218-226;
  - refuses a delta that is negative or above `SmfMaxDeltaTicks` (`include/SmfInterchange.h:124`, `0x0FFFFFFF`) at :228-237;
  - narrows to `quint32` only at :238, after both checks.
- The report's scenario (event at LMMS tick 500,000,000) is 5,000,000,000 file ticks, above
  `SmfMaxFileTicks`, so the export is refused with an error and no file is left behind rather than written at a wrapped position.
- Regression tests already in the tree: `tests/src/core/SmfInterchangeTest.cpp:368`
  `aGapTooWideForTheFormatIsRefused` (its comment cites the 429,496,729 wrap) and `:425`
  `anAbsoluteFileTickBeyondTheReaderRangeIsRefused`. No change was made.

## Commands run this session

| Command | EXIT |
| --- | --- |
| `cmake --build build --target SmfInterchangeTest -j4 > .../2547.r1/logs/build-1.log 2>&1` | 0 |
| `cd build/tests && ctest -R '^SmfInterchangeTest$' --output-on-failure > .../2547.r1/logs/test-1.log 2>&1` | 0 (1/1 passed) |

No RED/GREEN revert was run: nothing was changed, so there is no fix to revert. I did not run the two slots
individually; they are part of the passing `SmfInterchangeTest` executable.

## Other findings (not fixed here)

- `plugins/MidiExport/MidiExport.cpp:334` (`writeConductor`) still computes `uint32_t(event.tick) * SmfTicksPerLmmsTick`,
  and `:348-349` (`writeMidiClipToTrack`) does the same for note ticks. Above 429,496,729 LMMS ticks these wrap the same way.
  This is the legacy MidiExport plugin writing through `MTrack`, not `src/core/SmfInterchange.cpp`; it has no error path
  today, so a refusal needs a design decision about how the export reports it. Left alone, out of this finding's file.

## Self-check

- Verdict has evidence: file:line citations above and a passing test run (test-1.log).
- No product code changed, so no registration, realtime, undo or command-count impact.

Delegation: Haiku built `SmfInterchangeTest` and ran it under ctest, reporting both exit codes; I read the code and wrote the report myself.

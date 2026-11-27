FIXED

5090: FIXED

# Cluster 5090: MTS "no change" tuning entries retune notes to MIDI 128

## Verdict

REAL, and fixed. The MTS SysEx parser in the vendored MTS-ESP client compared the
packed 21-bit tuning value with `16383` - the 14-bit fraction mask - instead of with
the standard `7F 7F 7F` "no change" sentinel, which packs to `2097151` (`0x1FFFFF`).
A bulk or single-note entry marked "no change" was therefore applied as semitone 127
plus a full-semitone fraction, i.e. it retuned that note to MIDI 128's frequency
(13289.75 Hz) instead of retaining its tuning. Both branches now detect the sentinel
and skip the update. No control command, no serialisation and no undo path is touched.

## Evidence (file:line, read this session)

Base commit `3436a808b` (branch `bugs/qwen-5090`).

- The two bogus checks, at base:
  - `thirdparty/mts-esp/libMTSClient.cpp:768` (bulk, format 1/4):
    `if (!(note == 0x7F && sysex_value == 16383))`
  - `thirdparty/mts-esp/libMTSClient.cpp:781` (single-note, format 2/7):
    `if (!(note == 0x7F && sysex_value == 16383))`
- The packing that shows what the sentinel is: `thirdparty/mts-esp/libMTSClient.cpp:764`
  accumulates `sysex_value = (sysex_value << 7) | b` over three 7-bit bytes, and
  `:771` reads it back as `(sysex_value >> 14) & 127` semitone plus
  `(sysex_value & 16383) / 16383.0` fraction. So `7F 7F 7F` is
  `127 << 14 | 16383 = 2097151 = 0x1FFFFF`, and `16383` is the fraction mask, not the
  sentinel. `7F 7F 7E` (`0x1FFFFE`) is the highest pitch the format can name.
- `note` in those conditions is the entry counter (0..127), not a data byte; and in the
  single-note branch the target note travels in the top 7 bits
  (`:786` `(sysex_value >> 21) & 127`). `sysex_value == 16383` could therefore only
  ever match note 0 of a dump whose semitone is 0 and fraction 16383 - never the
  sentinel it was meant to catch.
- Why that lands on MIDI 128: `thirdparty/mts-esp/libMTSClient.cpp:839-850`
  (`updateTuning`) accepts `retuneNote` 127 and computes
  `localFreqs[note] = 440.0 * pow(2.0, ((retuneNote + detune) - 69.0) / 12.0)`.
  With the sentinel unpacked as semitone 127 and `detune = 16383/16383.0 = 1.0` that is
  `440 * 2^(59/12) = 13289.75 Hz`, the frequency of MIDI note 128. Measured in this
  session's red run: `a 'no change' bulk entry moved note 0: got 13289.7503 Hz, the
  note was tuned to 8.1758 Hz`.

## Fix (cause, both paths)

`thirdparty/mts-esp/libMTSClient.cpp:770` (bulk) and `:785` (single-note) now read:

```cpp
if (sysex_value != 0x1FFFFF)                    // bulk: the 21-bit field itself
if ((sysex_value & 0x1FFFFF) != 0x1FFFFF)       // single: same field below the target note
```

checked *before* `updateTuning`, so a "no change" entry leaves `localFreqs` /
`localTunings` alone. Both conditions replace the old ones in place: the file gains no
code lines (two `if` lines swapped, plus explanatory comments), so the file-length
ratchet for this vendored file does not move (`feature_check` file-length: PASS).

Completeness of the walk:

- Every entry point of this parser funnels into `parseMIDIData`: `MTS_ParseMIDIDataU`
  and `MTS_ParseMIDIData` (`thirdparty/mts-esp/libMTSClient.cpp:924-925`) are the only
  two wrappers, and both are fixed by fixing the parse.
- Siblings inside `eTuningData` (`:760-810`): the sentinel exists only in the absolute
  frequency formats - `eBulk` (1, 4) and `eSingle` (2, 7). `eScaleOctOneByte*` /
  `eScaleOctTwoByte*` (5, 6, 8, 9) carry deviations around a semitone, not absolute
  frequencies, and `eRequest` (0, 3) carries no tuning data, so no other branch can
  carry `7F 7F 7F`. `updateTuning` itself is left untouched: it receives unpacked values
  and cannot tell the sentinel apart from a legitimate request, so the check belongs at
  the call sites, before unpacking - as the finding says.
- Wider type: `sysex_value` is `int`; the largest packed single-note value
  `(127 << 21) | 0x1FFFFF` is 266338303, well inside `int`. The mask is exact because
  every byte packed into the field is <= `0x7F`.
- Deliberate consequence, stated here so it is not a surprise: `receivedMTSSysEx` is set
  inside `updateTuning` (`:843`), so a dump consisting *only* of no-change entries no
  longer reports "MTS sysex received". Nothing is retuned in that case either way (the
  listener keeps 12-TET, which is what the dump asks for); previously it armed the
  client with 128 garbage tunings. No note is written, so no audible or saved-state
  change.

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | bulk dump with a real entry retunes that note (440 Hz) | `localMtsBulkNoChangeEntryKeepsTheCurrentTuning` phase 1 |
| normal | single-note dump with a real entry retunes its note | `localMtsSingleNoChangeEntryKeepsTheCurrentTuning` last block |
| failure (the bug) | bulk `7F 7F 7F` entries leave notes 0/61/69/126/127 on 12-TET | same test, loop |
| failure (the bug) | single-note `7F 7F 7F` leaves the target note, including note 127 | `localMtsSingleNoChangeEntryKeepsTheCurrentTuning` |
| reconfiguration | a second, all-no-change bulk dump retains the tuning the first installed (440 Hz), it does not reset it | `localMtsBulkNoChangeEntryKeepsTheCurrentTuning` phase 2 |
| boundary | `7F 7F 7E` is the highest legal entry, not the sentinel: it must still apply, in both formats | `localMtsHighestTuningEntryIsStillApplied` |
| exhaustion | not applicable: the parser has fixed 128-entry tables, no allocation, no capacity to exhaust; a null/short buffer is already covered by `localMtsParseIgnoresNullUnsignedBuffer` / `...NullSignedBuffer` (still green) |
| audio thread | not applicable: `parseMIDIData` runs on the MIDI-input side. It is not called from any render path (the product's only MTS calls are the master API in `src/core/SessionTuningMtsEsp.cpp:104-139`); the change is one integer comparison, adding no allocation, lock, wait or log |
| platform build | plain C++ integer arithmetic, no Qt and no platform API in the product change; the file builds into the core object on every target (`src/core/CMakeLists.txt:855`). The test uses only QtTest/`QByteArray`/`QStringLiteral`, the same calls the neighbouring slots already use, so it stays Qt 5.15/MSVC clean |

## Regression test

`tests/src/core/SessionTuningTest.cpp` (the existing file for the area; the class
already includes `thirdparty/mts-esp/libMTSClient.h`):

- helpers `:325-390`: `mtsNoChangeEntry` / `mtsHighestEntry`, `localMtsBulkTuningDump`,
  `localMtsSingleTuningDump`, `sendLocalMts`, `twelveTetFrequency`, `sameFrequency`
- slots `:1433`, `:1471`, `:1499`.

The test is deterministic: it injects fixed SysEx byte vectors into a fresh
`MTSClient` through the public `MTS_ParseMIDIDataU` seam and reads
`MTS_NoteToFrequency` back. No timers, no threads, no sleeps, no wall clock. Like the
neighbouring `localMts*` slots it exercises the local (no-master) table on this box,
which has no `libMTS.so` (`masterSetReportsItsOwnMtsEspState` documents and checks that).

## Commands and EXIT codes (copied from the logs)

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/5090.r1/logs`.

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionTuningTest -j4` | `build-1.log` | 0 |
| 2 | `./SessionTuningTest localMtsBulkNoChangeEntryKeepsTheCurrentTuning localMtsSingleNoChangeEntryKeepsTheCurrentTuning localMtsHighestTuningEntryIsStillApplied` (RED, product code unpatched) | `test-red-direct.log` | 2 |
| 3 | `cmake --build build --target zene SessionTuningTest -j4` (fix applied) | `build-2.log` | 0 |
| 4 | same three slots (GREEN) | `test-green-direct.log` | 0 |
| 5 | `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R SessionTuning --output-on-failure` (3/3 passed) | `test-2.log` | 0 |
| 7 | `git diff -- thirdparty/mts-esp/libMTSClient.cpp > .../fix.patch` | `patch-1.log` | 0 (`GIT_DIFF_EXIT=0`) |
| 8 | `git apply -R .../fix.patch` | `patch-1.log` | 0 (`GIT_APPLY_REVERSE_EXIT=0`) |
| 9 | `cmake --build build --target SessionTuningTest -j4` (no fix) | `build-4.log` | 0 |
| 10 | `ctest -R SessionTuningTest --output-on-failure` (4b RED: both new slots FAIL) | `test-red-4b.log` | 8 |
| 11 | `git apply .../fix.patch` | `patch-2.log` | 0 (`GIT_APPLY_EXIT=0`) |
| 12 | `cmake --build build --target zene SessionTuningTest -j4` (fix restored; links `../zene` and `SessionTuningTest`) | `build-5.log` | 0 |
| 13 | `ctest -R SessionTuningTest --output-on-failure` (4b GREEN) | `test-green-4b.log` | 0 |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 (8/8 PASS) |

Notes on two logs that are not clean, kept for honesty:

- `test-1.log` (first `ctest -R SessionTuning`) exited 8 because
  `SessionTuningPublicationTest` and `SessionTuningMenuTest` had never been built
  ("Unable to find executable ... ***Not Run"). They were built (command 5) and the
  family then passed 3/3 (command 6). "Not Run" was a missing binary, not a test failure.
- The 4b RED run (command 10) fails with
  `FAIL!  : SessionTuningTest::localMtsBulkNoChangeEntryKeepsTheCurrentTuning()
  'sameFrequency(seen, expected)' returned FALSE. (a 'no change' bulk entry moved note
  0: got 13289.7503 Hz, the note was tuned to 8.1758 Hz)` and the same for the
  single-note slot (note 61: 13289.7503 Hz vs 277.1826 Hz).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted (`git apply -R fix.patch`, `GIT_APPLY_REVERSE_EXIT=0`) + rebuild
   `build-4.log` EXIT=0 + `ctest -R SessionTuningTest` = **EXIT 8**, both new slots fail
   with 13289.7503 Hz (log `test-red-4b.log`). Restored (`git apply fix.patch`,
   `GIT_APPLY_EXIT=0`) + rebuild `build-5.log` EXIT=0 + same ctest = **EXIT 0**
   (`test-green-4b.log`).
2. **Deterministic.** Fixed SysEx byte vectors (`F0 7E 7F 08 01 ...` / `... 08 02 ...`)
   are pushed through `MTS_ParseMIDIDataU` into a fresh client; the assertions read
   `MTS_NoteToFrequency`. No clock, no sleep, no thread, no random value, no ordering
   dependency between slots (each allocates its own client). The expected values are
   derived arithmetically (`440 * 2^((n-69)/12)`, and `127 + 16382/16383` for the
   boundary case), not copied from the implementation under test.
3. **At the cause and complete.** The sentinel is now tested where it still exists - on
   the packed 21-bit field, before unpacking - in *both* branches that carry absolute
   frequencies (`:770` bulk, `:785` single), and nowhere else, because no other format
   carries it. All three entry paths were walked (the two `MTS_ParseMIDIData*` wrappers;
   one parser). The unpacking arithmetic and `updateTuning` are untouched, so every
   other caller of `updateTuning` (scale/octave formats, `:795-806`) behaves exactly as
   before.
4. **No collateral damage.** No serialisation, project-loading, command, undo or model
   code is touched: `git diff --stat` shows only the vendored parser and the test (plus
   the registration list and this report). The new check rejects only the exact 21-bit
   value `0x1FFFFF`; its legal neighbour `7F 7F 7E` still applies (asserted in
   `localMtsHighestTuningEntryIsStillApplied`, in both formats), so a caller that
   legitimately asks for the highest pitch is not rejected. Old projects cannot be
   affected: the parser only ever sees live SysEx bytes, and the note tables are
   rebuilt from them at runtime. Whole class plus the two sibling tuning tests pass
   (`test-2.log`, 3/3, EXIT 0), including the pre-existing
   `localMtsTuningDumpRequestPreservesScaleName`, `...PreservesMapMetadata`,
   `localMtsFrequencyToNoteMapsNanToFallback` and the two null-buffer slots.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED,
   and the buggy text is quoted above at `thirdparty/mts-esp/libMTSClient.cpp:768` and
   `:781` of base `3436a808b`.

## Other findings

- Pre-existing, not fixed here (outside this finding): a stray `0xF0` arriving inside a
  SysEx dump is not filtered out of `eTuningData` (`libMTSClient.cpp:611` only skips
  bytes `> 0x7F` that are not `0xF0`), so it is shifted into `sysex_value` and corrupts
  the rest of that message's field. Malformed input only; no note is wrongly retuned.
- The whole-tree file-length ratchet already flags this vendored file at base
  (`file-length-gate.sh --check --scope all`: "REGRESSION: thirdparty/mts-esp/libMTSClient.cpp
  grew 778 -> 794 lines"), i.e. it is red on the train independently of this cluster.
  This fix adds no code line to it; `feature_check.py` reports
  "file-length: no new item in your files - PASS".

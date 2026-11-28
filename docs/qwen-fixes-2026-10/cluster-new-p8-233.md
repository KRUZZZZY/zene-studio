FIXED

# Cluster new-p8-233: a format 0 SMF header may not declare more than one track

Verdict: **FIXED**. A Standard MIDI File declares format 0 for a single multi-channel track. The reader
accepted a header that declared format 0 and two tracks, and because the file also carried two `MTrk`
chunks the declared-count comparison passed and both tracks were merged onto one timeline as if the header
had said they share a tick origin. The header is now refused before any track is read.

## Where the bug was (state before the fix)

- `src/core/SmfInterchangeReader.cpp:411` is `validateFormat()` now; before this fix it read
  `bool validateFormat(int format, QString* error)` and its first line was
  `if (format == 0 || format == 1) { return true; }` — the track count never reached it.
- `src/core/SmfInterchangeReader.cpp:438` `parseHeader()` reads `format`, `trackCount` and `division`
  from the `MThd` chunk; before the fix it called `validateFormat(format, error)` and recorded the count
  in the report without passing it to the format check.
- The only use of the count was `trackCountMatches()` (`src/core/SmfInterchangeReader.cpp:610`, called at
  `:632`), which compares the declared count with the number of `MTrk` chunks actually found. A header
  declaring format 0 and two tracks whose file carried those two tracks passed both checks.
- `mergeCandidates()` (`src/core/SmfInterchangeReader.cpp:566`, called at `:636`) then merged every
  track's tempo and metre events per tick. For a format 1 header that is the format's own meaning
  (tracks share a tick origin); for a format 0 header it is not a claim the header makes. That merge is
  the behaviour the finding reported.
- Contract: SMF 1.0 defines format 0 as one multi-channel track, format 1 as one or more simultaneous
  tracks sharing a tick origin, format 2 as independent sequences. The reader's own comment before
  `validateFormat()` said it merges "format 0 and format 1 tracks onto one timeline" because format 1
  shares a tick origin; a second format 0 track has no such origin.

## The fix

- `src/core/SmfInterchangeReader.cpp:411`: `validateFormat(int format, int trackCount, QString* error)`
  returns true for `format == 1`, or for `format == 0 && trackCount == 1`. A format 0 header with any
  other count is refused with `"SMF format 0 is one track by definition - a single multi-channel
  sequence - and this file declares %1; the format says nothing about how a second format 0 track
  relates to the first, so they are refused rather than merged"`. The pre-existing refusal for format 2
  and unknown formats is unchanged.
- `src/core/SmfInterchangeReader.cpp:457`: `parseHeader()` passes the count it already read:
  `validateFormat(format, trackCount, error)`. Nothing else in the reader changed.
- `docs/SMF-INTERCHANGE.md:25` records the rule in the read-shape row, and the "refused, not repaired"
  bullet in section 4 names the format 0 declaration.
- `tests/src/core/SmfInterchangeRoundTripTest.cpp:621`: the existing
  `aFileWithFewerTracksThanItDeclaresIsRefused` fixture now declares **format 1** (two declared, one
  carried). With format 0 the new header check would refuse the file before the count comparison, which
  would have left `trackCountMatches()` untested; after the change the fixture reaches the comparison it
  was written for, and its control (format 1, one declared and one carried) still reads.

## Callers and siblings (checked this session)

- One entry: `readConductorTrack()` (`src/core/SmfInterchangeReader.cpp:644`) → `readAllTracks()`
  (`:618`) → `parseHeader()` (`:438`). `validateFormat()` has no other caller.
- Both control commands inherit the refusal as `invalid_args`: `interchange.smf_read`
  (`src/core/ControlCommandsInterchange.cpp:329`, refusal at `:332`) and `interchange.smf_import`
  (`:405`, refusal at `:408`, which returns before `tempoMap().edit` so a refused import records no undo
  step).
- Producers in this tree all write shapes the new check still accepts: the conductor writer writes
  format 1 with one track (`src/core/SmfInterchange.cpp:284`), `plugins/MidiExport/MidiFile.hpp:107`
  writes format 1, and the library clip export writes format 0 with exactly one track
  (`src/core/ControlCommandsLibraryClips.cpp:170-171`, format 0 then track count 1).
- The note reader (`src/core/SmfNoteRead.cpp:289`) accepts formats 0, 1 and 2 for note import. It is a
  different contract (notes, not a tempo-map timeline) and was deliberately not changed.

## Regression test

`tests/src/core/SmfInterchangeRoundTripTest.cpp` (fixtures in the file's anonymous namespace, test slots
in the same class as the other reader refusals):

- `:148` `trackChunk()` wraps a body as an `MTrk` chunk; `:160` `twoTrackFile(format)` builds a file
  whose first track carries 4/4 and 120 bpm at tick 0 and whose second carries 90 bpm at file tick 1920
  (LMMS tick 192), with the caller's format in the header and two tracks declared.
- `:660` `aFormatZeroFileWithTwoTracksIsRefused()`: the format 0 file is refused by
  `interchange.smf_read` with `InvalidArgs` and a message naming format 0 and its one-track definition;
  `interchange.smf_import` refuses it and imports nothing (`digest(mapEvents()) == QString()`).
- `:682` `twoTracksUnderFormatOneAreStillMerged()`: the identical two tracks under format 1 are read,
  `track_count == 2`, and the merged events are at LMMS ticks 0 and 192 with 90 bpm at 192. This is the
  control that keeps the rule format 0's definition rather than a new track-count limit.
- `:699` `aFormatZeroFileWithOneTrackIsRead()`: a format 0 file with one track still reads, one merged
  event (metre + tempo at tick 0).

## Commands and exit codes (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-233.r1/logs/`. Builds and tests were
run from the worktree; `ctest` only from `build/tests`.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target SmfInterchangeTest SmfInterchangeRoundTripTest -j4` (baseline, before any edit) | `0` | `build-1-baseline.log` |
| 2 | `ctest -R SmfInterchange --output-on-failure` (baseline) | `0` | `test-baseline-1.log` |
| 3 | `cmake --build build --target SmfInterchangeRoundTripTest -j4` (test added, product untouched) | `0` | `build-2-red.log` |
| 4 | `ctest -R SmfInterchangeRoundTripTest --output-on-failure` (RED before the fix: `FAIL! ... aFormatZeroFileWithTwoTracksIsRefused() '!read.ok' returned FALSE`, `0% tests passed, 1 tests failed out of 1`) | `8` | `test-red-1.log` |
| 5 | `cmake --build build --target zene SmfInterchangeRoundTripTest SmfInterchangeTest -j4` (with the fix) | `0` | `build-3-green.log` |
| 6 | `ctest -R SmfInterchange --output-on-failure` (with the fix) | `0` | `test-green-1.log` |
| 7 | `./SmfInterchangeRoundTripTest aFormatZeroFileWithTwoTracksIsRefused twoTracksUnderFormatOneAreStillMerged aFormatZeroFileWithOneTrackIsRead` (from `build/tests`) | `0` | `test-green-slots-1.log` |
| 8 | `git diff -- src/core/SmfInterchangeReader.cpp > .../logs/fix.patch` | `0` | — |
| 9 | `git apply -R .../logs/fix.patch` (product change removed, tests kept) | `0` | — |
| 10 | `cmake --build build --target SmfInterchangeRoundTripTest -j4` | `0` | `build-4b3-red.log` |
| 11 | `./SmfInterchangeRoundTripTest aFormatZeroFileWithTwoTracksIsRefused twoTracksUnderFormatOneAreStillMerged aFormatZeroFileWithOneTrackIsRead` (RED: `Totals: 4 passed, 1 failed, 0 skipped`; failure at `SmfInterchangeRoundTripTest.cpp(666)`) | `1` | `test-4b3-red.log` |
| 12 | `git apply .../logs/fix.patch` | `0` | — |
| 13 | `cmake --build build --target zene SmfInterchangeRoundTripTest -j4` | `0` | `build-4b3-green.log` |
| 14 | `./SmfInterchangeRoundTripTest aFormatZeroFileWithTwoTracksIsRefused twoTracksUnderFormatOneAreStillMerged aFormatZeroFileWithOneTrackIsRead` (GREEN: `Totals: 5 passed, 0 failed, 0 skipped`) | `0` | `test-4b3-green.log` |
| 15 | `ctest -R Smf --output-on-failure` (family: `SmfInterchangeTest`, `SmfInterchangeRoundTripTest`, `SmfNoteReadTest`) | `0` | `test-family-5.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (8/8 PASS, `RESULT: PASS`) | `0` | `gates-3.log` |

Cycles 8–14 were run twice earlier in the session with the same product patch; the logs named above are
the final cycle, taken after the last edit to the test file (`build-4b3-*.log`, `test-4b3-*.log`).

## Test matrix

| Case | Covered by | Result |
|---|---|---|
| Normal path: format 0 with one track | `aFormatZeroFileWithOneTrackIsRead`; the whole round-trip suite | Pass: `test-4b3-green.log`, `GREEN_EXIT=0`; family `test-family-5.log`, `FAMILY_EXIT=0` |
| Normal path: format 1 with several tracks still merges | `twoTracksUnderFormatOneAreStillMerged` | Pass with and without the fix (`test-4b3-red.log`, `test-4b3-green.log`) |
| Failure: format 0 declaring and carrying two tracks | `aFormatZeroFileWithTwoTracksIsRefused` | Red without the fix: `RED_EXIT=1`; green with it: `GREEN_EXIT=0` |
| Failure: refusals import nothing | Same slot; `interchange.smf_import` refusal | Asserted in the slot (empty map digest); slot passes |
| Exhaustion / capacity | N/A: the check reads two header integers; the existing `aFileBeyondTheSizeLimitIsRefusedUnread`, `aTickTooWideForTheMapIsRefusedInsteadOfWrapping` and capacity tests are unchanged and pass in `test-family-5.log` | N/A |
| Reconfiguration | N/A: pure reader, no runtime state | N/A |
| Audio thread | N/A: the reader runs on the caller's (control) thread; no process/render code touched and no allocation added to an audio-thread path. The refusal builds a `QString` only on the error path, as every other refusal already does | N/A |
| Platforms | Code review: plain `int`, `QStringLiteral`, no platform API and no Qt 6-only call. Qt 5/MSVC were not built here | Not built |

## Self-check

Answers to the five ASK items from `submit_check.py`.

1. **The regression test fails with the product change reverted and passes with it.** Red:
   `test-4b3-red.log` — `FAIL! : SmfInterchangeRoundTripTest::aFormatZeroFileWithTwoTracksIsRefused()
   '!read.ok' returned FALSE. (a format 0 file declaring two tracks was accepted)`, `Totals: 4 passed,
   1 failed, 0 skipped`, `RED_EXIT=1`, after `git apply -R fix.patch` (`REVERT_EXIT=0`) and a rebuild
   (`BUILD_RED_EXIT=0`). Green: `test-4b3-green.log` — `Totals: 5 passed, 0 failed, 0 skipped`,
   `GREEN_EXIT=0`, after `git apply fix.patch` (`RESTORE_EXIT=0`) and a rebuild (`BUILD_GREEN_EXIT=0`).
   The very first RED run, before any product edit, is `test-red-1.log` (`EXIT=8`). The family is
   `test-family-5.log` (`FAMILY_EXIT=0`, 3/3).
2. **Deterministic: no wall-clock timing, sleeps or races.** The fixture is a fixed byte string
   (`twoTrackFile`, `trackChunk` at `SmfInterchangeRoundTripTest.cpp:148/160`: fixed deltas, fixed tempo
   bytes, fixed header fields). The slots call `interchange.smf_read` / `interchange.smf_import` through
   the registry on the test thread and compare returned JSON and the session map; no clock, sleep,
   thread or random value is involved, and the events are injected as file bytes rather than measured.
3. **Fix at the cause and complete.** The cause is the missing count in the format check; it is fixed in
   `validateFormat` (`SmfInterchangeReader.cpp:411`) and its one caller `parseHeader` (`:457`), which
   already holds the count. Both control commands go through `readConductorTrack` and are covered by the
   regression test (both `smf_read` and `smf_import` are asserted). Siblings checked: the writer
   (`src/core/SmfInterchange.cpp:284`, format 1 one track), `plugins/MidiExport/MidiFile.hpp:107`
   (format 1), `src/core/ControlCommandsLibraryClips.cpp:170-171` (format 0, one track), and the note
   reader `src/core/SmfNoteRead.cpp:289` (accepts formats 0/1/2 for notes — a different contract, left
   alone). The one existing test whose fixture a format 0 header would now refuse earlier
   (`aFileWithFewerTracksThanItDeclaresIsRefused`, `SmfInterchangeRoundTripTest.cpp:621`) was moved to
   format 1 so it still exercises `trackCountMatches`; it passes in `test-family-5.log`.
4. **No collateral damage.** The changed files are `src/core/SmfInterchangeReader.cpp`,
   `tests/src/core/SmfInterchangeRoundTripTest.cpp` and `docs/SMF-INTERCHANGE.md` (`git diff --stat`),
   so no project/save format, undo, transport or audio code is touched and old projects load as before.
   The check only narrows what the conductor reader accepts; it cannot reject anything this engine
   writes (format 1 conductor track, format 1 MIDI export, format 0 one-track clip export, listed above).
   Format 1 with any number of tracks is still accepted and merged, proven by
   `twoTracksUnderFormatOneAreStillMerged`. The full `Smf` ctest family passes 3/3; other suites were not
   run this session, so collateral elsewhere is unverified.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; this report's verdict is FIXED. The code recorded
   above (`SmfInterchangeReader.cpp:411`, `:457`) is the change made in this session.

## Other findings

- `tests/src/core/SmfInterchangeTest.cpp:336-341` has a mangled doc comment: the `aGapTooWideForTheFormatIsRefused`
  doc block is glued onto `aDanglingLinkAtTheExportPathIsOccupied` and `aGapTooWideForTheFormatIsRefused`
  keeps a truncated one. Unrelated to this cluster; not fixed here.
- The pre-existing refusal for format 2 and unknown formats says the format "does not share a tick origin
  across its tracks", which is imprecise for format 2 (its tracks are independent sequences). Pre-existing
  wording, not changed by this fix.
- `src/core/SmfNoteRead.cpp:289` still accepts a format 0 file with several tracks for note import. Its
  documented contract is to read notes out of any of the three formats, so this is a different decision
  from the conductor reader's; it needs its own cluster if it is to change.

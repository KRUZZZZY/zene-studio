FIXED

# cluster new-p15-215-port - Format 0 files with multiple tracks are accepted

Port of cluster new-p15-215 (commit `337e3ed367` on branch `bugs/qwen-new-p15-215`, seen this
session with `git show`; `git merge-base --is-ancestor 337e3ed367 HEAD` answered not-ancestor, so
the fix was not on this branch) onto this train, adapted to the current `SmfNoteRead.cpp`, which
also carries the later new-p14-316 tick-range checks.

## Verdict: REAL

- Where (before the fix): `src/core/SmfNoteRead.cpp` `readHeader()` checked
  `read->format > 1` and bounded the declared track count only against `1 .. MaxTracks`
  (`read->trackCount < 1 || read->trackCount > MaxTracks`), never tying the count to the format.
  `readChunks()` then handed every `MTrk` chunk to `readTrack(..., &read->notes)` and
  `readSmfNotes()` sorted all notes onto one timeline, so a header declaring **format 0 with two
  tracks** (and a file carrying two) was accepted and both tracks were merged as if they played
  together - a chord the file never played.
- Why malformed: SMF format 0 is one multi-channel track by definition; only format 1 is several
  simultaneous tracks sharing a tick origin. The sibling reader already states this rule and
  enforces it on this branch: `validateFormat` at `src/core/SmfInterchangeReader.cpp:411`
  refuses `format == 0 && trackCount != 1` (lines 413-420).
- Seen this session, before the product change: `SmfNoteReadTest` failed with
  `FAIL!  : SmfNoteReadTest::aFormatZeroFileMustHoldExactlyOneTrack() '!malformed.ok' returned FALSE.
  (a format 0 file declaring two tracks was accepted and its tracks merged)` at
  `tests/src/core/SmfNoteReadTest.cpp(324)` (`test-1-red.log`, ctest EXIT=8).
- Sole caller: `src/core/ControlCommandsClipImportFile.cpp:167` (`prepareMidi`, the
  `clip.import_file` path) turns `!out->notes.ok` into the command's error at `:168-172` and
  creates no clip, so a reader refusal is delivered as-is; no caller change was needed.

## Fix (at the cause)

- `src/core/SmfNoteRead.cpp:298-309`: new `formatZeroHoldsOneTrack(format, trackCount, read)`
  refuses a format 0 header whose track count is not one, with the reason "the MIDI file is
  format 0 with %1 tracks; a format 0 file holds one multi-channel track, so its tracks have no
  relationship the reader could place on one timeline".
- `src/core/SmfNoteRead.cpp:336-338`: called from `readHeader()` after the existing
  `1 .. MaxTracks` bound and before the division checks, so the header is refused before any
  track is read. The helper split keeps `readHeader` at CCN <= 10 (same shape as the sibling's
  `validateFormat`); `feature_check.py` complexity passed (`gates-1.log`).
- `include/SmfNoteRead.h:29-31`: the documented refusal list now includes "is format 0 with more
  than one track (a format 0 file holds one multi-channel track)". Comment only, no declaration
  changed; `zene`, `SmfNoteReadTest` and `ClipImportFileTest` were rebuilt (`build-2-green.log`).
- Unchanged, deliberately: format 1 with any count in `1 .. MaxTracks` still reads and merges;
  a declared count differing from the `MTrk` chunks found is still refused by `readChunks`; no
  control command, undo step, audio-thread code or saved-data format is touched.

## Test matrix

| Path | Case | Expectation |
| --- | --- | --- |
| normal | format 0, one track (`smf(oneNote(60))`) | reads exactly as before: one note, length 24 LMMS ticks |
| normal | the same two tracks declared format 1 (`smfOfTracks(twoTracks, 1)`) | still read and merged by design: two notes |
| failure | format 0 declaring two tracks, each with a note (`smfOfTracks(twoTracks, 0)`) | refused: `ok == false`, reason contains "format 0", `notes` empty |
| exhaustion | note cap `SmfNoteMaxCount` and cap+1 (`openNotesAreCountedAgainstTheNoteCapBeforeTheyAreMaterialised`) | unchanged, still passes; a two-track format 0 file is refused in the header before a track is read |
| reconfiguration | none: `readSmfNotes()` is pure (bytes in, result out), no seam/clock/engine | `smfNoteQueueShiftCount()` bound still passes in the same binary |
| audio thread | reached only from `clip.import_file` (`prepareMidi`) on the control/GUI thread, never from process/render; the new branch only builds the refusal `QString` | no realtime surface: no new alloc/lock/log/wait on any audio path |
| platforms | plain `int`, `QStringLiteral`, `QByteArray`, `QList` | Qt 5 and Qt 6, GCC/MSVC; no Qt-6-only API |

## Regression test

`tests/src/core/SmfNoteReadTest.cpp:315` `aFormatZeroFileMustHoldExactlyOneTrack` (helpers
`smfOfTracks` and `oneNote` already existed for new-p14-315). Deterministic: fixed byte buffers,
no clock, no file on disk, no thread, no engine.

## Commands and exit codes (logs in the run log folder)

```
cmake --build build --target SmfNoteReadTest -j4                                    build-1-red.log          EXIT=0
cd build/tests && ctest -R SmfNoteReadTest --output-on-failure                       test-1-red.log           EXIT=8   (RED)
cmake --build build --target zene SmfNoteReadTest ClipImportFileTest -j4             build-2-green.log        EXIT=0
cd build/tests && ctest -R 'SmfNoteReadTest|ClipImportFileTest|SmfInterchange' ...    test-2-green.log         EXIT=8   (SmfInterchangeTest/SmfInterchangeRoundTripTest executables not built yet: Not Run; the two built tests passed)
cmake --build build --target SmfInterchangeTest SmfInterchangeRoundTripTest -j4      build-3-family.log       EXIT=0
cd build/tests && ctest -R 'SmfNoteReadTest|ClipImportFileTest|SmfInterchange' ...    test-3-family-green.log  EXIT=0   (4/4 passed)
git diff -- src/core/SmfNoteRead.cpp include/SmfNoteRead.h > .../logs/fix.patch && git apply -R .../logs/fix.patch   reverse-1.log  EXIT=0
cmake --build build --target SmfNoteReadTest -j4                                    build-4-without-fix.log  EXIT=0
cd build/tests && ctest -R SmfNoteReadTest --output-on-failure                       test-4-without-fix.log   EXIT=8   (RED again, step 4b)
git apply .../logs/fix.patch                                                          reverse-2-apply.log    EXIT=0
cmake --build build --target zene SmfNoteReadTest -j4                               build-5-restored.log     EXIT=0
cd build/tests && ctest -R SmfNoteReadTest --output-on-failure                       test-5-restored.log      EXIT=0   (GREEN, step 4b)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   gates-1.log              EXIT=0   (all PASS)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-215-port   submit-1.log  EXIT=1   (pre-commit: nothing committed, report missing - expected; re-run after commit)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   gates-2.log              EXIT=0   (all PASS, with the report present; 4 changed files)
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted by `git apply -R fix.patch` (EXIT=0, `reverse-1.log`), rebuilt (EXIT=0,
  `build-4-without-fix.log`): `test-4-without-fix.log` ctest EXIT=8 with the same FAIL at
  `SmfNoteReadTest.cpp(324)`. Restored by `git apply fix.patch` (EXIT=0, `reverse-2-apply.log`),
  rebuilt `zene` + test (EXIT=0, `build-5-restored.log`): `test-5-restored.log` ctest EXIT=0.
  The first RED/GREEN pair is `test-1-red.log` (EXIT=8) and `test-3-family-green.log` (EXIT=0, 4/4).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It calls the pure
  `readSmfNotes()` on three fixed `QByteArray` files built by `smfOfTracks`/`smf`/`oneNote`
  (format 0 with two `MTrk`, format 1 with the same two, format 0 with one). No timer, thread,
  file, engine or injected clock is needed because the reader takes bytes and returns a result;
  the existing `smfNoteQueueShiftCount()` seam slot in the same binary is untouched and passes.
- **The fix is at the cause and complete: every caller and sibling was checked.**
  `readSmfNotes()` has one product caller, `prepareMidi`
  (`src/core/ControlCommandsClipImportFile.cpp:167`), which already reports `read.error` and
  writes no clip (`:168-172`). The sibling reader `src/core/SmfInterchangeReader.cpp:411`
  (`validateFormat`) already refuses format 0 with a count other than one on this branch, and
  its tests (`SmfInterchangeTest`, `SmfInterchangeRoundTripTest`) pass in the family run
  (`test-3-family-green.log` EXIT=0), so both SMF readers now apply the same rule. The vendored
  portsmf/MidiImport path is a separate tolerant importer and is listed under Other findings
  rather than changed in this port.
- **No collateral damage.** Format 1 multi-track files and format 0 single-track files still
  read (the test's two controls, and `ClipImportFileTest` in the family run). In-tree writers
  still produce accepted files: the library-clip writer writes format 0 with one track
  (`src/core/ControlCommandsLibraryClips.cpp:170-171`) and the interchange writer writes
  format 1 with one track (`src/core/SmfInterchange.cpp:284-292`). No saved project data is
  involved: `readSmfNotes()` reads a file on import only and stores nothing. The added check
  only ties format 0 to its defining one-track count; it does not lower the format 1 limit.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE:** not claimed - the verdict is REAL.
  Evidence: pre-fix `readHeader()` bounded the count against `1 .. MaxTracks` without tying it
  to the format, and the RED runs above (`test-1-red.log`, `test-4-without-fix.log`, both
  EXIT=8) show the acceptance on this branch. The original new-p15-215 fix exists only on
  `bugs/qwen-new-p15-215` (`git merge-base --is-ancestor` = not-ancestor, checked this session).
- **Realtime / undo / commands:** no command added or changed, no undo step touched, nothing on
  the audio thread (`readSmfNotes` is reached from `clip.import_file` on the control thread;
  the new branch allocates only the refusal `QString` on a refusal path). Registration gates
  pass in `gates-1.log` (EXIT=0); no new product file, so no fork-sources change.

## Other findings

- The vendored portsmf reader behind the classic MIDI import filter also accepts a format 0
  header declaring several tracks: `Mf_header` at
  `plugins/MidiImport/portsmf/src/allegrosmfrd.cpp:174-188` ignores its `ntrks` argument and
  only prints a message for `format > 1`, and `MidiImport::readSMF`
  (`plugins/MidiImport/MidiImport.cpp:279-284`) never checks `seq->get_read_error()`. That is a
  different, deliberately tolerant import path (portSMF's `Alg_error` comment says syntax errors
  are generally ignored), outside the scope of the new-p15-215 fix this job ports; reported here
  rather than changed unverified in this diff.
- Adding the check changes which reason a file malformed in two ways gets first: a format 0,
  two-track file with an SMPTE division or division 0 now refuses for the track count before
  the division. Every such file was already refused; no test pins the old precedence.

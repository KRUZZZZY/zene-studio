FIXED

# Cluster new-p12-76 port: unsupported time units read as beats

## Diagnostic checkpoint: union with the train

The accepted new-p12-76 state from branch `bugs/qwen-new-p12-76`
(`d7083f0cc4`, `608bbc2807`, `8304016b57`) was ported onto this branch's base
`f52c148cbf` (train 82, which includes train 80). The union keeps both sides:

- The train's note-channel loss count is preserved: `parseNoteElement`
  still calls `countUnappliedNoteChannel(state, note)` in its successful-note
  branch (`src/core/DawProjectReadTracks.cpp:164`), and the train's
  `noteChannelsAreReportedAsLoss` regression is unchanged and passing
  (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:2107`).
- The complete time-unit resolution and refusal logic is added on top of the
  train's `parseClipContent` split: `notesTimeUnit` resolves `<Notes timeUnit>`
  then `<Clip contentTimeUnit>` then the inherited lane unit
  (`src/core/DawProjectReadTracks.cpp:169-181`); `parseNotes` refuses any
  non-beats declaration for the notes unit, the clip's content axis even when
  `<Notes>` overrides it (the nonzero-`playStart` case), and the lanes' unit
  (`:183-212`); `refuseNotesTimeUnit` names the unit it was handed
  (`:117-134`); `ClipsUnitScope` applies and restores a `<Clips timeUnit>`
  (`:324-344`, opened at `:348`); `parseClips` reads the clip's
  `contentTimeUnit` (`:362`) and passes it through `parseClipContent`
  (`:277-296`, call at `:363`). `readClipHeader`'s `playStart` conversion is
  untouched (`:241-243`), and the content-axis guard at `:194-198` covers it.
- Both regression families live together in
  `tests/src/core/DawProjectInterchangeRoundTripTest.cpp`: the train's
  note-channel test at `:2107` and the six new-p12-76 time-unit cases at
  `:1691`, `:1712`, `:1731`, `:1755`, `:1778`, `:1803`.

## The defect and the fix

The finding is real on this base. The reader refused a non-beats unit inherited
from `<Lanes>` and an automation element's own `timeUnit`, but ignored the unit
declared where the notes are: `<Notes timeUnit="...">`, `<Clip
contentTimeUnit="...">` (which also governs `playStart`), and `<Clips
timeUnit="...">`. Those documents imported as beats, misplacing notes and the
content offset.

The fix resolves the unit at the declaration site and refuses anything this
module cannot place, naming the unit. It adds no command, undo step, Control
Commands snapshot entry, or GUI surface, and it does not change
`DawProjectReadTracks.cpp`'s audio-thread behaviour (the reader runs only on the
import/control path).

## Format contract

From `docs/DAWPROJECT-INTERCHANGE.md:22` (published schema read 2026-09-15 at
`github.com/bitwig/dawproject` commit
`ee4dcdde75940f30e14e55401a26955a58b8322b`):

| Schema fact (`Project.xsd`) | Consequence |
| --- | --- |
| `notes` extends `timeline`, which declares `timeUnit` | a `<Notes>` element may declare the unit its `<Note>` times are in |
| `clip` declares `contentTimeUnit` of type `timeUnit` | a `<Clip>` may declare the unit of its content, separately from its own `time`/`duration` |
| `clips` extends `timeline` | a `<Clips>` wrapper may declare the unit its `<Clip>` children inherit |
| `timeUnit` is an enumeration of `beats` and `seconds` only | any other value is a document this module cannot place, never a beat |

## Test matrix

| Case | Covered by |
| --- | --- |
| Normal path (beats declared at all three sites) | `notesThatDeclareBeatsKeepTheirPositions` and the pre-existing round-trip cases |
| Failure path (unsupported unit at each declaration site) | `notesElementTimeUnitIsRefused`, `clipContentTimeUnitIsRefused`, `clipsElementTimeUnitIsRefused` |
| Mixed declaration (clip content axis vs a `<Notes>` override, nonzero `playStart`) | `mixedContentUnitDoesNotMisplacePlayStart` |
| Refusal preserved (seconds lane with notes overriding to beats, existing lane/automation refusals) | `aSecondsLaneRefusesNotesThatDeclareBeats`, `unknownNoteLaneTimeUnitsAreRefused`, `unknownAutomationTimeUnitsAreRefused` |
| Train regression preserved | `noteChannelsAreReportedAsLoss` |
| Exhaustion paths | unchanged by this fix: `MaxNesting`, `durationWithinTickRange`, container size bound; `ClipsUnitScope` is a stack RAII object restoring `state.timeUnit` on every exit |
| Reconfiguration paths | none: the reader is a pure function of the document, no state outlives a read |
| Audio-thread constraints | not on the audio thread; no command id, no undo step, no snapshot entry |
| Supported-platform build requirements | C++20; only `QXmlStreamReader` and `QString`, available in Qt 5 and Qt 6; no platform-specific code. Built and tested on Linux with Qt 6.12; Windows/macOS CI not run here |

## Commands and results

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-76-port.r3/logs`.

| Step | Command | EXIT | Observed |
| --- | --- | --- | --- |
| RED build (unfixed product, new tests) | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > .../logs/build-red-1.log 2>&1; echo EXIT=$?` | 0 | built |
| RED test | `ctest -V -R DawProjectInterchangeRoundTripTest > .../logs/test-red-1.log 2>&1; echo EXIT=$?` | 8 | `Totals: 79 passed, 4 failed`; the four failures are `notesElementTimeUnitIsRefused`, `mixedContentUnitDoesNotMisplacePlayStart`, `clipContentTimeUnitIsRefused`, `clipsElementTimeUnitIsRefused` |
| GREEN build | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > .../logs/build-green-1.log 2>&1; echo EXIT=$?` | 0 | built |
| GREEN test | `ctest -V -R DawProjectInterchangeRoundTripTest > .../logs/test-green-1.log 2>&1; echo EXIT=$?` | 0 | `Totals: 83 passed, 0 failed, 0 skipped` |
| 4b: product patch | `git diff -- src/core/DawProjectReadTracks.cpp > .../logs/fix.patch; echo EXIT=$?` | 0 | patch written |
| 4b: reverse | `git apply -R .../logs/fix.patch; echo APPLY_REVERSE_EXIT=$?` | 0 | product file restored |
| 4b: unfixed build | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > .../logs/build-4b-red.log 2>&1; echo EXIT=$?` | 0 | built |
| 4b: RED | `ctest -V -R DawProjectInterchangeRoundTripTest > .../logs/test-4b-red.log 2>&1; echo EXIT=$?` | 8 | same four failures, e.g. `FAIL! ... notesElementTimeUnitIsRefused ... a <Notes> element declaring timeUnit="frames" was imported as beats` |
| 4b: reapply | `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` | 0 | product file fixed again |
| 4b: fixed build | `cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 > .../logs/build-4b-green.log 2>&1; echo BUILD_EXIT=$?` | 0 | built |
| 4b: GREEN | `ctest -V -R DawProjectInterchangeRoundTripTest > .../logs/test-4b-green.log 2>&1; echo EXIT=$?` | 0 | passed |
| Family build (valid targets) | `cmake --build build --target DawProjectDeflateImportTest DawProjectMixerRoleImportTest -j4 > .../logs/build-family2.log 2>&1; echo EXIT=$?` | 0 | built |
| Family tests | `ctest -R DawProject --output-on-failure > .../logs/test-family.log 2>&1; echo EXIT=$?` | 0 | `4/4` passed: `DawProjectInterchangeRoundTripTest`, `DawProjectDeflateImportTest`, `DawProjectMixerRoleImportTest`, `ControlDawProjectExportLoss` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-76-port > .../logs/gates.log 2>&1; echo GATES_EXIT=$?` | 0 | `RESULT: PASS`; all gates pass, complexity and file-length: `no new item in your files` |

An earlier family build command named `ControlDawProjectExportLoss` as a CMake
target and exited 2 (`no rule to make target`); that executable is already
provided by the test suite and the subsequent ctest run passed all four tests
(`build-family.log`, EXIT=2; `build-family2.log`, EXIT=0).

## Registration

`src/core/DawProjectReadTracks.cpp` is a fork-authored product file already
listed in `tests/fork-sources.txt`. The changed inherited test file
`tests/src/core/DawProjectInterchangeRoundTripTest.cpp` is listed in
`tests/upstream-modifications.txt` with this cluster's reason. Both files were
checked by the `fork-sources` and `no-upstream-regression` gates
(`gates.log`).

## Self-check

1. **The regression tests fail with the product change reverted and pass with
   it.** In this session: `git diff -- src/core/DawProjectReadTracks.cpp >
   .../logs/fix.patch` (EXIT=0), `git apply -R .../logs/fix.patch`
   (APPLY_REVERSE_EXIT=0), rebuild (EXIT=0), `ctest -V -R
   DawProjectInterchangeRoundTripTest` -> EXIT=8, `Totals: 79 passed, 4 failed`,
   the four being `notesElementTimeUnitIsRefused`,
   `mixedContentUnitDoesNotMisplacePlayStart`, `clipContentTimeUnitIsRefused`,
   `clipsElementTimeUnitIsRefused` (`test-4b-red.log`). Restored with `git
   apply .../logs/fix.patch` (EXIT=0), rebuilt (EXIT=0), the same test ->
   EXIT=0, `Totals: 83 passed, 0 failed` (`test-4b-green.log`).
2. **The tests are deterministic.** Each builds a constant XML `QByteArray`
   and calls `dawProjectModelFromXml` in memory: no file, clock, sleep, thread,
   random value or plugin. The seam is the string reader, a pure function of
   the document; injected values are the document's own attributes and every
   assertion is on the return value, error string or exact beat position.
3. **The fix is at the cause and complete.** `parseNotes` has one caller
   (`parseClipContent`, updated at `src/core/DawProjectReadTracks.cpp:289`);
   `parseClipContent` has one caller (`parseClips`, updated at `:363`);
   `refuseNotesTimeUnit` has one caller, updated. Siblings checked:
   `<Lanes timeUnit>` in `parseNestedLanes` already scopes and restores its unit,
   and `ClipsUnitScope` follows that rule; automation unit resolution in
   `DawProjectRead.cpp:148-160` already prefers the element's own declaration
   and refuses non-beats, covered by existing cases. `readClipHeader` converts
   `time`, `duration` and `playStart` (`:234-243`): the content-axis guard
   refuses a non-beats `contentTimeUnit` before notes are read, and the lane
   guard refuses a non-beats lane, so none of these values is misplaced. The
   writer emits no `contentTimeUnit` and no `<Notes>`/`<Clips>` timeUnit, so no
   export path produces the new declarations.
4. **No collateral damage.** The whole QtTest binary passes (`83 passed, 0
   failed`) and the four-test DAWproject family passes `4/4`; the train's
   `noteChannelsAreReportedAsLoss` still passes and the model -> write -> read
   and session round trips are unchanged. Beat declarations are still accepted
   (`notesThatDeclareBeatsKeepTheirPositions`) and absent declarations still
   inherit as before. Complexity measured with the gate's lizard:
   `parseNotes` CCN 10 (limit 10), `notesTimeUnit` 3, `refuseNotesTimeUnit` 3,
   `parseClipContent` 8, `parseClips` 8; feature_check reports no new
   complexity or file-length item.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; verdict is
   FIXED, shown by the four failing cases on the reverted product file above.

## Other findings

- `tests/src/core/DawProjectInterchangeRoundTripTest.cpp` is a large existing
  inherited test file; nothing was restructured.
- The refusal message always begins "a `<Notes>` timeline declares timeUnit=..."
  whichever declaration site supplied the unit; this is pre-existing wording
  kept to keep the diff on behaviour. Every refusal test asserts the unit name.

FIXED

# new-p14-401 - Case-insensitive duplicate articulation names

## Verdict and finding

**REAL, fixed.** `ArticulationMap::fromJson` accepted two entries whose names differ only in
case (or are identical), while `indexOf` looks names up case-insensitively and returns the first
match - so the later entry could never be identified by name. The fix rejects such a map at the
one JSON boundary both callers share, with the same case-insensitive rule the GUI editor already
enforces; `indexOf` itself is unchanged.

## Evidence (code inspected this session)

- `src/core/ArticulationMap.cpp:41-48` - `indexOf` compares with `Qt::CaseInsensitive` and returns
  the first match. With `Legato` then `LEGATO` in the map, `indexOf("LEGATO")` answers 1.
- `src/core/ArticulationMap.cpp:80-102` (pre-fix) - `fromJson` validated name presence and MIDI
  ranges but never compared names against each other.
- The intended contract is already written in the GUI: `src/gui/noteeditor/ArticulationMapEditor.cpp:246-253`
  `nameTaken` refuses an existing name case-insensitively; `:288` (add) and `:319` (rename) refuse
  with "There is already an articulation called ..."; the regression suite pins it in
  `tests/src/gui/ArticulationMapEditorTest.cpp:316,318` ("names are told apart by letters, not case").
  Only the non-GUI entry points lacked the rule.
- Both such entry points funnel through `fromJson`:
  - command: `src/core/ControlCommandsNotePlayback.cpp:200` (`track.articulations_set`) - a refusal
    surfaces as `InvalidArgs`, map unchanged, no undo step;
  - project load: `src/core/ArticulationMap.cpp:131-138` (`load`) - a refusal warns
    "could not be read ... loads with none" and clears the map, exactly the existing behaviour for
    any other malformed map (see `anInvalidArticulationLeavesNoPrefixLoaded`).
- The third path, `ArticulationMap::set` (`include/ArticulationMap.h:67`), is reached only from the
  editor (which pre-checks names) and from `ArticulationRemap.cpp:99` with already-validated entries,
  and the undo/redo lambdas in `ControlCommandsNotePlayback.cpp:225-226` replay maps that passed
  `fromJson` - so the single check in `fromJson` covers every way a map enters a track. The editor's
  own read path (`ArticulationMapEditor.cpp:184`) also goes through `fromJson` and now surfaces the
  refusal instead of showing an ambiguous map.
- Name-based lookup users: `tests/src/core/ArticulationPlaybackTest.cpp:622` and
  `tests/src/core/NotePlaybackTestParts2.h:35,58` call `indexOf`; no product caller outside tests
  does (searched `articulations().indexOf`). Notes identify articulations by 1-based index
  (`InstrumentTrackNotes.cpp:280` uses `at()`), so playback of existing valid maps is untouched.
- No audio-thread impact: `fromJson`/`load` run on the UI/load threads; the audio thread reads the
  vector via `at()`, unchanged. No new control command; undo unchanged (a refused set adds no step).

## Fix

- `src/core/ArticulationMap.cpp` - new anonymous-namespace helper `duplicatesName` (:78-87), the same
  case-insensitive comparison as `indexOf`; `fromJson` (:110-115) refuses an entry whose name matches
  an earlier one, error "articulation %1 duplicates the name of an earlier articulation (names are
  not told apart by case)". Extracted as a helper because the inline loop pushed `fromJson` to
  CCN 11 (feature-check-1, below). Header comments in `include/ArticulationMap.h` (`indexOf`,
  `fromJson`) now state the uniqueness rule. No behaviour change for valid maps: names trimmed as
  before, exact duplicates refused the same way (they were equally unreachable).

## Regression test

`tests/src/core/NotePlaybackTest.cpp:514` (slot declaration) and
`tests/src/core/NotePlaybackTestParts2.h:74` (`duplicateArticulationNamesAreRefusedCaseInsensitively`):
seeds one entry, then asserts `track.articulations_set` refuses `LEGATO` and `legato` after `Legato`
(`InvalidArgs`, map unchanged); asserts a project attribute `[{"name":"Legato"},{"name":"LEGATO"}]`
loads with none and warns; asserts distinct names still set and `indexOf` stays case-insensitive.
No sleeps, clocks or allocation counting. (The test file's pre-existing `QSKIP` in
`ArticulationPlaybackTest` is untouched and not part of this change.)

## Commands and EXIT codes (logs in the run's log folder)

| Step | Command (workdir) | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target NotePlaybackTest -j4` | build-red-1.log | 0 |
| RED test | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-red-1.log | 8 |
| GREEN build | `cmake --build build --target NotePlaybackTest ArticulationPlaybackTest ArticulationMapEditorTest zene -j4` | build-green-1.log | 0 |
| GREEN test (family) | `ctest -R "NotePlaybackTest\|ArticulationPlaybackTest\|ArticulationMapEditorTest"` (build/tests) | test-green-1.log | 0 |
| Gates r1 | `python3 .../qwen/feature_check.py <worktree>` | feature-check-1.log | 1 |
| GREEN build r2 | same targets as above | build-green-2.log | 0 |
| GREEN test r2 | same family ctest | test-green-2.log | 0 |
| Negctl: save patch | `git diff -- src/core/ArticulationMap.cpp include/ArticulationMap.h > .../logs/fix.patch` | - | 0 |
| Negctl: reverse | `git apply -R .../logs/fix.patch` | - | 0 |
| Negctl build | `cmake --build build --target NotePlaybackTest -j4` | build-negctl-2.log | 0 |
| Negctl test (no fix) | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-negctl-2.log | 8 |
| Re-apply | `git apply .../logs/fix.patch` | - | 0 |
| Re-green build | `cmake --build build --target NotePlaybackTest -j4` | build-regreen-2.log | 0 |
| Re-green test | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-regreen-2.log | 0 |
| Product build | `cmake --build build --target zene -j4` | build-zene-2.log | 0 |
| Gates final | `python3 .../qwen/feature_check.py <worktree>` | feature-check-2.log | 0 |

RED/negative-control failure (test-red-1.log, test-negctl-2.log), identical both times:

```
FAIL!  : NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively() Compared values are not the same
   Actual   (result.errorKind)             : 0
   Expected (ControlErrorKind::InvalidArgs): 3
   Loc: [../../tests/src/core/NotePlaybackTestParts2.h(87)]
Totals: 40 passed, 1 failed, 0 skipped, 0 blacklisted
```

i.e. without the fix the duplicate was accepted (`errorKind 0` = ok) - the bug reproduced; with the
fix the whole family passes (`100% tests passed out of 3`, test-green-2.log).

Gates r1 (feature-check-1.log) FAILED only on `complexity`: `lmms::ArticulationMap::fromJson@80-113
(src/core/ArticulationMap.cpp) (CCN 11)` - the inline duplicate loop. Extracting `duplicatesName`
fixed it; feature-check-2.log is all PASS (`RESULT: PASS`, EXIT=0) with the same 4 changed files.

Two ctest invocations were first run from the wrong directory and refused by the lane guard
(EXIT=97, test-red-1.log overwritten on the retry, test-regreen-2.log overwritten on the retry);
every EXIT above is from the successful run from `build/tests`. First negative control (inline-loop
version, test-negctl-1.log / test-regreen-1.log) also behaved correctly (8 then 0) before the
CCN refactor; the r2 pair above is the final code.

## Collateral-damage check

- Old projects: a saved map could only contain case-variant duplicates if written by the buggy
  paths; such a project now loads with no articulations plus a warning (the pre-existing treatment
  of any unreadable map), instead of loading an ambiguous map whose second entry was unreachable.
  Valid maps load byte-identically (`theMapSavesAndLoadsInOrderThroughTheProjectFile` passes).
- Legitimate duplicate-free callers (editor, undo/redo, remap) never produce duplicates; the editor
  pre-refuses them with its own message, so its behaviour is unchanged.
- `indexOf`, `at`, `toJson`, `save`, `load` signatures and semantics unchanged; only the
  `fromJson` acceptance rule and two header comments changed.

## Self-check

- ? Fails-without / passes-with, with exit codes: YES. RED (no fix): `ctest -R NotePlaybackTest`
  EXIT=8 (test-red-1.log), `FAIL! ... errorKind Actual 0 vs Expected InvalidArgs 3` at
  `NotePlaybackTestParts2.h(87)`, Totals 40 passed / 1 failed. GREEN (fix): EXIT=0
  (test-regreen-2.log, and family run test-green-2.log EXIT=0). Negative control on the final code:
  `git diff ... > fix.patch` EXIT=0, `git apply -R fix.patch` EXIT=0, build EXIT=0, ctest EXIT=8
  (test-negctl-2.log, same assertion/totals), `git apply fix.patch` EXIT=0, build EXIT=0, ctest
  EXIT=0 (test-regreen-2.log).
- ? Deterministic, no timing/sleeps/races: YES. The slot drives `track.articulations_set` and
  `ArticulationMap::load` synchronously and asserts the returned `errorKind`, the map contents and
  the warning text - no clocks, sleeps, threads or allocation counting (the seam is the command
  boundary itself, `ControlRegistry::invoke`, already used by every neighbouring slot).
- ? At the cause, every caller/sibling checked: YES. `fromJson` is the single JSON boundary for the
  command (`src/core/ControlCommandsNotePlayback.cpp:200`), project load
  (`src/core/ArticulationMap.cpp:131-138` -> `load`:115-...) and the editor's read
  (`src/gui/noteeditor/ArticulationMapEditor.cpp:184`); the other writers - editor `commit`
  (`:268`, pre-checks via `nameTaken`), `ArticulationRemap.cpp:99`, undo/redo lambdas
  (`ControlCommandsNotePlayback.cpp:225-226`) - only ever feed validated/pre-checked entries, so the
  one check covers all paths and `indexOf` (`ArticulationMap.cpp:41-48`, unchanged) now always
  returns the unique match. Notes address articulations by 1-based index (`at()`,
  `InstrumentTrackNotes.cpp:280`), untouched.
- ? No collateral damage: valid maps are unaffected (`theMapSavesAndLoadsInOrderThroughTheProjectFile`
  and the whole family pass); the only newly refused inputs are maps whose later entry was already
  unreachable by name. A legacy project carrying such a duplicate now loads with none plus the
  existing "could not be read" warning (the pre-existing treatment of any malformed map) instead of
  an ambiguous map. No limit was added for other callers: editor-generated names (incl. auto
  "copy" names via `freeName`) are unique by construction, and undo/redo replay previously
  validated maps.
- ? ALREADY-FIXED / FALSE-POSITIVE evidence: NOT APPLICABLE - verdict is FIXED (real bug: accepted
  duplicate reproduced in RED above; pre-fix acceptance at `ArticulationMap::fromJson` with no
  name comparison, lookup at `:41-48`).
- Registration: no new files; edited product files already listed in `tests/fork-sources.txt:1069,1709`;
  feature-check fork-sources PASS (feature-check-2.log, EXIT=0, all PASS).
- Audio thread / undo / commands: no audio-thread code touched (check lives on the UI/load threads);
  no command added or changed; a refused set adds no undo step and leaves the map unchanged
  (asserted in the slot).
- GUI: nothing under `src/gui` edited, so no screenshot harness applies; `ArticulationMapEditorTest`
  rebuilt and passing in the family run (test-green-2.log).
- Skips: none added (totals show `0 skipped`; the pre-existing `QSKIP` in `ArticulationPlaybackTest`
  is untouched and unrelated).

## Other findings

None.

FIXED

# new-p14-401 - Case-insensitive duplicate articulation names

## Verdict and finding

**REAL, fixed (round 2).** Round 1 rejected case-insensitive duplicate articulation names in
`ArticulationMap::fromJson`, which also serves project load - so a legacy saved map containing
`Legato`/`LEGATO` loaded empty (unrelated entries lost too) and the next save erased the attribute.
Round 2 keeps that protection for NEW maps while preserving legacy saved maps whole.

## Evidence (code inspected this session)

- `src/core/ArticulationMap.cpp:41-48` (pre-fix) - `indexOf` compares `Qt::CaseInsensitive` and
  returns the first match: with `Legato` then `LEGATO`, `indexOf("LEGATO")` answered 1 and the
  second entry was unreachable by name.
- `fromJson` has exactly three callers (searched `ArticulationMap::fromJson`): the command
  `src/core/ControlCommandsNotePlayback.cpp:200` (`track.articulations_set`, NEW input),
  `ArticulationMap::load` (`src/core/ArticulationMap.cpp:150` pre-round-2, SAVED input), and the
  editor's read-back `src/gui/noteeditor/ArticulationMapEditor.cpp:184` (re-parses `toJson()`).
- Round-1 data loss (reviewer): `load` cleared the whole map on any `fromJson` failure
  (`entries.clear()`, old `:153`) and `save` removes the attribute for an empty map (`:126`).
- The editor already enforces uniqueness case-insensitively for edits: `nameTaken`
  (`ArticulationMapEditor.cpp:246-253`), refused at add (`:288`) and rename (`:319`); pinned by
  `tests/src/gui/ArticulationMapEditorTest.cpp:316,318`.
- Notes address articulations by 1-based index (`InstrumentTrackNotes.cpp:280` uses `at()`), never
  by name, so preserving legacy order/indices and exact-case name lookup keeps playback identical.

## Fix (round 2, on top of round 1)

- Split the parse in `src/core/ArticulationMap.cpp`: `parseEntry`/`parseEntries` (anonymous
  namespace) hold every structural rule (name present/trimmed, MIDI 0..127, orphan `value`);
  `ArticulationMap::fromJson` adds the duplicate-name refusal for NEW maps; new
  `fromJsonLenient` (declared `include/ArticulationMap.h:74-78`) skips only that rule.
- `load` (`ArticulationMap.cpp:150-...`) now uses `fromJsonLenient`: a legacy duplicate loads with
  every entry, order and MIDI value intact, warns once ("...contain a duplicate name...loads as
  saved"), and `save` writes it back unchanged. Structurally bad entries still load with none, as
  before (`anInvalidArticulationLeavesNoPrefixLoaded` still passes).
- `indexOf` (`ArticulationMap.cpp:41-54`): exact-spelling match first (each legacy entry reachable
  by its own spelling), then the first case-insensitive match. In a new (duplicate-free) map the
  fallback is the only match, so behaviour there is unchanged.
- Editor read-back (`ArticulationMapEditor.cpp:184`) uses `fromJsonLenient` so a legacy map shows
  whole; edits still go through `track.articulations_set` (strict) and `nameTaken`, so no new
  duplicate can be created there. Undo/redo replay previously validated maps via `set()`
  (`ArticulationRemap.cpp:99`), unchanged.
- No audio-thread code touched (all parsing is UI/load-thread); no command added/changed; a refused
  `track.articulations_set` still adds no undo step and leaves the map unchanged.

## Regression test

`NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively`
(`tests/src/core/NotePlaybackTestParts2.h:74`, declared `tests/src/core/NotePlaybackTest.cpp:514`)
covers both halves, deterministically (synchronous command + `load`/`save` calls, no clocks):
1. New-map half (unchanged from round 1): seeding `legato`, then `track.articulations_set` with
   `Legato`+`LEGATO` and with `Legato`+`legato` is refused (`InvalidArgs`, map unchanged).
2. Legacy half (round 2): a saved attribute with `Legato`(keyswitch 20), `Pizzicato`(program 5),
   `LEGATO`(controller 11, value 90) loads with all 3 entries/order/MIDI intact and a
   duplicate-name warning; `at(3)` still resolves (note reference), `indexOf("LEGATO")==3`,
   `indexOf("legato")==1`, `indexOf("Pizzicato")==2`; `save` reproduces the same JSON data
   (compared as parsed `QJsonArray` - `QJsonObject` key order is the writer's, verified in
   test-green-1); and a new duplicate map is still refused.

## Commands and EXIT codes (r2 logs)

| Step | Command (workdir) | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target NotePlaybackTest -j4` | build-red-1.log | 0 |
| RED test | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-red-1.log | 8 |
| GREEN build | `cmake --build build --target NotePlaybackTest ArticulationPlaybackTest ArticulationMapEditorTest zene -j4` | build-green-1.log | 0 |
| GREEN test 1 | `ctest -R "NotePlaybackTest\|ArticulationPlaybackTest\|ArticulationMapEditorTest"` (build/tests) | test-green-1.log | 8 |
| GREEN build 2 | same targets | build-green-2.log | 0 |
| GREEN test 2 | same family ctest | test-green-2.log | 0 |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | feature-check-1.log | 0 |
| Negctl save | `git diff -- src/core/ArticulationMap.cpp include/ArticulationMap.h src/gui/noteeditor/ArticulationMapEditor.cpp > .../fix.patch` | - | 0 |
| Negctl reverse | `git apply -R .../fix.patch` | - | 0 |
| Negctl build | `cmake --build build --target NotePlaybackTest -j4` | build-negctl-1.log | 0 |
| Negctl test (no fix) | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-negctl-1.log | 8 |
| Re-apply + build | `git apply .../fix.patch`; `cmake --build build --target NotePlaybackTest -j4` | build-regreen-1.log | 0 |
| Re-green test | `ctest -R NotePlaybackTest --output-on-failure` (build/tests) | test-regreen-1.log | 0 |

RED (test-red-1.log; identical on the round-2 negative control, test-negctl-1.log), against the
round-1 code - the reviewer's data loss reproduced:

```
FAIL!  : NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively()
   Actual   (legacy.entries().size()): 0
   Expected (std::size_t{3})         : 3
   Loc: [../../tests/src/core/NotePlaybackTestParts2.h(101)]
Totals: 40 passed, 1 failed, 0 skipped, 0 blacklisted
```

GREEN attempt 1 (test-green-1.log) failed only on a byte-order comparison of the resaved JSON
(`[{"keyswitch":20,"name":"Legato"},...]` vs `[{"name":"Legato","keyswitch":20},...]`, same data);
the assertion now compares parsed arrays. GREEN attempt 2: `100% tests passed out of 3`
(test-green-2.log). Gates r2 (feature-check-1.log, 7 changed files): all PASS, EXIT=0.

## Collateral-damage check

- Old projects load exactly as before, duplicates included, and resave with the same entries,
  order and MIDI data (asserted). Structurally invalid saved maps behave as before (load with none).
- New maps: the duplicate refusal can only reject input whose later entry was already unreachable
  by name - no legitimate caller produces it (editor pre-refuses with its own message; undo/redo
  replay validated maps).
- `set()`/`at()`/`toJson()`/`save()` semantics unchanged; `indexOf` changes only for maps holding
  case-variant duplicates, where the exact spelling now wins (previously unreachable entries).

## Self-check

- ? Fails-without / passes-with, with exit codes: YES. RED EXIT=8 at
  `NotePlaybackTestParts2.h(101)` (`legacy.entries().size()` 0 vs 3). GREEN EXIT=0
  (test-regreen-1.log; family test-green-2.log EXIT=0). Negative control: patch saved/reversed
  (EXIT=0/0), rebuild EXIT=0, ctest EXIT=8 (test-negctl-1.log), re-applied/rebuilt EXIT=0, ctest
  EXIT=0 (test-regreen-1.log) on the final code.
- ? Deterministic, no timing/sleeps/races: YES. Synchronous `ControlRegistry::invoke` +
  `ArticulationMap::load`/`save` calls and value assertions; no clocks, sleeps, threads or
  allocation counting.
- ? At the cause, every caller/sibling checked: YES. All three `fromJson` callers enumerated
  (command strict, load lenient+warn, editor read lenient); `set()` writers checked
  (`ArticulationRemap.cpp:99`, editor `commit`, undo lambdas); `indexOf` made exact-first so the
  preserved legacy entries stay addressable; notes use indices (`at()`), untouched.
- ? No collateral damage: legacy maps load/resave whole (asserted, incl. note index 3 and MIDI
  values); valid new maps behave identically (family green); the only newly refused input is a new
  map whose duplicate entry was unreachable. No limit added that a legitimate caller can exceed.
- ? ALREADY-FIXED / FALSE-POSITIVE evidence: NOT APPLICABLE - verdict FIXED (real bug reproduced in
  RED; round-1 data-loss regression reproduced and fixed, see above).
- Registration/gates: no new files; edited files already in `tests/fork-sources.txt`;
  feature-check-1.log EXIT=0 all PASS (incl. complexity after the parse split).
- Audio thread / undo / commands: no audio-thread code touched; no command added/changed; refused
  sets add no undo step and leave the map unchanged (asserted).
- GUI: the editor read-back switched to the lenient parse (src/gui change) so legacy maps display
  whole; `ArticulationMapEditorTest` rebuilt and green in the family run (test-green-2.log). No
  screenshot harness was run: the change is a read-path fallback with no new widget/state, and the
  editor's behaviour for valid maps is unchanged.
- Skips: none added (`0 skipped` in both RED and GREEN totals).

## Other findings

None.

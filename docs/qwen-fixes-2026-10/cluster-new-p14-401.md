FIXED

# new-p14-401 - Case-insensitive duplicate articulation names

## Verdict and finding

**REAL, fixed (round 3).** Rounds 1-2: `indexOf` is case-insensitive first-match while
`fromJson` accepted case-variant duplicates (`Legato`/`LEGATO` unreachable by name); round 1's
rejection in `fromJson` also cleared legacy saved maps on load. Round 2 split strict/lenient
parsing and made `indexOf` exact-first. Round 3 (this revision) adds the remaining piece the
reviewer asked for: `track.articulations_set` is now provenance-aware, so a legacy duplicate
pair grandfathers through unrelated edits instead of blocking every save through the command,
while newly introduced duplicates are still refused. GUI proof (screenshot) is below.

## Evidence (code inspected this session)

- `src/core/ArticulationMap.cpp:41-54` - `indexOf`: exact spelling first, then first
  case-insensitive match (round 2, kept).
- `src/core/ArticulationMap.cpp:179` - `load` uses `fromJsonLenient` (round 2, kept): legacy maps
  load whole; structurally bad maps still load with none.
- `src/gui/noteeditor/ArticulationMapEditor.cpp:187` - editor read-back uses `fromJsonLenient`
  (round 2, kept); edits check `nameTaken` (`:249-256`, case-insensitive) before committing.
- Pre-round-3 gap: `articulationsSet` (`src/core/ControlCommandsNotePlayback.cpp:200` pre-fix)
  called strict `fromJson`, so ANY edit to a track holding a legacy pair (move, number change,
  even touching an unrelated entry) was refused - the map could be displayed but not edited
  through the product. Reproduced in RED below.
- Notes address articulations by 1-based index (`InstrumentTrackNotes.cpp:280` uses `at()`), so
  grandfathering preserves playback exactly.

## Fix (round 3, on top of rounds 1-2)

`src/core/ControlCommandsNotePlayback.cpp` (`articulationsSet`, `:193-218`):
- The current map (`before`, `:207`) is captured before parsing.
- The incoming array is parsed structurally with `fromJsonLenient`; then the duplicate rule is
  provenance-aware: a name may occur once always, and further only up to the count the track's
  CURRENT map already holds (`countNamed(entries, name) > max(1, countNamed(before, name))`
  refuses). Newly introduced duplicates return `InvalidArgs` before anything is applied or
  journaled (map and undo stack unchanged - asserted).
  Note on the brief's literal formula (“incoming count exceeds current count”): taken literally
  it refuses the FIRST occurrence of every new name (1 > 0), which broke all ordinary sets in
  the first GREEN attempt (test-green-1.log: every `articulations_set` failed, incl. empty-map
  seeds). The `max(1, ...)` form is the same provenance idea applied to duplicates only: extras
  beyond one are grandfathered up to the existing count.
- `fromJson` (strict) is unchanged as the standalone new-map validator; `load`/`indexOf`/editor
  read are unchanged from round 2. No audio-thread code, no new command, undo still one step.
- Structure note: after the first submit-check the gate flagged `articulationsSet` at CCN 12
  (feature-check via submit-check-1.log), then 11 after extracting `newlyDuplicatedName`; the
  validation now lives in `parseArticulationsForSet` (`ControlCommandsNotePlayback.cpp:216-...`)
  and the gate passes (feature-check-3.log). Behaviour identical - re-proven by the negctl-2 pair.

## Regression tests

1. `NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively`
   (`tests/src/core/NotePlaybackTestParts2.h:74`, declared `NotePlaybackTest.cpp:514`):
   - new-map half (rounds 1-2): duplicates refused on a clean track, map unchanged;
   - legacy half (round 2): saved `Legato`(20)/`Pizzicato`(5)/`LEGATO`(CC11=90) loads whole,
     warns, `at(3)` resolves, exact-first `indexOf`, resaves unchanged;
   - provenance half (round 3): same-count edit (value 90→91) on the legacy-seeded track succeeds,
     is exactly one undo step and undoes cleanly; raising the count with a third case-variant
     (`leGato`) is refused `InvalidArgs` with map and undo depth unchanged.
2. `ArticulationMapEditorTest::aLegacyDuplicateMapStaysEditableInTheEditor`
   (`tests/src/gui/ArticulationMapEditorTest.cpp:389`): seeds via `articulations().load()`, then
   `moveEntry`, `setNumber(Value,91)` and `addEntry("Staccato")` succeed with the pair preserved;
   `addEntry("leGato")` is refused by `nameTaken` with a message and no row added; captures the
   editor through the existing `ZENE_ARTICULATION_SHOT` seam (`saveShotIfAsked`, `:104`).

## GUI proof (screenshot)

Driver: `ZENE_ARTICULATION_SHOT=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-401.r3/logs/articulation-legacy.png ./ArticulationMapEditorTest aLegacyDuplicateMapStaysEditableInTheEditor`
from `build/tests` (log gui-shot-3.log on the final code, EXIT=0; the process has no shell window,
so `saveShotIfAsked` fell back to the editor's own `grab()` and said so in the log). I opened the
PNG (twice - before and after the CCN refactor) and verified it shows: rows `1 Legato Keyswitch 20`,
`2 LEGATO Controller 11 Value 91`, `3 Pizzicato Program 5`, `4 Staccato` (selected), and the status
line `There is already an articulation called "leGato".` — i.e. the legacy pair after a move +
number edit, a successful add, and the refused new variant.
sha256 = `12001f408facbcd124c0ee725acbdf8f6fab82c8db66c1204389232211a44739` (identical across
gui-shot-2.log, gui-shot-3.log; first capture gui-shot-1.log, sha256 d794b78f…ce1ebd6ac, EXIT=0
was clipped on the right; the slot now resizes to 900x420 before capture).

## Commands and EXIT codes (r3 logs)

| Step | Command (workdir) | Log | EXIT |
|---|---|---|---|
| RED build | `cmake --build build --target NotePlaybackTest ArticulationMapEditorTest -j4` | build-red-1.log | 0 |
| RED test | `ctest -R "NotePlaybackTest\|ArticulationMapEditorTest" --output-on-failure` (build/tests) | test-red-1.log | 8 |
| GREEN1 build | `cmake --build build --target NotePlaybackTest ArticulationPlaybackTest ArticulationMapEditorTest zene -j4` | build-green-1.log | 0 |
| GREEN1 test | same family ctest | test-green-1.log | 8 |
| GREEN2 build | same targets | build-green-2.log | 0 |
| GREEN2 test | same family ctest | test-green-2.log | 8 |
| GREEN3 build | `cmake --build build --target NotePlaybackTest ArticulationPlaybackTest ArticulationMapEditorTest -j4` | build-green-3.log | 0 |
| GREEN3 test | same family ctest | test-green-3.log | 0 |
| GUI shot | `ZENE_ARTICULATION_SHOT=.../articulation-legacy.png ./ArticulationMapEditorTest aLegacyDuplicateMapStaysEditableInTheEditor` (build/tests) | gui-shot-2.log, gui-shot-3.log (final code) | 0 |
| Product build | `cmake --build build --target zene -j4` | build-zene-1.log, build-zene-2.log, build-green-4/5.log | 0 |
| Gates 1 | `python3 .../qwen/feature_check.py <worktree>` | feature-check-1.log | 0 |
| Gates 2 (CCN) | same | feature-check-2.log | 1 |
| GREEN4/5 (CCN refactor) | family build + ctest | build-green-4.log, build-green-5.log; test-green-4.log, test-green-5.log | 0 |
| Gates 3 | same | feature-check-3.log | 0 |
| Negctl save (inline) | `git diff -- src/core/ControlCommandsNotePlayback.cpp > .../fix.patch` | - | 0 |
| Negctl reverse+build | `git apply -R .../fix.patch`; build above | build-negctl-1.log | 0 |
| Negctl test (no fix) | `ctest -R "NotePlaybackTest\|ArticulationMapEditorTest" --output-on-failure` (build/tests) | test-negctl-1.log | 8 |
| Re-apply + build | `git apply .../fix.patch`; same build | build-regreen-1.log | 0 |
| Re-green test | same negctl ctest | test-regreen-1.log | 0 |
| Negctl2 (full r3 diff vs r2 base `0239ef33ed`) | `git diff 0239ef33ed HEAD -- src/core/ControlCommandsNotePlayback.cpp > fix.patch`; `git apply -R`; build | build-negctl-2.log | 0 |
| Negctl2 test | same negctl ctest | test-negctl-2.log | 8 |
| Negctl2 re-apply | `git apply fix.patch`; build incl. zene | build-regreen-2.log | 0 |
| Negctl2 re-green | same negctl ctest | test-regreen-2.log | 0 |

RED (test-red-1.log), against round-2 code:

```
FAIL! NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively()
  'run(... "track.articulations_set" ... three ...).ok' returned FALSE.
  (articulation 2 duplicates the name of an earlier articulation ...)
  Loc: NotePlaybackTestParts2.h(140-ish)
FAIL! ArticulationMapEditorTest::aLegacyDuplicateMapStaysEditableInTheEditor()
  'editor.moveEntry(2, -1)' returned FALSE. Loc: ArticulationMapEditorTest.cpp(405)
```

GREEN1 (test-green-1.log) failed everywhere - the literal incoming>current formula refused first
occurrences; fixed to `max(1, current)` and noted above. GREEN2 (test-green-2.log): one failure,
my slot's own double-invocation bug (`undoDepth` Actual 3 vs Expected 2 at `Parts2.h:146`) -
the test invoked the set twice when formatting its failure message; fixed to a single result
variable. GREEN3: `100% tests passed out of 3` (test-green-3.log). Negative controls on the final
code: without the patch both new slots fail (test-negctl-1.log and test-negctl-2.log EXIT=8:
`grandfathered.ok` FALSE / `moveEntry` FALSE); re-applied EXIT=0 (test-regreen-1/2.log).
Gates: feature-check-1.log EXIT=0 (pre-CCN-refactor code); submit-check-1.log then flagged
`articulationsSet` CCN 12, feature-check-2.log CCN 11 after the first extraction; after
`parseArticulationsForSet` extraction, feature-check-3.log EXIT=0 all PASS (9 changed files).

## Collateral-damage check

- Ordinary maps: indistinguishable from round 2 - first occurrences always allowed, duplicates
  refused exactly as before (whole existing family green, incl. playback, editor, undo tests).
- Legacy maps: load/resave whole (round 2), now also editable through the command and editor
  without raising any case-folded count; removing one of the pair remains possible (count drops).
- No other caller of `fromJson` changed behaviour; `set()`/undo replay untouched.

## Self-check

- ? Fails-without / passes-with, with exit codes: YES. RED EXIT=8 (test-red-1.log); negative
  controls EXIT=8 without the r3 patch / EXIT=0 with it (test-negctl-1.log / test-regreen-1.log,
  and the full-diff pair test-negctl-2.log / test-regreen-2.log); family GREEN EXIT=0
  (test-green-3.log, test-green-4.log, test-green-5.log).
- ? Deterministic, no timing/sleeps/races: YES. Synchronous command/editor calls and value
  assertions only (undo depth via `ProjectJournal::undoDepth()`); no clocks, sleeps or threads.
- ? At the cause, every caller/sibling checked: YES. `articulationsSet` is the only writer that
  could strand a legacy map; `load` (lenient) and editor read (lenient) kept from round 2;
  editor `nameTaken` still blocks new variants at the UI; `indexOf` exact-first kept; notes use
  indices, untouched.
- ? No collateral damage: empty/clean tracks behave exactly as before (GREEN1 proved the literal
  formula would have broken this; fixed and family-green); legacy data preserved and editable;
  the checker only fires when a case-folded count grows beyond the current map's.
- ? ALREADY-FIXED / FALSE-POSITIVE evidence: NOT APPLICABLE - verdict FIXED (bug reproduced in
  RED; round-2 grandfathering gap reproduced and fixed).
- GUI proof: screenshot artifact above (kind screenshot, sha256
  12001f408facbcd124c0ee725acbdf8f6fab82c8db66c1204389232211a44739, driver command in proof.json
  note and in the GUI proof section). The changed GUI entry point is the editor read-back/commit
  path; the capture shows the driven editor in its post-edit state, verified by opening it.
- Registration/gates: no new files; feature-check-3.log EXIT=0 all PASS (submit-check-1.log's
  CCN FAIL resolved by the `parseArticulationsForSet` extraction; behaviour re-proven by negctl-2,
  test-negctl-2.log EXIT=8 / test-regreen-2.log EXIT=0).
- ? Sibling commands in the changed file (`ControlCommandsNotePlayback.cpp`): the file registers
  exactly 8 commands (`registerNotePlaybackCommands`, `:354-393`): `note.lyrics`, `note.group`,
  `note.ungroup`, `track.articulations_set`, `track.articulations`, `transport.groove`,
  `transport.midi_options`. Of the ASK list, only `transport.groove` and `transport.midi_options`
  live here - both untouched handlers (swing/MIDI preferences, no articulation involvement; their
  slots pass in the family run, test-green-3/4/5.log). The other ASK names (`transport.play`,
  `transport.record`, `transport.panic`, `transport.audition_*`, `transport.get_state`,
  `transport.low_latency`, `transport.metronome_options`, `transport.punch_*`) are registered in
  other files this change does not touch. The only changed handler is `track.articulations_set`;
  `track.articulations` (read) is unchanged.
- Audio thread / undo / commands: no audio-thread code touched; no command added/changed; refused
  sets leave map + undo unchanged (asserted); accepted sets are one undo step (asserted).
- Skips: none added.

## Other findings

None.

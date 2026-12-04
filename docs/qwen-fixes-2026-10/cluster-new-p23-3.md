# cluster-new-p23-3 — marker.set on an unchanged marker records a no-op undo step and dirties the project

Verdict: FIXED

## Evidence

- `src/core/ControlCommandsMarkers.cpp:111-129` (`recorded()`, the finding's historical
  line 91): it captured `before`, ran the edit, then unconditionally called
  `control::addUndoStep(...)`, `Engine::getSong()->setModified()` and attached a
  reversible `__transaction`. Nothing compared `before` with `after`, so
  `marker.set` naming the tick, name, colour, action and args the marker already
  had pushed a step that restores an identical list (one more press of Ctrl+Z that
  does nothing) and marked the project modified.
- The registry cannot repair that from outside: `recorded()` also attached
  `__transaction`, and `ControlRegistry::changedNothing()`
  (`src/core/ControlRegistry.cpp:315-335`) only suppresses the record for a
  TrueInverse row when the call left no `__transaction` and no step. So the fix
  has to be at the handler.
- The house rule for a value a command already has: `device.mpe_set`
  (`src/core/ControlCommandsDevice.cpp:149-153`) and `plugin.paths_set`
  (`src/core/ControlCommandsPluginPaths.cpp:69-70`) both return before
  `addUndoStep` when `changed` is false / the list is equal. `marker.set` is a
  TrueInverse row (`src/core/ControlReversibilityTableArranger.cpp:49-50`).
- RED before the fix, same test binary: `test-red-1.log` —
  `FAIL! : ProjectMarkersTest::settingTheValuesAMarkerAlreadyHasTakesNoUndoStep()
  ... Actual (undoDepth()): 2, Expected (afterAdd): 1, Loc:
  [../../tests/src/core/ProjectMarkersTest.cpp(178)]`, ctest EXIT=8.

## Fix

- `src/core/ControlCommandsMarkers.cpp`: two file-local helpers, `sameMarker()`
  and `sameMarkers()` (`:89-107`), compare two marker lists field for field
  (`Marker` has no `operator==`). `recorded()` now inserts the reply's `markers`
  list and returns before `addUndoStep`, `setModified` and the `__transaction`
  payload when `before` and `after` are equal (`:117-122`). The edit itself, the
  reply fields (`marker`, `markers`) and every real change are unchanged: a real
  edit still leaves ONE step with the same action-checkpoint payload.
- No new control command, no result-schema or args-schema change, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- No header change (`sameMarker`/`sameMarkers` live in the file's anonymous
  namespace), so no other target needs rebuilding beyond `zene` and the test
  targets named below.

## Test

- `tests/src/core/ProjectMarkersTest.cpp:161-212`,
  `settingTheValuesAMarkerAlreadyHasTakesNoUndoStep` (already-registered test
  file, `tests/CMakeLists.txt:1041`): add one marker, mark the project clean,
  then call `marker.set` with the same tick/name/colour and assert
  `control.undo_depth` and `control.transactions` are unchanged and
  `Song::isModified()` is false; the same case again for the stored action and
  its args; then a positive control — a real rename is exactly one step, and one
  `control.undo` puts the name back while leaving the action and args in place.
- Deterministic: no clock, sleep, thread or wait. It reads the journal through
  `control.undo_depth` (`depth`), the registry's record through
  `control.transactions` (`count`), and defines "clean" through the product's own
  `Song::noteProjectSaved()`; every value is the result of a synchronous command
  call.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-3.r1/logs`.

- RED (test added, product file untouched): `cmake --build build --target ProjectMarkersTest -j4`
  EXIT=0 (`build-red-1.log`); `cd build/tests && ctest -R '^ProjectMarkersTest$' --output-on-failure`
  EXIT=8 (`test-red-1.log`, the FAIL quoted above).
- GREEN: `cmake --build build --target zene ProjectMarkersTest -j4` EXIT=0
  (`build-green-1.log`); `cmake --build build --target zene ProjectMarkersTest
  SessionPerformTest ControlNoteNoOpUndoTest UndoHonestyTest UndoHonestyStateTest -j4`
  EXIT=0 (`build-family-1.log`); `cd build/tests && ctest -R
  '^(ProjectMarkersTest|SessionPerformTest|ControlNoteNoOpUndoTest|UndoHonestyTest|UndoHonestyStateTest)$'
  --output-on-failure` EXIT=0, 5/5 passed (`test-green-1.log`).
- 4b, the test catches the bug (`step4b-reverse.log`, `step4b-restore.log`,
  `build-4b-red-1.log`, `test-4b-red-1.log`, `build-4b-green-1.log`,
  `test-4b-green-1.log`):
  - `git diff -- src/core/ControlCommandsMarkers.cpp > .../logs/fix.patch` EXIT=0
  - `git apply -R .../logs/fix.patch` EXIT=0
  - `cmake --build build --target zene ProjectMarkersTest -j4` EXIT=0
  - `cd build/tests && ctest -R '^ProjectMarkersTest$' --output-on-failure` EXIT=8
    (`FAIL! ... Actual (undoDepth()): 2, Expected (afterAdd): 1`)
  - `git apply .../logs/fix.patch` EXIT=0
  - `cmake --build build --target zene ProjectMarkersTest -j4` EXIT=0
  - `cd build/tests && ctest -R '^ProjectMarkersTest$' --output-on-failure` EXIT=0
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-3`
  EXIT=0, `RESULT: PASS` — fork-sources PASS, all-sources-reproduce PASS,
  no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
  doc-figures PASS, complexity PASS (no new item in my files), file-length PASS
  (no new item in my files). Run twice: `gates-1.log` (product + test) and
  `gates-2.log` (with this report added), both EXIT=0, `RESULT: PASS`.

## Callers and siblings checked

- `recorded()`'s three callers: `addMarker` (`:132-145`) always appends a marker
  with a fresh id, so its before/after always differ; `removeMarker` (`:191-204`)
  returns `NotFound` before `recorded()` when the id is absent, and a successful
  remove always differs; `setMarker` (`:170-189`) was the no-op path and is the
  one the test drives.
- `marker.list` and `marker.jump` do not go through `recorded()` (non-mutating);
  `marker.remove` and `marker.add` are unchanged and covered by the existing tests
  in the same file, which still pass.
- `ControlCommandsAafImport.cpp:234-250` keeps its own whole-import step (it also
  builds tracks); it is a different command family, its step is not a per-marker
  edit and it is deliberately untouched here.
- `src/core/ProjectMarkers.cpp` is unchanged: save/load, the cap, the id repair
  and `restore()` behave exactly as before, so old projects load byte for byte as
  they did.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Reverted: build EXIT=0, `ctest -R '^ProjectMarkersTest$'` EXIT=8
  (`test-4b-red-1.log`, line 178: `Actual (undoDepth()): 2, Expected (afterAdd): 1`).
  Restored: build EXIT=0, same ctest EXIT=0 (`test-4b-green-1.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses no
  clock, timer, thread or sleep; the seams are the synchronous control commands
  `control.undo_depth` (`depth`), `control.transactions` (`count`) and the
  product's own `Song::noteProjectSaved()` for a clean project. The five-command
  family run (`test-green-1.log`) passes on the same binary.
- **The fix is at the cause and complete: every caller and sibling checked.** See
  "Callers and siblings checked": the three `recorded()` callers, the two
  non-mutating `marker.*` verbs, and the same house rule in `device.mpe_set` and
  `plugin.paths_set`. `sameMarker`/`sameMarkers` are file-local, so no other
  translation unit changes, and the file-local helpers stay under the complexity
  target (CCN 6 and 4).
- **No collateral damage.** The edit, the reply and its `marker`/`markers` fields
  are unchanged (asserted in the test); `marker.add`/`marker.remove` still record
  exactly one step each (existing slots in `ProjectMarkersTest`, still passing);
  no limit or check was added that any other caller could hit — the guard only
  decides whether a step is recorded, and only when the list is unchanged. Old
  projects and saved data are untouched: `ProjectMarkers::save`/`load` and the
  `<markers>` element were not modified.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable; the verdict is
  FIXED, with the RED run above showing the no-op step before the change.
- **Sibling commands in the changed command file (`marker.*`, and the `transport.*`
  commands this file reaches).** `marker.list` and `marker.jump` are `NotMutating`
  rows and never call `recorded()`; `marker.add` always adds a marker with its own
  id (a real change); `marker.remove` refuses an absent id before `recorded()`;
  `marker.set` is the fixed path. All five keep their behaviour for a real change.
  `transport.*` appears in this file only as a command a marker can RUN
  (`marker.jump` invokes `transport.seek` at `:237`; a marker action such as
  `transport.set_tempo` is stored and validated by `readMarkerAction`/`actionArgsAreRunnable`).
  The fix only decides whether the marker-list edit itself records a step; it does
  not touch those handlers, their arguments or how they are invoked, so every
  `transport.*` sibling is unaffected (`SessionPerformTest` and `marker.jump` in
  `ProjectMarkersTest` still pass: `test-green-1.log`, 5/5).
- **Realtime.** Nothing here runs on the audio thread: `marker.*` handlers are
  registered `mutating` with `requiresEngine`, are invoked from the control thread
  (the registry's dispatch), and the added comparison allocates nothing (two
  iterators over an existing list, `QString::operator==` on existing strings).
  Marker actions themselves (`MarkerActions.cpp`) are unchanged and still run on
  the main thread.
- **Undo.** A real edit is still ONE step (`control.undo_depth` +1 in the test's
  positive control), a no-op leaves none, and the no-op no longer shadows the real
  step under it (one `control.undo` in the test takes back only the rename).

## Other findings

- `ControlCommandsAafImport.cpp:234-250` records its import step without
  comparing the marker lists it captured (`before`/`after`); that step also covers
  the tracks the import built, so it is not the same no-op shape, and I did not
  investigate or change it here.

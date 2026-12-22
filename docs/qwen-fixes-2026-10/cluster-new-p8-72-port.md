FIXED

# Cluster new-p8-72-port - omitting `folder` silently moves a track to the root

## Decision

REAL, and fixed. `track.set_folder` declared `folder` optional, and its handler
read an absent key as an empty string, which is the documented "take it out of
the folder" value. A caller that forgot the destination therefore silently moved
the track to the container root and recorded an undo step for it.

## Evidence (file:line on this branch, base 5f6b655e7)

- Handler: `src/core/ControlCommandsTrackFolder.cpp:64-67` -
  `destinationFolder` reads `args.value("folder").toString()` and treats empty
  (absent OR explicit `""`) as `nullptr` = container root.
- Registration: `src/core/ControlCommandsTrackFolder.cpp:309-312` listed only
  `track` as required, so `ControlRegistry::validateArgs`
  (`src/core/ControlRegistry.cpp:255-259`, returning `InvalidArgs` before the
  handler runs) never saw the omission.
- Contract: the command description itself says an *empty* 'folder' takes the
  track out (`ControlCommandsTrackFolder.cpp:303-305`); nothing documents
  omission as that. The sibling commands that address a folder name it as
  required: `track.folder_move` (`src/core/ControlCommandsArrangeTools.cpp:298-303`,
  required = folder, delta) and `track.folder_spans`
  (`src/core/ControlCommandsFolderSpans.cpp:362-364`, required = folder).
- Callers all send the key explicitly, so requiring it breaks none of them:
  `src/gui/TrackFolderMenu.cpp:79` (the "No folder" entry sends `QString()`),
  `tests/control-track-folder.py:302,308` (explicit `""`),
  `tests/control-arrangement-group-edits.py:33`, `tests/control-success-paths.py:196`,
  and every `TrackFolderTest` / `AudioAnalysisTest` / `HybridTrackInstrumentRoleTest`
  call site.
- Sibling paths checked and left alone: the undo `reparent()` helper
  (`ControlCommandsTrackFolder.cpp:91-99`) is internal and always passes a folder
  id captured from a real state; `Track::setParentFolder` (`src/core/Track.cpp:463`)
  is the engine call used on load (`TrackContainerFolders.cpp:99`) and by internal
  builders (DrumRack, flatten) - not a user folder move, so no check was added there.

## Fix

`src/core/ControlCommandsTrackFolder.cpp:297-312` (registration only): `folder`
joins `track` in the required list, and the description now states that omission
is refused. `ControlRegistry::validateArgs` refuses the call with
`InvalidArgs` before the handler runs - no reparent, no undo step, no dirty
project. An explicit empty string still means the container root, exactly as
before, so the GUI "No folder" action and every script above keep working.
No new command, no audio-thread code, no load-path or file-format change.

## Regression test

`tests/src/core/TrackFolderTest.cpp` slot
`omittingFolderDoesNotSilentlyMoveATrackToTheRoot` (existing suite, no new file):
puts a child in a folder, marks the song clean, then invokes `track.set_folder`
with only `track`. It asserts the call is refused with `InvalidArgs`, the child
is still in its folder, the last transaction inverse is unchanged (no undo step
was taken), and the project is still clean. It then asserts the explicit `""`
still unparents, guarding the documented way out.

## Commands run and results

All output is under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-72-port.r2/logs/`.

| # | Command | EXIT | Result |
|---|---|---|---|
| 1 | `cmake --build build --target TrackFolderTest -j4 > logs/build-1.log 2>&1` | 0 | Test-only build with the new slot. |
| 2 (RED) | from `build/tests`: `ctest -R TrackFolderTest --output-on-failure > logs/test-1.log 2>&1` | 8 | `FAIL! : TrackFolderTest::omittingFolderDoesNotSilentlyMoveATrackToTheRoot() '!refused.ok' returned FALSE.` - 44 passed, 1 failed. |
| 3 | `cmake --build build --target TrackFolderTest zene -j4 > logs/build-2.log 2>&1` | 0 | Rebuilt with the fix. |
| 4 (GREEN) | from `build/tests`: `ctest -R TrackFolderTest --output-on-failure > logs/test-2.log 2>&1` | 0 | 1 of 1 passed. |
| 5 | `git diff -- src/core/ControlCommandsTrackFolder.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | Fix reverted; only the test remained in the diff. |
| 6 | `cmake --build build --target TrackFolderTest -j4 > logs/build-3.log 2>&1` | 0 | Rebuilt without the fix. |
| 7 (RED, fix reverted) | from `build/tests`: `ctest -R TrackFolderTest --output-on-failure > logs/test-3-red.log 2>&1` | 8 | 0 of 1 passed - proves the test catches the bug. |
| 8 | `git apply logs/fix.patch` | 0 | Fix restored. |
| 9 | `cmake --build build --target TrackFolderTest zene -j4 > logs/build-4.log 2>&1` | 0 | Rebuilt with the fix. |
| 10 (GREEN, fix restored) | from `build/tests`: `ctest -R TrackFolderTest --output-on-failure > logs/test-4-green.log 2>&1` | 0 | 1 of 1 passed. |
| 11 | `cmake --build build --target AudioAnalysisTest HybridTrackInstrumentRoleTest TrackFolderMenuTest -j4 > logs/build-5.log 2>&1` | 0 | Other callers' tests rebuilt. |
| 12 | from `build/tests`: `ctest -R "TrackFolder\|AudioAnalysis\|HybridTrackInstrumentRole" --output-on-failure > logs/test-6-family.log 2>&1` | 0 | 5 of 5 passed (includes `ControlTrackFolderTranscript`). |
| 13 | `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 | All 8 gates PASS. |
| 14 | `python3 .../qwen/submit_check.py <worktree> new-p8-72-port > logs/submit-1.log 2>&1` | 0 | RESULT: PASS - all five checks PASS; the five `?` items are answered in Self-check below. |

Notes: step 2's first attempt used `ctest --test-dir build/tests`, which the guard
refused ("run ctest from <lane>/build/tests"); the guard's refusal was recorded in
`logs/test-1.log` and the run was repeated from `build/tests`. An earlier family run
(`logs/test-5-family.log`, EXIT 8) reported three tests "Not Run" because their
binaries had not been built yet; step 11-12 rebuilt them and all passed.

## Files committed

- `src/core/ControlCommandsTrackFolder.cpp`
- `tests/src/core/TrackFolderTest.cpp`
- `tests/upstream-modifications.txt` (registration entries for both files above)
- `docs/qwen-fixes-2026-10/cluster-new-p8-72-port.md` (this report)

No file was pushed. No new control command was added.

## Self-check

`submit_check.py <worktree> new-p8-72-port` (step 14, log `submit-1.log`, EXIT 0):
PASS on commits, working tree clean, report, tests changed, and gates. No FAIL.
The five ASK items are answered here with evidence:

- **Regression test fails without the fix and passes with it:** RED = step 2
  (EXIT 8) and step 7 (EXIT 8, fix reverted via `git apply -R`). GREEN = steps 4
  and 10 (EXIT 0). The failure message is the omission assertion itself.
- **Deterministic:** no sleeps, wall-clock, threads or timing. The child is placed
  with `setParentFolder`, the project is marked clean with `noteProjectSaved`, and
  the command is invoked synchronously through `ControlRegistry::invoke`.
- **Fix at the cause, siblings consistent:** the cause is the schema not requiring
  `folder`. The sibling folder-addressing commands (`track.folder_move`,
  `track.folder_spans`) already require it; the menu, scripts and tests all send it.
  The engine-level `Track::setParentFolder` and the load paths were deliberately not
  changed, because they run during project load and internal builds.
- **No collateral damage:** explicit `""` still unparents (asserted in the new slot
  and by `unparentingARootTrackIsANoOpNotACrash` / `reparentingMarksTheProjectModified`,
  which pass). No file format, load path or limit changed. The family run (step 12)
  passes 5 of 5, including the socket transcript.
- **Realtime / undo / commands:** the change is a schema required-list entry only -
  no audio-thread code, no allocation, no new command, no new undo step (the refusal
  happens in `validateArgs` before the handler, so nothing is recorded).

## Other findings

None observed in this lane's scope.

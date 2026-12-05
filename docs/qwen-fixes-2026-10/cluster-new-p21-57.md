FALSE-POSITIVE

new-p21-57: FALSE-POSITIVE

`applyFlatten` (`src/core/ControlCommandsRenderBounce.cpp:232`) does capture `Song* song = Engine::getSong();` at `:248` into its structural undo closure (`:250-256`, `restoreTrackFromXml(xml, song)` at `:253`), but that pointer cannot dangle and the closure cannot outlive the document it was recorded in: the engine's Song is one object for the whole process, and a project replacement clears the journal, which destroys the step before it could ever run against a replacement document. No product file was changed, so there is no fix and no regression test to add (see Self-check item 1).

## Evidence

**1. The captured pointer is a process-lifetime singleton, not a per-document one.**
- `include/Engine.h:71-73` — `getSong()` returns `s_song` and nothing else.
- `src/core/Engine.cpp:73` — `s_song = new Song;` inside `Engine::init`. A search for `new Song` and for `s_song =` over `src/` and `include/` returns exactly one allocation and one assignment (`Engine.cpp:49` is the `nullptr` initialiser; `tests/src/core/DeviceDspTestParts2.h:192,196` is a test seam that nulls and restores the pointer without deleting anything).
- `src/core/Engine.cpp:131` — `deleteHelper( &s_song );` is the only deletion, in `Engine::destroy`.
- `src/core/Song.cpp:1777` states the contract: "The Song object survives project replacement, so issue a fresh path identity here." `Song::loadProject` resets `this` (`clearProject()` at `src/core/Song.cpp:2167`) and `Song::createNewProject` likewise (`:1967`); neither allocates or frees a `Song`.

**2. A project replacement clears the journal, so the step cannot survive it.**
- `src/core/Song.cpp:1934` — `Engine::projectJournal()->clearJournal();` at the end of `Song::clearProject`.
- `src/core/ProjectJournal.cpp:439-443` — `clearJournal()` clears `m_undoCheckPoints` (`:442`) and `m_redoCheckPoints` (`:443`); those hold the `CheckPoint`s that own the closures (pushed at `src/core/ProjectJournal.cpp:323-326`), so the flatten step and its captured `Song*` are destroyed with the document.
- `src/core/ControlCommandsDocuments.cpp:222` records the same contract for callers: "The undo/redo stacks a project load clears (Song::clearProject -> clearJournal)."

**3. At shutdown the journal is deleted before the Song, so no closure can run against freed memory.**
- `src/core/Engine.cpp:129` `deleteHelper( &s_projectJournal );` runs before `src/core/Engine.cpp:131` `deleteHelper( &s_song );`. Undo/redo can only be driven through the journal (`control.undo`/`control.redo`, the GUI), which no longer exists after `:129`.

**4. The capture happens on the UI thread right after the document was verified current.**
- `src/core/RenderQueueBounce.cpp:258` — `validateBounceTarget(job, error)` runs before the edit is applied; it calls `targetStillMatches` (`src/core/ControlCommandsRenderBounce.cpp:162-169`), which refuses unless `song->documentIdentity() == context.documentIdentity` (captured at `:491`). `applyFlatten` therefore takes `Engine::getSong()` from a document that was checked in the same call, after the render finished.

**5. The one path that deliberately carries history across a load keeps the same Song.**
- `src/core/SongUndoSnapshot.cpp:117,129,143` — `Song::restoreUndoSnapshot` detaches the history (`:117`), calls `loadProject( path )` on `this` (`:129`), then `reattachHistory( std::move( history ) )` (`:143`). Same object, same ids (`trk-<n>` is persisted and taken back by `Track::loadTrack`; `src/core/ControlStructuralSupport.cpp:56-59`), so the reattached steps still act on the object they captured. `src/core/ProjectJournalSnapshots.cpp:196-223` moves the stacks unchanged.

**6. The finding's suggested fix would break a legitimate path.**
"Store document identity and refuse on mismatch" cannot work here: `Song::clearProject` mints a *new* identity at `src/core/Song.cpp:1768` for every load, while `Song::restoreUndoSnapshot` (`src/core/SongUndoSnapshot.cpp:117-143`) and the `project.new` rollback in `src/core/ControlCommandsDocuments.cpp:224,244` deliberately reattach the previous history across that load. An identity guard on the step would refuse a legitimate undo after every undo-snapshot restore, which is collateral damage the brief forbids. A "resolve the song lazily" rewrite would be behaviour-neutral (the lazy call returns the same pointer), so no test could distinguish it: it would pass with and without the change, which the procedure (step 4b) names as a wrong test.

**7. Siblings checked (same capture shape, same conclusion).**
- `src/core/ControlCommandsTrackFlatten.cpp:113` (`Song* song = Engine::getSong();`) used at `:126` in the `track.flatten` structural undo closure — the synchronous sibling of `applyFlatten`.
- `src/core/ControlCommandsDawProject.cpp:546` — `addStructuralUndoStep([song, before]() { restoreSession(song, before); }, ...)`.
- `src/core/ControlCommandsTrackRole.cpp:218` resolves `Engine::getSong()` at undo time instead; both shapes are safe for the same reason, so the two spellings do not indicate a defect in either.

## Test matrix (written before deciding; no product edit)

| Path | Coverage |
| --- | --- |
| Normal: flatten, one undo, one redo | `ControlBounceRenderTest::flattenReplacesTheTrackWithItsRenderAndUndoRestoresIt` (`tests/src/core/ControlBounceRenderTest.cpp:346`) — PASS (test-1.log) |
| Failure: render fails, nothing replaced | `flattenRefusesAndLeavesTheTrackWhenTheRenderFails` (`:380`) — PASS (test-1.log) |
| Failure: source makes no audio | `flattenRefusesATrackThatCarriesNoAudio` (`:401`) — PASS (test-1.log) |
| Exhaustion: job queue capacity, render-refusal paths | Not reached by this finding, which is about the closure's captured pointer; the family's queue and refusal cases ran in the same binary — PASS (test-1.log) |
| Reconfiguration: project replaced/reloaded while the bounce is queued | `ControlRenderJobTest::reloadingProjectDuringBounceRefusesStaleSession` (`tests/src/core/ControlRenderJobTest.cpp:420`) — drives a real `song->loadProject()` during a queued bounce; the job fails with "project was replaced or reloaded" and the output is left untouched. Run alone: 3 passed, 0 failed (test-3.log); in the family: 1/1 passed (test-2.log) |
| Audio-thread constraints | No product change; the closure runs only from `control.undo`/`control.redo` on the UI thread (invoked from the journal, `src/core/ProjectJournal.cpp:136-146`) |
| Supported platform | No new code, no new API. The two families built and ran on this Linux/Qt 6.12 configuration |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-57.r1/logs`

| Evidence | Command | Result |
| --- | --- | --- |
| Build the flatten family | `cmake --build build --target ControlBounceRenderTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | EXIT=0 (`[100%] Built target ControlBounceRenderTest`) |
| Run it | `ctest -R "^ControlBounceRenderTest$" --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, `100% tests passed out of 1` |
| Build the render-queue family | `cmake --build build --target ControlRenderJobTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | EXIT=0 (`[100%] Built target ControlRenderJobTest`) |
| Run it | `ctest -R "^ControlRenderJobTest$" --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, `100% tests passed out of 1` |
| Drive the finding's own scenario alone | `./ControlRenderJobTest reloadingProjectDuringBounceRefusesStaleSession > .../logs/test-3.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, `PASS : ControlRenderJobTest::reloadingProjectDuringBounceRefusesStaleSession()`, `Totals: 3 passed, 0 failed` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` (8 rows: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| Gates again, with the report present | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS`, 1 changed file |
| Completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-57 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit` (5 PASS rows, 5 ASK items answered below) |

No product file was changed, so procedure steps 4 (RED/GREEN) and 4b (reverse the patch) do not apply: there is no fix to revert and no patch to reverse. Nothing in this run claims a test that was not executed; every exit code above is copied from the log named beside it.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable: the verdict is FALSE-POSITIVE and no product file changed (`git status` was clean before the report commit; `git diff --name-only` over the branch names no `src/`, `include/` or `plugins/` file). I did not add a regression test because there is no defect it could catch: the captured pointer is the same singleton the lazy form would return (evidence 1 and 5), so any such test would pass before and after, which step 4b defines as a wrong test. The finding's scenario was instead driven at runtime by the repository's own `reloadingProjectDuringBounceRefusesStaleSession` (test-3.log, EXIT=0), which loads a project while a bounce is queued and shows the job refusing before any edit, and by the flatten undo/redo family (test-1.log, EXIT=0).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No test was added or changed. The two runs cited use the repository's existing tests unchanged; `reloadingProjectDuringBounceRefusesStaleSession` synchronises on the fake render child's pid file and the job's terminal state, not on sleeps I introduced (`tests/src/core/ControlRenderJobTest.cpp:420-448`).
3. **"The fix is at the cause and complete: every caller and sibling checked."** No fix was made, because there is no reachable defect to fix. The siblings of `applyFlatten` that capture a `Song*` in a structural step are listed in evidence 7 (`ControlCommandsTrackFlatten.cpp:113`, `ControlCommandsDawProject.cpp:546`), and `ControlCommandsTrackRole.cpp:218` shows the lazy variant; all three are consistent with a process-lifetime Song and none needs changing.
4. **"No collateral damage: old projects load as before, no new limit rejects a caller."** No product change, no new limit or check, so nothing can be rejected that was accepted before. `Song::loadProject`, `Song::clearProject` and the undo stack are untouched (branch diff over `src/core/Song*`, `src/core/ProjectJournal*`, `src/core/ControlCommands*` is empty). The gates and both test families pass (gates-1.log, test-1.log, test-2.log).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** Given in Evidence 1-6: `src/core/Engine.cpp:73` and `:131` (one allocation, one deletion), `include/Engine.h:71-73`, `src/core/Song.cpp:1768,1777,1934,2167` (replacement resets the object and clears the journal), `src/core/ProjectJournal.cpp:439-443` (the stacks, which own the closures, are cleared), `src/core/Engine.cpp:129` before `:131` (the journal does not outlive the Song), and `src/core/ControlCommandsRenderBounce.cpp:162-169` with `src/core/RenderQueueBounce.cpp:258` (the edit runs only after the document identity matched).

## Other findings

- Not fixed here, and not verified beyond reading: the queued `flatten` path (`src/core/ControlCommandsRenderBounce.cpp:232-266`) does not restore a source track's parent folder, while the synchronous `track.flatten` does through `landAudioTrackId(..., folderId)` (`src/core/ControlCommandsTrackFlatten.cpp:70,130`). A queued flatten of a track inside a folder therefore lands its audio track at the same list index but without the folder membership. This is a different behaviour from the one reported here and was left alone.

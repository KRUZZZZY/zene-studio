FIXED

cluster-1720: insert-bar and remove-bar are ONE undo step, not one per track. `Song::insertBar()` / `Song::removeBar()` took a journal checkpoint inside their per-track loop (`src/core/Song.cpp:1462-1487` at base `8e48d6bd35`, both carrying `// FIXME journal batch of tracks instead of each track individually`), so a bar operation across N nonempty tracks pushed N checkpoints, one Ctrl+Z reversed only the LAST track the loop touched, and every undo after it took back an older edit. Both functions now capture every affected track as ONE checkpoint before any of them moves.

## Decision and evidence

REAL. The code says what the finding says, and the measurement reproduces it.

| Evidence | What it shows |
| --- | --- |
| `git show 8e48d6bd35:src/core/Song.cpp` lines 1462-1472 / 1477-1487 | `Song::insertBar()` and `Song::removeBar()` call `track->addJournalCheckPoint()` **inside** the `for (Track* track : tracks())` loop, guarded only by `track->numOfClips() > 0`, with the batching FIXME above each call. |
| `src/core/ProjectJournal.cpp:136` (`ProjectJournal::undo()`) | One call pops exactly ONE `m_undoCheckPoints.pop()`, so N checkpoints cost N undos. |
| `include/ProjectJournal.h:133-144` | The journal already declares the two primitives: one object, and `addJournalCheckPoint(const QVector<JournallingObject*>&)` - "One undo step covering SEVERAL objects ... undo() pops ONE checkpoint, so N checkpoints cost N Ctrl+Z presses". The fix uses the second one; no new mechanism was invented. |
| `src/core/ProjectJournal.cpp:283-306` | The batch primitive captures every object before any restore and sums the measured bytes, so the step it pushes is a real, budgeted inverse. |
| RED run `004-test-red.log` (no product change) | `insertBarIsOneUndoStepForEveryTrack`: `Actual (depth()): 2`, `Expected 1`. `removeBarIsOneUndoStepForEveryTrack`: `Actual (depth()): 4`, `Expected 1` (four tracks held clips at that point in the file). That is the defect: two/four steps for one bar operation. |

The line numbers in the finding ("~1110") have moved; the functions are at `src/core/Song.cpp:1501` (`insertBar`) and `:1515` (`removeBar`) on this branch.

## Fix

`src/core/Song.cpp` only (no header, no control command, no save-format change):

* new file-local `checkpointTracksForBarEdit(const TrackContainer::TrackList&)` at `src/core/Song.cpp:1486` - asks `Engine::projectJournal()` for the journal, collects every track with `numOfClips() > 0 && isJournalling()`, and pushes them as ONE checkpoint through `ProjectJournal::addJournalCheckPoint(const QVector<JournallingObject*>&)`;
* `Song::insertBar()` (`:1501`) and `Song::removeBar()` (`:1515`) call it once, before their move loop, and no longer checkpoint per track.

Why this is the cause and not a symptom:

* the checkpoint is taken **before any track moves**, so what it restores is the state before the whole operation - for every track, not only the first one the loop happened to visit;
* the two guards of the old call are kept, so the step is taken for exactly the same tracks as before: `numOfClips() > 0` (nothing to put back otherwise) and `isJournalling()` (the per-track flag `JournallingObject::addJournalCheckPoint()` checked, e.g. a preset preview's own track). The journal refuses an empty list (`ProjectJournal.cpp:300`), so a bar operation on a project with no clips still leaves no step - the pre-fix count there was zero and stays zero;
* restoration goes through the same `captureState`/`restoreState`/`restoreStep` path (`ProjectJournal.cpp:65`, `:95`) that the per-track checkpoint used, and the batch restore captures every object's post-state before restoring any, which is what keeps redo faithful when one captured object contains another.

Callers and siblings checked (`grep` on the worktree for `insertBar` / `removeBar`):

| Path | Verdict |
| --- | --- |
| `src/gui/editors/SongEditor.cpp:429`, `:434` (Shift+Insert / Shift+Delete in `SongEditor::keyPressEvent`) | The GUI entry point; calls `Song::insertBar()` / `removeBar()`, so it gets the batched step. |
| `src/gui/editors/SongEditor.cpp:1049-1050` (`m_insertBarAction` / `m_removeBarAction` `triggered()` -> `SLOT(insertBar())` / `SLOT(removeBar())`) | The same two slots through the meta-object; that is the path the regression test drives. No other caller of either slot exists in the tree. |
| `src/core/Track.cpp:1300`, `:1320` (`Track::insertBar` / `Track::removeBar`) | The per-track clip mover; takes no checkpoint of its own, unchanged. |
| `src/core/PatternStore.cpp:114` (`PatternStore::removePattern`, the only other caller of `Track::removeBar`) | Pattern deletion, reached from `PatternTrack::~PatternTrack()` (`src/tracks/PatternTrack.cpp:94`); it takes no checkpoint at all, so it is not the "split into per-track steps" defect. Left alone - see Other findings. |
| `src/core/ArrangementEdits.cpp:267` (`checkpointRipple`), `src/core/BatchFreeze.cpp:133` (`freezeTargets`) | The same "checkpoint per track in a loop" shape elsewhere, but both are already folded into one step by their caller (`mergeCheckpointsFrom(mark)` at `ArrangementEdits.cpp:262`; the `topStepSerial()` + `mergeCheckpointsSince()` journal edit `BatchFreeze.cpp:143-148`). No change needed, and none made. |

## Regression test

`tests/src/core/UndoBoundsTest.cpp` (existing, registered fork test - the undo-step-count file; no new file, no CMake change):

* `insertBarIsOneUndoStepForEveryTrack()` (`:523`) and `removeBarIsOneUndoStepForEveryTrack()` (`:531`), both driven through the shared helper `barEditIsOneUndoStepForEveryTrack(bool insert, int fromBar, int toBar)` (`:478`). The file's coverage list gained item 9.
* The helper clears the journal after its setup, then calls the slot through `QMetaObject::invokeMethod(song, "insertBar"/"removeBar", Qt::DirectConnection)` - the meta-object path `SongEditor`'s two `QAction`s use, and the only way in because the slots are private (`include/Song.h:729-730`). It does not call a control command: this operation has none (`docs/specs/AGENT-SURFACE-INVENTORY.md:76-77` lists insert/remove bar as GUI-only).
* Determinism: no clocks, sleeps, threads or coalescing windows are involved. The play position is set explicitly (`setPlayPos(0, Song::PlayMode::Song)`), the caps are reset to the shipped values (`shipCaps()`), positions are read back through `arrangement.get_state` **by clip id** (a `Clip*` would dangle: undo restores the track's XML and re-creates its clips), and the numbers asserted are journal stack depths and ticks, not elapsed time.
* States it drives, in order - this is the `state-sequence` claim: (1) two tracks, one clip at bar 0 each, journal depth 0; (2) after `Song::insertBar()` both clips at bar 1 and depth **1**; (3) after one `ProjectJournal::undo()` both clips back at bar 0 and depth 0. The `removeBar` slot drives the same sequence from bar 2 -> bar 1 -> bar 2. Without the fix step (2) reads depth 2 (insert) and depth 4 (remove, more tracks had clips by then), and step (3) leaves the first track's clip at bar 1: the second undo the finding describes.

## Commands and exit codes

Run from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1720` (ctest and the test binary from `.../build/tests`). Logs are numbered files in `/home/kruzzzzy/.config/kads/zene/state/runs/1720.r1/logs/`; `fix.patch` there is the exact product diff used for the reversal.

| Step | Command | Result |
| --- | --- | --- |
| RED, before any product change: build the test | `cmake --build build --target UndoBoundsTest -j4` (`003-build-red.log`) | EXIT=0 |
| RED, before any product change: run it | `./UndoBoundsTest insertBarIsOneUndoStepForEveryTrack removeBarIsOneUndoStepForEveryTrack` (`004-test-red.log`) | EXIT=2 - `Actual (depth()) 2`, `Expected 1`; `Actual 4`, `Expected 1` |
| GREEN: build the fix and the shipped binary | `cmake --build build --target UndoBoundsTest zene -j4` (`006-build-green.log`) | EXIT=0 |
| GREEN: the same two slots | `./UndoBoundsTest insertBarIsOneUndoStepForEveryTrack removeBarIsOneUndoStepForEveryTrack` (`007-test-green.log`) | EXIT=0 - 4 passed, 0 failed |
| Family: build the other undo/journal tests | `cmake --build build --target ReversibilityUndoTest UndoHonestyTest UndoHonestyStateTest JournallingObjectRestoreTest ArrangementModesTest -j4` (`008-build-family.log`) | EXIT=0 |
| Family: run them | `ctest -R "^(UndoBoundsTest\|ReversibilityUndoTest\|UndoHonestyTest\|UndoHonestyStateTest\|JournallingObjectRestoreTest\|ArrangementModesTest)$" --output-on-failure` (`009-ctest-family.log`) | EXIT=0 - 6/6 passed (full `UndoBoundsTest`, every other slot included) |
| 4b: save the product diff | `git diff -- src/core/Song.cpp > .../logs/fix.patch` | EXIT=0, 70 lines |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | EXIT=0 |
| 4b: rebuild the reverted tree | `cmake --build build --target UndoBoundsTest -j4` (`010-build-reverted.log`) | EXIT=0 |
| 4b: RED proof | `./UndoBoundsTest insertBarIsOneUndoStepForEveryTrack removeBarIsOneUndoStepForEveryTrack` (`011-test-red-proof.log`) | **EXIT=2** - both slots fail, `Actual (depth()) 2`/`4`, `Expected 1` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | EXIT=0 |
| 4b: rebuild | `cmake --build build --target UndoBoundsTest zene -j4` (`012-build-regreen.log`) | EXIT=0 |
| 4b: GREEN proof | `./UndoBoundsTest insertBarIsOneUndoStepForEveryTrack removeBarIsOneUndoStepForEveryTrack` (`013-test-green-final.log`) | **EXIT=0** - 4 passed |
| 4b: family on the restored tree | `ctest -R "^(UndoBoundsTest\|ReversibilityUndoTest\|UndoHonestyTest\|UndoHonestyStateTest\|JournallingObjectRestoreTest\|ArrangementModesTest)$" --output-on-failure` (`014-ctest-family-final.log`) | EXIT=0 - 6/6 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1720` (`016-feature-check-final.log`) | EXIT=0 - `RESULT: PASS`, all eight rows PASS |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1720 1720` (`017-submit-check.log`) | EXIT=0 - `RESULT: PASS - submit`, five PASS rows, no FAIL; the five ASK items are answered below |

Earlier build logs `001-build-red.log` and `002-build-red.log` are test-authoring iterations, kept for honesty: 001 EXIT=2 (moc cannot parse a pointer-to-member parameter inside the `QObject` class), 002 EXIT=2 (`Song::insertBar` is private). Both were fixed in the test (a `bool insert` parameter and the meta-object call above), not in product code.

## Self-check

Answers to the five ASK items of `submit_check.py` for a non-feature unit.

1. **The regression test fails with the product change reverted and passes with it.** Yes, run both ways in this session. Reverted (`git apply -R fix.patch`, rebuild `010`): `011-test-red-proof.log` **EXIT=2**, `insertBarIsOneUndoStepForEveryTrack` `Actual (depth()) 2` vs `Expected 1`, `removeBarIsOneUndoStepForEveryTrack` `Actual 4` vs `Expected 1`. Restored (`git apply fix.patch`, rebuild `012`): `013-test-green-final.log` **EXIT=0**, 4 passed. The same failure was seen before any fix existed (`004-test-red.log`, EXIT=2).
2. **The test is deterministic.** No wall clock, sleeps, threads or races: it sets the play position itself, resets the undo caps to the shipped values, invokes the slot synchronously (`Qt::DirectConnection`), and asserts integer journal depths and clip ticks read back by id through `arrangement.get_state`. There is no coalescing window and no time-based seam to inject; nothing in the assertion depends on when the call happens.
3. **The fix is at the cause and complete; callers and siblings checked.** The cause was a checkpoint per track *inside* the loop; the loop now runs after one batch checkpoint (`src/core/Song.cpp:1504`, `:1518`). Both entry points (`SongEditor.cpp:429`, `:434` shortcuts; `SongEditor.cpp:1049-1050` the two actions) reach the fixed slots; there is no other caller in the tree. `Track::insertBar`/`removeBar` (the per-track movers) are unchanged, and the one unrelated caller of `Track::removeBar` (`PatternStore::removePattern`, pattern deletion) is not this defect - it takes no checkpoint of any kind. The two other "checkpoint per track in a loop" sites already merge into one step in their callers (`ArrangementEdits.cpp:262`, `BatchFreeze.cpp:143-148`) and were left untouched. No header changed, so nothing else needed rebuilding beyond `lmmsobjs`, `zene` and the test.
4. **No collateral damage.** The captured set is the same as before (`numOfClips() > 0 && isJournalling()`), and an operation with nothing to capture still leaves no step (the journal refuses an empty list). Nothing in the save/load path changed - the checkpoint serialises tracks through the same `Track::saveState`/`restoreState` as the per-track call, so saved projects are byte-for-byte unaffected, and no control command was added (the ControlCommandsSnapshot canary is untouched). Existing undo/journal tests all pass on the final tree (`014`, 6/6, full `UndoBoundsTest` included). One behaviour does change, as intended and as the finding asks: N steps become 1.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED. The evidence that the defect was real is in "Decision and evidence" above (base-commit code, `ProjectJournal` contract, and the measured RED run).

## Other findings

* `src/core/PatternStore.cpp:114-121` (`PatternStore::removePattern`, called from `PatternTrack::~PatternTrack()`) moves clips with `Track::removeBar()` without taking any journal checkpoint. It is pattern deletion, not a bar edit, and has no undo step at all - a different (pre-existing) gap, not this finding. Not touched.
* `Song::insertBar()` / `removeBar()` take the checkpoint even when the play position is past every clip, so a no-op bar operation still records one (previously N) step. Unchanged in kind by this fix; changing it would be a separate behaviour decision.

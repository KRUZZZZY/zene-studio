FIXED

# cluster new-p12-258: a cancelled undo-snapshot restore reported success

## Verdict

FIXED. `Song::loadProject()` had three outcomes and reported only two of them. A
**refused** file sets `m_loadRefusal`; an **accepted** one clears it; a load the loading
dialog's Cancel button stops - `TrackContainer::loadSettings()` names the tracks it never
reaches and `Song::loadingCancelled()` sets the flag - takes a third path that replaces the
document with a NEW project (`createNewProject()`) and records no refusal at all. So the
reason was empty and the session was not the snapshot's, and `restoreUndoSnapshot()` read
"no reason" as "restored". The load now answers with an explicit
`Song::LoadResult { Accepted, Refused, Cancelled }`, and the restore uses that answer
instead of inferring it from the absence of a refusal.

## (a) Evidence in the code

Read first, before any edit (the finding's `src/core/SongUndoSnapshot.cpp:107` has moved;
before this fix the expression sat at `:131`):

- **The lie (pre-fix):** `src/core/SongUndoSnapshot.cpp:131`
  `const bool restored = m_loadRefusal.isEmpty();` - the only thing that decided whether the
  snapshot was back.
- **The three exit points of the loader (pre-fix):**
  - `src/core/Song.cpp:2091` `m_loadRefusal.clear();` - every load starts with no reason.
  - `src/core/Song.cpp:2112` / `:2122` - the two ways a reason is set, both inside the
    `cantLoadProject` branch, which returns at `:2162` leaving the PREVIOUS project
    loaded.
  - `src/core/Song.cpp:2407-2412` (pre-fix numbering) - `if( isCancelled() ) { m_isCancelled
    = false; createNewProject(); return; }`: no reason is set and the document is now a new
    one. This is the outcome the finding describes, and it is reachable from the UI:
    `src/core/TrackContainer.cpp:210` calls `loadingCancelled()` from the Cancel button of
    the "Loading project..." dialog, and that dialog is raised for a restore too (it is
    guarded only by `!journalRestore && gui::getGUI() != nullptr && !lmms::isUnattendedRun()`).
  - `src/core/Song.cpp:2439-2444` (pre-fix numbering) - the accepted path.
- **Why the wrong test survived:** `loadingCancelled()` (`include/Song.h:559-563`) sets a
  flag that `Song::loadProject` itself clears in the cancel branch, so nothing observable
  after the load distinguished "cancelled" from "restored" except the empty string.
- **After the fix:** `include/Song.h:486-504` declares `enum class LoadResult` and
  `LoadResult loadProject(...)`; `src/core/Song.cpp:2086` defines it and returns
  `LoadResult::Refused` at `:2168`, `LoadResult::Cancelled` at `:2422` and
  `LoadResult::Accepted` at `:2453`. `src/core/SongUndoSnapshot.cpp:129-136` reads
  `const bool restored = loaded == LoadResult::Accepted;`.

## (b) Test matrix

| path | case | held by |
| --- | --- | --- |
| normal | a good snapshot restores and the state comes back | `aCancelledRestoreIsNotReportedAsASuccess` control half (`:449-450`), `undoingAV2ProjectKeepsItsContainerFormat`, `undoingALegacyProjectKeepsItsLegacyFormat` |
| failure (this bug) | a CANCELLED load answers "not restored", and the snapshot's state really is not there | `aCancelledRestoreIsNotReportedAsASuccess` (`:437-445`) |
| refusal | an unparseable document is refused and the document is untouched | `aRefusedUndoRestoreKeepsTheContainerFormat` |
| exhaustion | a document one byte over the cap, and a header advertising 4 GiB, are refused | `anUndoSnapshotExpandingPastTheCapIsRefused`, `anUndoSnapshotAdvertisingAHugeSizeIsRefused` |
| reconfiguration | a restore keeps the session's container format, file name, journal and id counter | `undoingAV2ProjectKeepsItsContainerFormat`, `undoingAProjectOpenRestoresTheDisplacedContainerFormat` |
| audio thread | none: `loadProject`, `restoreUndoSnapshot` and `loadingCancelled` are control/UI-thread only. The diff adds no allocation, lock, wait, I/O or log to any per-period function; the one call the diff touches inside `loadingCancelled` (`clearNewPlayHandles`) is unchanged | design (see Self-check 5) |
| platform | pure C++20 + Qt containers; no POSIX, Windows or macOS API, no Qt-6-only API (an enum and a return value) | builds here; hosted CI builds Qt 5 and MSVC from the same sources |

Prerequisites checked before editing: the test target exists
(`ProjectContainerSaveTest`, ctest #140), `Engine::init(true)` + `ControlRegistry::setReady(true)`
in its `initTestCase` make the capture/restore path runnable headless, and
`Song::loadingCancelled()` is public, so the cancel can be injected without a dialog.

## (c) Commands and exit codes, this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-258.r1/logs`. EXIT is the
last `EXIT=`/`BUILD_EXIT=`/`TEST_EXIT=` line of the named log.

- RED, test first, product untouched: `cmake --build build --target ProjectContainerSaveTest -j4`
  -> `build-1-red.log`, `EXIT=0`.
  `./ProjectContainerSaveTest aCancelledRestoreIsNotReportedAsASuccess` from `build/tests`
  -> `test-1-red-single.log`, `EXIT=1`:
  `FAIL!  : ... '!restored' returned FALSE. (a cancelled restore reported success)`, loc
  `ProjectContainerSaveTestParts1.h(440)`.
- GREEN build (the header change recompiles its dependents - 378 TUs):
  `cmake --build build --target zene ProjectContainerSaveTest -j4` -> `build-2-green.log`,
  `EXIT=0`.
- GREEN focused: same binary, same slot -> `test-2-green-single.log`, `EXIT=0`
  (`Totals: 3 passed, 0 failed`).
- Family: `ctest -R ProjectContainerSave --output-on-failure` from `build/tests` ->
  `test-3-green-family.log`, `EXIT=8`: `ProjectContainerSaveTest` **Passed**,
  `ProjectContainerSaveAsGuiTest` **Not Run** (binary not built yet). Honest state, fixed
  next, not hidden: `cmake --build build --target ProjectContainerSaveAsGuiTest -j4` ->
  `build-3-gui-family.log`, `EXIT=0`; rerun -> `test-4-green-family.log`, `EXIT=0`,
  `100% tests passed out of 2`.
- 4b, reversed product patch:
  `git diff -- include/Song.h src/core/SessionCheckpoint.cpp src/core/Song.cpp src/core/SongUndoSnapshot.cpp > logs/fix.patch`
  (157 lines) and `git apply -R logs/fix.patch` - both `EXIT=0` (`DIFF_EXIT=0`,
  `REVERSE_APPLY_EXIT=0`).
  `cmake --build build --target zene ProjectContainerSaveTest -j4` ->
  `build-4-reversed.log`, `BUILD_EXIT=0` (the reversed tree compiles; the red run is an
  assertion, not a build error). `./ProjectContainerSaveTest
  aCancelledRestoreIsNotReportedAsASuccess` -> `test-5-reversed.log`, `TEST_EXIT=1`, same
  assertion at `ProjectContainerSaveTestParts1.h(440)`.
- 4b, restored: `git apply logs/fix.patch` -> `build-5-restored.log` `RESTORE_EXIT=0`;
  `cmake --build build --target zene ProjectContainerSaveTest -j4` -> same log,
  `BUILD_EXIT=0`; the slot -> `test-6-restored.log`, `TEST_EXIT=0`. Family again ->
  `test-7-green-family-after-restore.log`, `EXIT=0` (`100% tests passed out of 2`).
- Neighbours of the changed reading (`ctest -R
  "ProjectOpenIntegrity|PartialLoad|ImportFilter|ControlProjectArchive|UndoHistoryPersistence|UndoHonestyState|SessionCheckpoint"`):
  `cmake --build` of those targets -> `build-6-neighbours.log` `BUILD_EXIT=0` and
  `build-7-archive.log` `BUILD_EXIT=0`; first run `test-9-neighbours.log` `EXIT=8` (only
  `ControlProjectArchiveTest` **Not Run** - binary not built), final run
  `test-10-neighbours.log` `EXIT=0`, `100% tests passed out of 8`.
- Gates: `python3 .../feature_check.py <worktree>` -> `gates-1.log`, `RESULT: PASS`,
  `EXIT=0` (all eight rows PASS; logs in `logs/feature-check/`). Re-run after the report was
  added -> `gates-2.log`.
- Final rebuild and re-run of the committed content (the last test edit was a comment, so the
  binary was rebuilt to keep the evidence honest): `cmake --build build --target zene
  ProjectContainerSaveTest -j4` -> `build-8-final.log`, `BUILD_EXIT=0`; the slot ->
  `test-11-green-final-single.log`, `TEST_EXIT=0`; `ctest -R ProjectContainerSave
  --output-on-failure` -> `test-12-green-final-family.log`, `EXIT=0`
  (`100% tests passed out of 2`).
- Pre-submit check: `submit_check.py <worktree> new-p12-258` -> `check-2.log` (final run
  after the commit), exit code in that log.

## (d) Registration

- `tests/upstream-modifications.txt`: two new entries, `include/Song.h` and
  `src/core/Song.cpp`, both naming `new-p12-258` and the reason (the explicit load result).
  The file still ends with a newline.
- `src/core/SongUndoSnapshot.cpp` and `src/core/SessionCheckpoint.cpp` are fork files
  already listed in `tests/fork-sources.txt` (`:2317`, `:3421`), so they need no ledger
  entry. No new product file and no new test file was added.
- No control command was added, removed or changed, so the
  `ControlCommandsSnapshot` canary is untouched (`tools/mcp-zene-control/zene_control/commands_snapshot.json`
  not in the diff).

## Self-check

1. **The regression test fails with the product change reverted and passes with it.**
   Reverted: `build-4-reversed.log` `BUILD_EXIT=0`, `test-5-reversed.log` `TEST_EXIT=1`
   (`FAIL! : ... '!restored' returned FALSE. (a cancelled restore reported success)`),
   `ProjectContainerSaveTestParts1.h(440)`. Restored: `build-5-restored.log`
   `RESTORE_EXIT=0` + `BUILD_EXIT=0`, `test-6-restored.log` `TEST_EXIT=0`. The same slot was
   also RED before the fix was written (`test-1-red-single.log`, `EXIT=1`) and GREEN after
   it (`test-2-green-single.log`, `EXIT=0`), so the test detects this defect and not the
   build state.
2. **Deterministic.** No wall-clock, sleeps or threads. The cancel is injected through the
   product's own seam: `song->loadingCancelled()` (`tests/src/core/ProjectContainerSaveTestParts1.h:437`),
   the exact call the dialog's Cancel button makes (`src/core/TrackContainer.cpp:210`); the
   test run creates no dialog, so nothing schedules or polls. The comparison is
   `stateOf()` (`ProjectContainerSaveTest.cpp:75-90`: tempo, track count, mixer channel
   count, master volume, each track's type/name/mute) taken before and after, and the
   snapshot is the test's own `captureUndoSnapshot()` of a session it built
   (`buildSession()`, `:94-105`: tempo 133 and three named sample tracks). No timing value is
   read.
3. **At the cause, every reader checked.** The cause is the loader's unreported third
   outcome, so the fix is there and not in the restore. Readers of the outcome:
   - `Song::restoreUndoSnapshot` (`src/core/SongUndoSnapshot.cpp:129-136`) - the bug; now
     uses `== LoadResult::Accepted`.
   - `Song::createNewProjectFromTemplate` (`src/core/Song.cpp:2018`, `:2032`) - used to test
     `!m_loadRefusal.isEmpty()`; now `loaded == LoadResult::Refused`, which is the same
     predicate for all three outcomes (only the refusal branch sets a reason), so its
     behaviour is unchanged: a cancelled template load still drains posted events and
     clears `modified`, which is what `createNewProject()` already did for it.
   - `control::loadProjectWithCheckpoint` (`src/core/SessionCheckpoint.cpp:273-275`) and
     `control::reloadProjectWithFileStep` (`:300-302`) - the project.open / revisions.restore
     siblings. They now name the refusal instead of testing the string, and keep treating a
     CANCELLED load as one that replaced the session, so the displaced session is still kept
     as the redo step (`pushLoadedSessionForRedo`). I deliberately did **not** turn a cancel
     into a command failure there: `project.open` would then lose the undo step that puts
     the displaced session back, and that is outside this bug.
   - Every other call site (all tests, `MainWindow::openProjectFile` via
     `loadProjectWithCheckpoint`) ignores the return value; the whole `zene` target,
     `lmmsobjs`, `zene_api` and the test binaries compile and link with the new return type
     (`build-2-green.log` `EXIT=0`).
4. **No collateral damage.** The three outcomes are unchanged in what they do - only the
   answer is new. Old projects: nothing in the reader or writer of a project document
   changed; a load still refuses exactly the same files (`m_loadRefusal` is still set and
   cleared in the same places). Saved data: no format, key or file changed. No limit or
   check was added, so no caller can newly hit one. A cancelled `project.open` keeps its
   behaviour on purpose (see item 3) and the neighbour sweep
   (`test-10-neighbours.log`, 8/8 `EXIT=0`) covers the open/partial-load/import/archive/
   session-checkpoint/undo surfaces.
5. **Realtime.** Nothing was added to an audio-path function. The changed code is
   `Song::loadProject`'s return value, `Song::restoreUndoSnapshot`'s post-load comparison and
   two `SessionCheckpoint` comparisons - all control/UI-thread load paths that already
   allocate (the load builds the whole project). `loadingCancelled()`'s body is untouched;
   its `Engine::audioEngine()->clearNewPlayHandles()` is unchanged and is not in the diff.
   No undo step was added or removed: the restore is still the one step the journal already
   pushed, and `LoadedSession` handling is untouched.
6. **Verdict evidence.** FIXED, backed by the RED/GREEN exits above and by the code
   references in (a). The ALREADY-FIXED / FALSE-POSITIVE question does not apply.
7. **Reconfiguration path.** The fix does not touch the container format, the file name, the
   journal or the id counter a restore keeps; the two container-format restore tests and
   `undoingAProjectOpenRestoresTheDisplacedContainerFormat` still pass in
   `test-4-green-family.log` / `test-10-neighbours.log`.

## Other findings

- `Song::loadProject` is a ~370-line function with the CCN baseline 42
  (`tests/complexity-baseline-all.tsv:22`). Returning a value does not add a branch, but the
  function is the reason this defect was invisible: the cancel branch returns from the middle
  of a very long function. Extracting the three outcomes into named helpers would be a
  follow-up of its own, not part of this fix.
- `createNewProjectFromTemplate` clears the file name (`src/core/Song.cpp:2021-2022`) before
  it looks at the load's answer, so a REFUSED template load still clears the session's file
  name. Out of scope here (pre-existing, unrelated to the cancelled-restore report).
- `Song::loadProject`'s cancellation path replaces the document with a default project and
  says so only through the GUI float "Project loading was cancelled"
  (`src/core/TrackContainer.cpp:205-208`); an agent-driven `project.open` that is cancelled
  mid-load still answers `ok` with the default project. That is the same conflation in a
  sibling path; changing it would drop the redo step that currently rescues the displaced
  session, so it needs its own design decision.

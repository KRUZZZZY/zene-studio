FIXED

# cluster new-p16-77: a failed import can leave partial changes in the project

## Verdict: REAL, fixed

`ImportFilter::tryImportFile()` (`src/core/ImportFilter.cpp`, the loop after the
journalling guard) offered the file to each import filter in turn against the live
containers, with the project journal paused. Nothing took back what a filter had already
built when it then returned false or threw, so those tracks stayed in the project with
no undo record. Meanwhile `project.import` reported a refusal
(`src/core/ControlCommandsProjectLifecycle.cpp:409-412`), and `ImportFilter::import()`
showed "Couldn't import file".

The bug can be reached through a filter that ships with the product:
- `plugins/HydrogenImport/HydrogenImport.cpp:221-222` creates an instrument track in
  `Engine::patternStore()` for each instrument's first layer. It can still return false
  afterwards: at `:197` (a later instrument carries a `<filename>` node) and at `:330`
  (no `<pattern>` in the song).
- The tracks go into the pattern store, not into the `tc` that the caller passed. A
  rollback that covers only `tc` would miss them.
- Any filter that throws after it creates a track leaks that track the same way.
  `tests/src/core/ThrowingImportFilterPlugin.cpp` is the fixture for that path.

## Fix

In `src/core/ImportFilter.cpp`, a file-local `ImportAttemptTracks` records the track list of
each container a filter writes to before each attempt: `tc`, `Engine::getSong()` and
`Engine::patternStore()`, deduplicated. When the attempt returns false or throws, it
deletes every track that was not there before, newest first, and then the exception is
rethrown unchanged.
- It deletes the way the product does, as in `TrackContainerView::deleteTrackView`
  (`src/gui/editors/TrackContainerView.cpp:454-465`): `requestChangeInModel()`, `delete`,
  `doneChangeInModel()`. A track view closes itself from `Track::destroyedTrack()`.
- The container is read again after each delete, so no stale pointer is followed.
- The removal also takes back the pattern track the song gains when the pattern store's
  first track arrives. The test observed this: on an empty song, one import added two
  song tracks.
- It runs on the main thread, inside the journalling-off guard, so it writes no journal
  entries. Nothing on the audio thread changed.
- A successful import is untouched, and the loop still stops at the first filter that
  accepts the file.
- The header is unchanged.
- All entry points share this one function, so all of them get the fix:
  - `ImportFilter::import()` (`src/core/main.cpp:1850`, `src/gui/FileBrowser.cpp:1004`,
    `src/gui/editors/TrackContainerView.cpp:612`)
  - `project.import` (`ControlCommandsProjectLifecycle.cpp:409`)

Scope limit: the rollback covers tracks a failed filter added, which is everything the two
shipped filters create before they fail. A third-party filter that changes models on
objects that already existed (for example the song tempo) before it fails is not
restored; only a full project snapshot could do that.

Registration: `tests/upstream-modifications.txt` has a new line for `src/core/ImportFilter.cpp`.
The changed test files are already registered.

## Regression test

`tests/src/core/ImportFilterTest.cpp`, driven by the fixture plugin
`tests/src/core/ThrowingImportFilterPlugin.cpp`. The fixture now creates an automation
track in `tc` and one in `Engine::patternStore()` before it acts on the file name:
- `fail-after-track` returns false.
- `throw-on-import` throws, as before.
- `succeed-with-track` returns true.

The test slots:
- `aFailedImportLeavesNoTracksBehind`: the import returns false, the song and pattern
  store track counts are unchanged, and journalling is back on.
- `aThrowingImportLeavesNoTracksBehind`: `std::runtime_error` escapes, both counts are
  unchanged, and journalling is back on.
- `aSuccessfulImportKeepsItsTracks`: the importer's song automation track and its one
  pattern store track are kept (no collateral rollback on success).
- `anImporterExceptionRestoresJournalling` is unchanged.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-77.r1/logs)

RED, the test before the fix:
- `cmake --build build --target ImportFilterTest throwing_import_filter_test_plugin -j4 > logs/01-build-red.log 2>&1`: EXIT=0
- `cd build/tests && ctest -R ImportFilterTest --output-on-failure > logs/02-test-red.log 2>&1`: EXIT=8
  - `FAIL! aFailedImportLeavesNoTracksBehind()`: Actual 3, Expected 2, at `ImportFilterTest.cpp(86)`
  - `FAIL! aThrowingImportLeavesNoTracksBehind()`: Actual 4, Expected 3
  - Totals: 5 passed, 2 failed

GREEN, first attempt:
- `cmake --build build --target zene ImportFilterTest throwing_import_filter_test_plugin -j4 > logs/03-build-green.log 2>&1`: EXIT=0
- `ctest -R ImportFilter --output-on-failure > logs/04-test-green.log 2>&1`: EXIT=8
  - `aSuccessfulImportKeepsItsTracks` failed: songAfter was 2, expected 1. The test, not the
    fix, was wrong: it expected exactly +1 song track, but the song also gains a pattern
    track when the pattern store's first track arrives.
  - I rewrote that test to check the added tracks by type and by count in the pattern
    store. Logs 05-08 are the 4b run on the old test and are superseded.

GREEN with the corrected test, and step 4b:
- `cmake --build build --target zene ImportFilterTest throwing_import_filter_test_plugin -j4 > logs/09-build-green.log 2>&1`: EXIT=0
- `cd build/tests && ctest -R ImportFilter --output-on-failure > logs/10-test-green.log 2>&1`: EXIT=0 (100% tests passed out of 1)
- `git diff -- src/core/ImportFilter.cpp > logs/fix.patch && git apply -R logs/fix.patch`: EXIT=0
- `cmake --build build --target zene ImportFilterTest throwing_import_filter_test_plugin -j4 > logs/11-build-reverted.log 2>&1`: EXIT=0
- `cd build/tests && ctest -R ImportFilterTest --output-on-failure > logs/12-test-reverted.log 2>&1`: EXIT=8
  - `aFailedImportLeavesNoTracksBehind` failed: Actual 3, Expected 2, at `ImportFilterTest.cpp(88)`
  - `aThrowingImportLeavesNoTracksBehind` failed: Actual 4, Expected 3, at `ImportFilterTest.cpp(102)`
  - Totals: 5 passed, 2 failed
- `git apply logs/fix.patch`: EXIT=0
- `cmake --build build --target zene ImportFilterTest throwing_import_filter_test_plugin -j4 > logs/13-build-reapplied.log 2>&1`: EXIT=0
- `cd build/tests && ctest -R ImportFilterTest --output-on-failure > logs/14-test-reapplied.log 2>&1`: EXIT=0 (100% tests passed out of 1)

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/15-feature-check.log 2>&1`: EXIT=0
  - PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
    no-tautology, doc-figures
  - PASS complexity and file-length: no new item in the changed files
  - RESULT: PASS

Concurrency: the new code runs only on the main thread, the import path. It deletes
tracks under `requestChangeInModel()`, as the product's own track delete does. Local TSan
does not run on this machine, so this rests on the design, not on a TSan run.

Delegation: Sonnet wrote the fixture branches and the three new test slots and ran the RED
build and test (logs 01-02). Haiku ran the GREEN build and test and the 4b
reverse/rebuild/reapply sequence twice (logs 03-08, then 09-14). I made the diagnosis,
wrote the product fix, corrected the success-path test, ran the gates and wrote the report.
DeepSeek was not used.

## Other findings (not fixed here)

- `plugins/HydrogenImport/HydrogenImport.cpp:314`: `s->tracks().at(i)` uses
  `pattern_id[patId] + song_num_tracks`. A `<patternID>` that names no parsed pattern
  defaults to 0 and can index past the song's tracks. Unverified by a test.
- `plugins/MidiImport/MidiImport.cpp:272`: `readSMF()` builds its `QProgressDialog` with
  `gui::getGUI()->mainWindow()` and does not check for a null GUI. A headless
  `--import`/`project.import` of a MIDI file may dereference null. Unverified by a test.

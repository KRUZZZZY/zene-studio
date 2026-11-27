FIXED

# cluster new-p16-243: a take group could load with an unusable active lane

## Verdict: REAL

`TakeLaneModel::loadTakeGroup` (`src/core/TakeLanePersistence.cpp:196-209`) accepts any non-negative `active` lane. `synchronizeTakePlayback` (`src/core/TakeLane.cpp:271`, called from `src/core/Track.cpp:1058` and `src/core/Song.cpp:2853`) then published `activeTakeLane(groupId)` to every clip unchanged. With `active="999"` and clips on lanes 0/1, no clip matched the active lane, so the whole group was gated silent.

## Fix

`TakeLaneModel::synchronizeTakePlayback` (`src/core/TakeLane.cpp`, declaration `include/TakeLane.h:204`) now reconciles each loaded selection before publishing. If no clip of the group is on the selected lane, it falls back to the group's newest take (`newestTakeLane`, the same rule `removeTakeClip` uses) and clears `userChosen`, because that choice named a take that does not exist. A group with no clips at all is left untouched, and a valid selection (including its user flag) is unchanged. The function is no longer `const` because it now repairs the selection; both callers hold a non-const model. It takes `changeLockForEdit()` like the other mutators, on the main thread only. Nothing in the audio thread changed, and no control command was added.

`loadTakeGroup` is deliberately unchanged: the existing test `zeroIdTakeGroupLoadsFromSavedState` loads a group before any clips are present and expects the raw value, so the reconciliation belongs at synchronisation, where clips are known (this is also what the finding proposes).

## Regression tests (`tests/src/core/TakeLaneTest.cpp`)
- `loadedGroupWithAbsentActiveLaneFallsBackToAnExistingTake` (fails without the fix, passes with it)
- `loadedGroupWithAPresentActiveLaneIsKept` (guards against collateral change: lane and user flag kept)

State sequence driven by the first test: load group `active=999,user=1` -> `synchronizeTakePlayback` -> group active lane 1 (newest clip's lane), `userChoseTake` false, both clips' `activeTakeLane()` == 1.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-243.r2/logs)
- RED: `git diff -- include/TakeLane.h src/core/TakeLane.cpp > fix.patch`, `git apply -R fix.patch` (EXIT=0), `cmake --build build --target TakeLaneTest -j4 > build-red.log` (EXIT=0), `cd build/tests && ctest -R "^TakeLaneTest$" --output-on-failure > test-red.log` **EXIT=8**: 16 passed, 1 failed: `loadedGroupWithAbsentActiveLaneFallsBackToAnExistingTake` (Actual lane 999, Expected 1, TakeLaneTest.cpp:270).
- GREEN: `git apply fix.patch` (EXIT=0), `cmake --build build --target zene -j4 > build-green-zene.log` (EXIT=0), `--target TakeLaneTest > build-green.log` (EXIT=0), `ctest -R "^TakeLaneTest$" > test-green.log` **EXIT=0** (1/1 passed).
- Header changed, so dependents were rebuilt by name (`build-dep-<T>.log`, all EXIT=0): TakeLaneCompTest LanesUpconvertTest ScenesUpconvertTest MidiTakeRecordTest ClipConsolidateTest RangeEditsTest RecordToolsTest RecordingPassTest RecordingRealtimeTest TakeLaneCompPlaybackTest AudioResamplerRatioTest TrackViewDeferredLifetimeTest. `ctest -R "<those>" > test-dep.log` EXIT=8: 14 of 16 passed. `RecordToolsTest::theRemainingRecordTime` fails ("cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio'", a machine path; same on rerun) and `RecordToolsNoEngineTest` was not built (not run). Neither touches take groups; I did not run them on the unfixed tree, so "unrelated" rests on that assertion text.
- Full unqualified `cmake --build build` is refused by the build guard (EXIT=97), so only named targets were built.

## Gates
`python3 .../feature_check.py <worktree> > gates-1.log` **EXIT=1**: the script crashed before printing a table. Its baseline step runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the bunny-guard refuses that command ("not allowed in a Bunny lane"). I did not work around it, so the PASS/FAIL table is **unverified**. By hand: the new code adds no function (only a loop inside an existing one, CCN about 5), no new file, and `src/core/TakeLane.cpp` is already listed in `tests/fork-sources.txt:2267` and `tests/upstream-modifications.txt:2581`.

## Other findings
- `RecordToolsTest::theRemainingRecordTime` depends on a hard-coded `~/Documents/Zene Studio` path existing.

Delegation: Haiku built and ran every build/ctest (red/green proof, dependent targets); I wrote the test, the fix and this report.

## Self-check
- **Red/green:** with `fix.patch` (include/TakeLane.h, src/core/TakeLane.cpp) reverted, `ctest -R "^TakeLaneTest$"` EXIT=8 (`test-red.log`: 16 passed, 1 failed, `loadedGroupWithAbsentActiveLaneFallsBackToAnExistingTake`, Actual 999, Expected 1). With it applied, EXIT=0 (`test-green.log`).
- **Deterministic:** the test uses only injected values: clip lane indices set directly (0 and 1), a hand-built `<z:takegroup active="999" user="1">` element, and an explicit `synchronizeTakePlayback()` call. No timers, sleeps, threads or audio engine callbacks; clip ids come from the allocator and the "newest" rule compares them, so the expected lane is the second-created clip's.
- **Complete at the cause:** `synchronizeTakePlayback` has exactly two callers, `src/core/Track.cpp:1058` (track load) and `src/core/Song.cpp:2853` (project `<z:lanes>` section); both pass the live clip list and hold non-const models, so both get the reconciliation. The sibling mutators already guard the same invariant: `recordTake` (TakeLane.cpp:219) requires a take on the lane, `selectTake` goes through `canSelectTake`, `removeTakeClip` falls back to the newest take. Loading was the one path that skipped it. The fallback reuses `newestTakeLane`/`containsTake`.
- **No collateral damage:** a selection whose lane has a take is untouched (`loadedGroupWithAPresentActiveLaneIsKept`, user flag included). A group with no clips is untouched, and `loadTakeGroup` is unchanged, so `zeroIdTakeGroupLoadsFromSavedState` still passes. Only files whose group named an absent lane (the broken case) change behaviour. No limit or check was added that other callers could exceed. Dependent tests (TakeLaneCompTest, MidiTakeRecordTest, RecordingPassTest, etc.) pass; see above for the two that did not run or fail for unrelated reasons.
- **Realtime/undo/commands:** the change runs on the main thread under `changeLockForEdit()` like the other mutators; no audio-thread code, no new command. Reasoned, not TSan-tested (TSan does not run on this box).
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE:** n/a.
- **Gates: unresolved.** `feature_check.py` exits 1 because its baseline checkout is refused by the bunny-guard (see Gates); `submit_check.py` reports the same FAIL (`submit-1.log`). I could not obtain the table and did not bypass the guard.

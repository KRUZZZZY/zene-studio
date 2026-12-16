FIXED

# new-p20-40: Undoing a grouped track deletion could restore a folder with stale routing

## Verdict and evidence

REAL, fixed. The finding is accurate on this branch:

- The single-track undo in `journalTrackRemoval()` already repaired a restored
  routing folder: it cleared the saved mixer-channel index
  (`folder->setMixerChannel(-1)`) and called `folder->ensureRoutingChannel(&error)`
  so the folder took a fresh channel instead of adopting whichever strip had
  slid into its old index (pre-fix `src/core/ControlStructuralSupport.cpp:286-293`).
- The grouped undo in `restoreGroup()` (pre-fix `src/core/ControlStructuralSupport.cpp:330-340`)
  restored each member with `restoreTrackFromXml()` and did only the move and
  the session-cell restore - no routing repair. A routing folder deleted
  together with its child automation lanes (the `journalTrackRemovalWithLanes`
  path, `src/core/ControlStructuralSupport.cpp:353-374` pre-fix) therefore came
  back with its saved `mixch` verbatim, pointing at another strip's channel.
- `restoreTrackFromXml` has exactly two callers in the file (searched
  2026-12-10): the single-track undo above and `restoreGroup`. Both now call
  the one shared repair.

## Fix

`src/core/ControlStructuralSupport.cpp`:

- New helper `repairRestoredFolderRouting(Track*)` at lines 178-186: for a
  `TrackFolder`, clear the saved index with `setMixerChannel(-1)` and call
  `ensureRoutingChannel(&error)` - byte-for-byte the repair the single-track
  path already applied.
- `journalTrackRemoval()`'s undo now calls the helper (line 306) instead of
  its inline copy; behaviour unchanged.
- `restoreGroup()` now calls the helper for every restored member (line 352),
  before the session-cell restore, mirroring the single-track order
  (move, repair, cells).

No header change, no new control command, no audio-thread change: the repair
runs only inside undo lambdas on the control/UI thread, exactly where the
single-track repair already ran (`ensureRoutingChannel` may create a mixer
channel; that allocation was already on this path for single deletes).
Non-folder members are untouched (`dynamic_cast` no-ops). Project load/save
paths are untouched, so old projects load exactly as before. Redo
(`removeGroup`) is unchanged: it removes by stable id, and `~TrackFolder`
releases the fresh channel the repaired folder owns.

Sibling paths checked: `Track::clone()` and drag-and-drop copies of a routing
folder already refuse to claim the original's channel (held by
`TrackFolderTest::aClonedRoutingFolderClaimsNoChannelOfTheOriginal` and
`aCtrlDragCopyOfARoutingFolderClaimsNoChannelOfTheOriginal`, both green in the
family run below). The project-LOAD adoption of a saved `mixch` is a separate,
already-documented behaviour (`docs/bunny-fixes-2026-10-05/docmodel/batch-11.md`)
and is not changed by this fix.

## Regression test

`tests/src/core/TrackFolderTest.cpp`,
`TrackFolderTest::undoingAGroupedFolderDeleteDoesNotAdoptTheStripThatSlidIntoItsIndex`
(after the single-track sibling `undoingAFolderDeleteDoesNotAdoptTheStripThatSlidIntoItsIndex`):

1. Routing folder with a child track; routing on; a second strip created
   directly above the folder's channel and named `k-grouped-other-strip`.
2. A child automation lane following the folder (what takes `track.remove`
   down the grouped path; asserts `lanes_removed == 1`).
3. `track.remove` the folder: the other strip slides into the folder's old
   index (asserted by name).
4. `control.undo`: folder is back, routing, same id, its channel is NOT the
   former folder channel, the other strip keeps its name, the folder's fresh
   channel is named for the folder, and the lane is back following the folder.
5. `control.redo` removes the group again (other strip intact), and a second
   `control.undo` restores it again on a fresh channel - the repair is applied
   on every grouped restore, not just the first.

Deterministic: no timers, sleeps, threads or event-loop waits; all channel
indices are read back from the mixer and compared by name/index on the main
thread.

## Commands and EXIT codes (logs in
/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-40.r1/logs)

RED (test written before the fix):

- `cmake --build build --target TrackFolderTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$?` -> EXIT=2
  (a compile error in the new test itself: `.arg()` on a string literal;
  fixed in the test, then rebuilt - recorded here rather than hidden)
- `cmake --build build --target TrackFolderTest -j4 > .../logs/build-2-red.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R TrackFolderTest --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=8
  `FAIL! TrackFolderTest::undoingAGroupedFolderDeleteDoesNotAdoptTheStripThatSlidIntoItsIndex() 'restored->mixerChannel() != folderChannel' returned FALSE. (the grouped restore adopted the strip that slid into the folder's old index (restored channel 4, former folder channel 4))` - Totals: 44 passed, 1 failed.

GREEN:

- `cmake --build build --target TrackFolderTest -j4 > .../logs/build-3-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R TrackFolderTest --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0 (100% tests passed)
- Sibling family: `cmake --build build --target AutomationLaneChildrenTest -j4 > .../logs/build-5-lanes.log 2>&1; echo EXIT=$?` -> EXIT=0
  (an earlier attempt, logs/build-4-lanes.log EXIT=1 and logs/test-3-lanes.log EXIT=8,
  ran `cmake --build build` from build/tests by mistake - wrong directory, discarded)
- `ctest -R AutomationLaneChildrenTest --output-on-failure > .../logs/test-4-lanes.log 2>&1; echo EXIT=$?` -> EXIT=0 (100% tests passed)
- `cmake --build build --target zene -j4 > .../logs/build-8-zene.log 2>&1; echo EXIT=$?` -> EXIT=0

Proof the test catches the bug (procedure 4b):

- `git diff -- src/core/ControlStructuralSupport.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- rebuild (logs/build-6-reverted.log) -> EXIT=0; `ctest -R TrackFolderTest` (logs/test-5-reverted.log) -> EXIT=8, same single FAIL (restored channel 4, former folder channel 4); Totals: 44 passed, 1 failed.
- `git apply .../logs/fix.patch; echo EXIT=$?` -> EXIT=0; rebuild (logs/build-7-green2.log) -> EXIT=0; `ctest -R TrackFolderTest` (logs/test-6-green2.log) -> EXIT=0.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS (all rows PASS, complexity/file-length "no new item in your files")
- After adding the registration lines to `tests/upstream-modifications.txt`:
  same command, logs/gate-2.log -> EXIT=0, RESULT: PASS.

## Test matrix

- Normal path: grouped delete + undo restores folder and lane, folder on a
  fresh channel named for it (new test, step 4).
- Failure/stale path: another strip in the folder's old index stays untouched
  and is not adopted (new test, steps 3-4) - this is the RED failure.
- Reconfiguration path: redo + second undo re-applies the repair (new test, step 5).
- Lane ownership through the grouped restore (new test, step 4; also the
  sibling `AutomationLaneChildrenTest` family, green above).
- Single-track path unchanged: `undoingARoutingFolderDeleteRestoresItsChannel`
  and `undoingAFolderDeleteDoesNotAdoptTheStripThatSlidIntoItsIndex` in the
  same family run, green.
- Audio-thread constraints: no new code on any per-period path; the only new
  call is inside the existing control-thread undo lambda, reusing the repair
  the single-track undo already performed there. Local TSan was not run (not
  available on this box); the change introduces no shared state - it reads the
  just-restored track pointer inside the same undo callback that created it.
- Supported-platform build: `zene` and both test targets build clean on this
  Linux/Qt6 box (logs above); no new API, no header change, so Qt5/MSVC
  exposure is unchanged from the code it mirrors.

## Registration

- `src/core/ControlStructuralSupport.cpp` is already in `tests/fork-sources.txt`
  and has entries in `tests/upstream-modifications.txt`; this change appends a
  `cluster new-p20-40` reason line for it and for the test file (both at the
  end of `tests/upstream-modifications.txt`, tab-separated, file still ends
  with a newline). Gate re-run after that: logs/gate-2.log EXIT=0.

## Other findings

- Pre-existing, documented, out of scope: a grouped/single folder restore does
  not re-link the folder's member tracks (membership is derived state the
  folder's own XML cannot carry), and a project LOAD whose saved `mixch` names
  a strip the mixer no longer has adopts it - both noted in
  `docs/bunny-fixes-2026-10-05/docmodel/batch-11.md`. Not touched here.

## Self-check

Completion check (`submit_check.py ... new-p20-40`, logs/submit-check-1.log):
RESULT: PASS - submit, no FAIL. Its ASK items, answered with evidence:

- The regression test FAILS with the product change reverted and PASSES with
  it: reverted via `git apply -R fix.patch` (EXIT=0), rebuild EXIT=0,
  `ctest -R TrackFolderTest` EXIT=8 with the single FAIL
  `undoingAGroupedFolderDeleteDoesNotAdoptTheStripThatSlidIntoItsIndex`
  (restored channel 4 == former folder channel 4; logs/test-5-reverted.log,
  Totals 44 passed / 1 failed). Re-applied (`git apply fix.patch` EXIT=0),
  rebuild EXIT=0, same ctest EXIT=0 (logs/test-6-green2.log). The pre-fix RED
  run (logs/test-1-red.log, EXIT=8, same FAIL) predates the fix entirely.
- Deterministic: yes. The test drives the registry commands
  (`track.remove`, `control.undo`, `control.redo`) synchronously on the main
  thread and reads mixer indices and channel names directly; no wall-clock
  timing, sleeps, timers, threads or event-loop waits. No seam was needed -
  the interleaving (delete, other strip slides into the index, undo) is
  established by sequential API calls in the test body.
- At the cause and complete: `restoreTrackFromXml` has exactly two callers
  (search evidence in the Verdict section) - the single-track undo and
  `restoreGroup`; both now call `repairRestoredFolderRouting()`
  (ControlStructuralSupport.cpp:178-186, called at :306 and :352). The other
  folder-creation paths (clone, drag-and-drop copy) already refuse to claim
  the original's channel and are held by their existing tests in the same
  green family run. Redo (`removeGroup`) needs no repair: it deletes by id
  and `~TrackFolder` releases the fresh channel.
- No collateral damage: no saved-data or load-path change (project load is
  untouched, including its documented `mixch` adoption), no limit or check
  added (the helper is a no-op for non-folder tracks), and the single-track
  undo keeps its exact previous behaviour (same two calls, now factored).
  `TrackFolderTest` (45 slots) and `AutomationLaneChildrenTest` both pass;
  `zene` builds (logs/build-8-zene.log EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable - verdict is FIXED on a
  REAL bug reproduced RED before the fix.


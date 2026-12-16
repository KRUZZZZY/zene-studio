ALREADY-FIXED

# Cluster new-p15-225: pending zero-delay callback can read a destroyed track

## Verdict
ALREADY-FIXED. The constructor's zero-delay callback in `TrackView` already
guards the track lifetime by pointer comparison against the container's live
track list before dereferencing `m_track`. No product code changed in this
job; the only change is a regression test for this specific callback in the
existing deferred-lifetime suite, plus this report.

## Evidence (file:line, read this session)
- `src/gui/tracks/TrackView.cpp:216-224` - `QTimer::singleShot(0, this, [this]{ ... })`
  now reads, before any dereference of the track:
  `const auto& live = m_trackContainerView->model()->tracks();`
  `if (m_track == nullptr || std::find(live.begin(), live.end(), m_track) == live.end()) { return; }`
  followed by `updateFolderIndent(); applySpacer();`. Lines 218-219 comment
  that the pointer is compared, never dereferenced, because it may name a
  freed Track; lines 210-215 name this bug (document replacement deletes the
  track while the callback is queued; measured SIGSEGV in
  `updateFolderIndent`).
- `src/gui/tracks/TrackView.cpp:158,161,368-372` -
  `setAttribute(Qt::WA_DeleteOnClose, true)`, `connect(m_track, SIGNAL(destroyedTrack()), this, SLOT(close()))`,
  and `close()` calling `m_trackContainerView->removeTrackView(this)` then
  `QWidget::close()`: a dead track's view leaves `m_trackViews` synchronously
  and is deferred-deleted; the single-shot bound to `this` (line 216) is
  cancelled when the view dies.
- `src/gui/tracks/TrackView.cpp:259,318,330` - the dereferences the guard
  protects: `updateFolderIndent()` reads `getTrack()->parentFolder()`,
  `spacerPixels()` reads `m_track->id()`, `applySpacer()` reads
  `m_track->getHeight()`.
- `model()` cannot be null when the callback runs:
  `include/TrackContainerView.h:119-122` returns `m_tc`;
  `src/gui/editors/TrackContainerView.cpp:96` is its only assignment
  (`m_tc(_tc)`) and line 103 immediately dereferences it (`m_tc->setHook(this)`),
  so a successfully constructed container view has a non-null `m_tc`, and
  nothing in the class reassigns it. The callback additionally only runs
  while the view (`this`) is alive, because the timer is bound to it.
- Fix already on this branch: `git merge-base --is-ancestor b9b2013e98 HEAD`
  gave `ANCESTOR_EXIT=0` (logs/evidence-1.log). Commit
  `b9b2013e98ce11bff20c52b85f5e841c3b0c4f52` ("feat(L12): ... (Q050-317.1)")
  is the commit that added this live-list guard and its comment.
- Siblings checked, unchanged and consistent:
  `src/gui/editors/TrackContainerView.cpp:446-447` `realignTracks()` calls
  `updateFolderIndent()`/`applySpacer()` on views still in `m_trackViews`; a
  dead track's view is removed synchronously by the `destroyedTrack()` ->
  `close()` -> `removeTrackView()` path above, before any later realign.
  `src/gui/tracks/TrackView.cpp:382-389` `modelChanged()` assigns
  `m_track = castModel<Track>()` from the live model in the same call before
  `applySpacer()`. `src/gui/tracks/TrackView.cpp:165-178` the `clipAdded`
  queued callback uses the analogous QPointer + membership guard. No
  sibling was changed, so no double-delete or behaviour change was introduced
  (the existing `aTrackDeletedWhileItsRemovalIsScheduledIsRemovedOnce` case in
  the same suite still passes, see test-4.log).

## Regression test added
`tests/src/gui/TrackViewDeferredLifetimeTest.cpp:214-225`
`aZeroDelayCallbackAfterTheTrackDiesDoesNotReadIt`: create a track, call only
`QCoreApplication::sendPostedEvents()` so the view is built and the
zero-delay timer is queued but not fired, verify the view exists, delete the
track, then `QCoreApplication::processEvents()`. With the guard it returns
early, the view count is restored and `everyViewIsForALiveTrack()` holds.

## Commands run this session (logs in .../logs/, EXIT codes as printed)
- `git log --oneline -1; git merge-base --is-ancestor b9b2013e98 HEAD; git show -s --format="%H %s" b9b2013e98; git diff --stat`
  > logs/evidence-1.log: `LOG_EXIT=0`, `ANCESTOR_EXIT=0`, `SHOW_EXIT=0`,
  `DIFFSTAT_EXIT=0` (diff was only the new test, 13 insertions).
- `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?`
  (run from build/tests) -> EXIT=0, 1/1 passed.
- RED (proof the test catches the bug): temporarily removed only the guard
  lines `TrackView.cpp:220-221` (the two lines between the `live` lookup and
  the calls), then:
  `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
  `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=8
  Log shows `Exception: SegFault` in
  `TrackViewDeferredLifetimeTest::aZeroDelayCallbackAfterTheTrackDiesDoesNotReadIt`
  with frame `lmms::gui::TrackView::updateFolderIndent()` called from the
  single-shot lambda - exactly the finding. Repeated:
  `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-3.log 2>&1; echo EXIT=$?` -> EXIT=8.
- GREEN: restored the guard verbatim (`git diff -- src/gui/tracks/TrackView.cpp`
  empty), then:
  `cmake --build build --target TrackViewDeferredLifetimeTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` -> EXIT=0
  `ctest -R TrackViewDeferredLifetimeTest --output-on-failure > logs/test-4.log 2>&1; echo EXIT=$?` -> EXIT=0, 1/1 passed.
  `./TrackViewDeferredLifetimeTest aZeroDelayCallbackAfterTheTrackDiesDoesNotReadIt > logs/test-5.log 2>&1; echo EXIT=$?` -> EXIT=0,
  log: `PASS : TrackViewDeferredLifetimeTest::aZeroDelayCallbackAfterTheTrackDiesDoesNotReadIt()`,
  `Totals: 3 passed, 0 failed`.
- `cmake --build build --target zene -j4 > logs/build-4.log 2>&1; echo EXIT=$?` -> EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0,
  `RESULT: PASS` (all gates PASS; complexity/file-length "no new item in your files").
  Re-run after adding this report:
  `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?` -> EXIT=0, `RESULT: PASS`.
- Formal patch replay (step 4b form): `logs/fix.patch` is the guard-addition
  patch (`git diff -R` from the temporarily unguarded tree). From the guarded
  HEAD tree: `git apply -R logs/fix.patch; echo EXIT=$?` -> EXIT=0, rebuild
  EXIT=0 (logs/build-5.log), `ctest -R TrackViewDeferredLifetimeTest
  --output-on-failure > logs/test-6.log 2>&1; echo EXIT=$?` -> EXIT=8
  (SEGFAULT). Then `git apply logs/fix.patch; echo EXIT=$?` -> EXIT=0
  (working tree clean again, product file identical to HEAD), rebuild
  EXIT=0 (logs/build-6.log), `ctest -R TrackViewDeferredLifetimeTest
  --output-on-failure > logs/test-7.log 2>&1; echo EXIT=$?` -> EXIT=0.

Note on red/green method: because the verdict is ALREADY-FIXED there is no
new product hunk to reverse in the final commit. The red runs above were made
by temporarily deleting the pre-existing guard lines, rebuilding, and
observing the segfault, then restoring them verbatim (final product diff
empty). That is the same revert/restore proof, applied to the guard that
Q050-317.1 landed.

## Self-check
- Regression test fails without the product fix and passes with it: removing
  the live-list guard gave ctest EXIT=8 (SEGFAULT in `updateFolderIndent()`
  from the zero-delay lambda, test-2.log and again test-3.log, and again via
  `git apply -R logs/fix.patch` in test-6.log EXIT=8); with the guard
  restored, ctest EXIT=0 (test-4.log, test-7.log after the patch replay) and
  the single-function run EXIT=0 (test-5.log).
- Deterministic: no sleeps, wall-clock timing or races. The seam is explicit
  event-loop control: `sendPostedEvents()` builds the view without firing
  timers, the track is deleted in-thread on the GUI thread, then
  `processEvents()` fires the queued zero-delay timer while the closed view
  is still awaiting deferred deletion.
- Fix at the cause and complete: no product code changed. The existing guard
  at `TrackView.cpp:220-221` is the cause-level fix (pointer comparison
  against the container's live list, never a dereference of a possibly freed
  Track). Every sibling caller was checked (see Evidence): `realignTracks()`,
  `modelChanged()`, the `clipAdded` guard and `close()`/`removeTrackView`
  stay consistent and were not modified.
- No collateral damage: no product files changed (`git diff --stat` shows
  only the test file before this report was added, evidence-1.log); old
  projects/saved data are untouched, no new limit or check was added, and
  `zene` rebuilds (build-4.log EXIT=0). The whole
  `TrackViewDeferredLifetimeTest` family passes (test-4.log).
- ALREADY-FIXED evidence: `TrackView.cpp:216-224` (guard), `:158,161,368-372`
  (close/deferred-delete), `TrackContainerView.h:119-122` +
  `TrackContainerView.cpp:96,103` (`model()` non-null), and ancestor proof
  `git merge-base --is-ancestor b9b2013e98 HEAD` EXIT=0 for the Q050-317.1
  commit that landed the guard.
- Realtime/undo/commands: nothing added on the audio thread, no allocation,
  lock or signal added; no undo step and no control command changed.
- Registration/gates: the test file already existed and was registered in
  `tests/CMakeLists.txt` / `tests/fork-sources.txt`; no new product file, so
  no registration change. `feature_check.py` EXIT=0, RESULT PASS (gates-1.log).

## Other findings
- Theoretical ABA case noted by the scout and accepted in the existing
  guard: a new Track allocated at the freed address inside the same
  container within the same turn would pass the pointer-membership test.
  Same pattern as the established `clipAdded` guard; not changed here.

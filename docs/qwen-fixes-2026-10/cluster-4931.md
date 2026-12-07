ALREADY-FIXED

# Cluster 4931 - landing several clips on one track takes several undo steps

## Verdict evidence (this session)

The reported defect was `addJournalCheckPoint()` called once per landed pair in
`sessionrecord::landPairState()`, so a pass landing N clips on one track pushed N
journal steps despite the command promising one checkpoint for the pass. That code
is not on this branch any more:

- `src/core/ControlCommandsSessionRecordInternal.h:191-204` -
  `checkpointLandTracks()` collects the DISTINCT touched tracks
  (`track->isJournalling() && !touched.contains(track)`, :197) and takes ONE
  composite checkpoint, `journal->addJournalCheckPoint(touched)` (:203). Its own
  comment (:182-190) states the per-pair failure mode the finding describes.
- `src/core/ControlCommandsSessionRecordLand.cpp:557-560` - the handler takes that
  composite checkpoint BEFORE the per-pair loop ("before the loop below creates
  anything"); the loop itself is :567-576.
- `src/core/ControlCommandsSessionRecordLand.cpp:460-490` - `landPairState()` (the
  only caller is the loop at :569) contains no `addJournalCheckPoint()` call at
  all; it goes straight from its gates to `track->createClip(...)` (:478).
- The command's own description promises exactly this contract:
  `src/core/ControlCommandsSessionRecordLand.cpp:507-508` ("one composite
  ProjectJournal checkpoint covering all touched tracks, so one control.undo
  takes the whole pass back"), repeated in the transaction mechanism text
  (:625-631).
- Ancestor proof: commit `383e29b8c1` "fix(session): land checkpoints one track
  once so one undo takes the whole pass (cluster new-p12-44-port-port)" removed
  the per-pair checkpoint and added the composite one; `git merge-base
  --is-ancestor 383e29b8c1 HEAD` - EXIT=0 this session. The follow-up
  `cfc0826e1a` moved the regression into its own ctest-visible binary. Both are
  ancestors of HEAD `8e48d6bd35c7c62202d5d0f880e43926500f4e15` on
  `bugs/qwen-4931`.

No product change is made in this lane: the fix is already in the tree, and this
report (plus the logs and proof manifest in the run folder) is the only commit.

## Regression already in the tree, re-run here

`tests/src/core/ControlSessionRecordLandUndoTest.cpp`:

- `oneUndoTakesEveryLandedClipBackEvenAtTheUndoCap()` (:134-155) - undo bound set
  to one step through `ProjectJournal::setMaxUndoStates(1)`, two launches land
  two clips on one track, ONE `control.undo` must leave 0 clips.
- `aPassAtTheUndoCapsBoundIsStillOneUndo()` (:189-218) - at the default bound the
  pass must evict exactly ONE older step (`journal->evictedSteps() - evictedBefore
  == 1` at :212), not one per clip.

Both are deterministic: fixed recorder ticks (0/96/192/288) injected into the
ring, undo bound driven through the journal's own API; no clock, sleep or race.

### Red proof this session (temporary mutation, reverted)

To prove the in-tree test still catches the reported shape, I temporarily
recreated the original bug in `src/core/ControlCommandsSessionRecordLand.cpp`
(add `track->addJournalCheckPoint();` inside `landPairState()` before
`createClip`, and remove the composite `checkpointLandTracks(...)` call), saved
as `logs/mutation-original-bug.patch`, rebuilt and ran the undo test:

- RED: `cmake --build build --target zene ControlSessionRecordLandUndoTest -j4`
  (logs/build-4.log) EXIT=0; `ctest -R '^ControlSessionRecordLandUndoTest$'
  --output-on-failure` from `build/tests` (logs/test-4.log) EXIT=8 -
  `aPassAtTheUndoCapsBoundIsStillOneUndo()` FAIL at
  `ControlSessionRecordLandUndoTest.cpp:212`: Actual `evictedSteps() -
  evictedBefore` = 2, Expected = 1 (two checkpoints, one per clip). The
  at-cap case passed under this mutation on this tree (journal coalescing
  within one edit keeps the earliest capture), and I am not claiming otherwise;
  the eviction assertion is the one that measures the reported
  "checkpoint per pair" directly.
- Restore: `git apply -R logs/mutation-original-bug.patch` EXIT=0,
  `git status --porcelain` clean (EXIT=0).
- GREEN: `cmake --build build --target zene ControlSessionRecordLandUndoTest
  ControlSessionRecordLandTest -j4` (logs/build-5.log) EXIT=0;
  `ctest -R '^(ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest)$'
  --output-on-failure` from `build/tests` (logs/test-5.log) EXIT=0 - 2/2 passed.

An earlier mutation (per-pair checkpoint added on top of the composite) also
failed the same assertion with Actual 3 vs Expected 1 (logs/build-2.log EXIT=0,
logs/test-2.log EXIT=8) and was likewise reverted cleanly.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4931.r1/logs)

- `git merge-base --is-ancestor 383e29b8c1 HEAD` - EXIT=0
- Build (initial): `cmake --build build --target zene
  ControlSessionRecordLandUndoTest ControlSessionRecordLandTest -j4 >
  logs/build-1.log 2>&1` - EXIT=0
- Test (initial): `ctest -R
  '^(ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest)$'
  --output-on-failure > logs/test-1.log 2>&1` (from build/tests) - EXIT=0, 2/2
- Mutation patch: `git diff -- src/core/ControlCommandsSessionRecordLand.cpp >
  logs/mutation-original-bug.patch` - EXIT=0
- RED build/test: logs/build-4.log EXIT=0; logs/test-4.log EXIT=8 (above)
- Restore: `git apply -R logs/mutation-original-bug.patch` - EXIT=0
- GREEN rebuild/retest: logs/build-5.log EXIT=0; logs/test-5.log EXIT=0, 2/2
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree> > logs/feature-check-1.log 2>&1` - EXIT=0, RESULT: PASS (all rows
  PASS: fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length); re-run
  with this report present (logs/feature-check-2.log, 1 changed file) - EXIT=0,
  RESULT: PASS again
- Re-run after clean restore + final rebuild: logs/build-3.log EXIT=0,
  logs/test-3.log EXIT=0 (same 2-test family, before the second mutation)

## Siblings checked

- `landPairState()` has exactly one caller (the handler loop,
  `ControlCommandsSessionRecordLand.cpp:569`), so no other path checkpoints per
  clip; `checkpointLandTracks()` has exactly one caller (:560).
- `LandPair`/`checkpointLandTracks` live in the private header shared with
  `ControlCommandsSessionRecord.cpp` (arm/status/back-to-arrangement), which
  lands no clips and is unaffected.
- The composite checkpoint covers every touched track, not just repeated ones,
  so multi-track passes are also one undo step - stronger than the finding's
  suggested per-track checkpoint, and what the command description (:507-508)
  and transaction text (:625-631) promise.
- No new control command, no schema or saved-format change, nothing on the
  audio thread (the handler runs on the control thread; the recorder ring is
  only read there). Local TSan does not run on this box; no concurrency change
  is made here.

## Other findings

None. (The advertised-inverse half of this area was cluster 4932, already
FIXED on this tree; not re-touched here.)

## Self-check

Answers to submit_check.py's ASK items (logs/submit-check-1.log, RESULT: PASS):

- ? "The regression test FAILS with your product change reverted and PASSES with
  it (exit codes)." - This lane makes no product change (verdict ALREADY-FIXED);
  instead the original bug was temporarily recreated by patch
  (logs/mutation-original-bug.patch: per-pair `track->addJournalCheckPoint()`
  in `landPairState()`, composite call removed). Without the fix shape:
  build logs/build-4.log EXIT=0, ctest logs/test-4.log EXIT=8
  (`aPassAtTheUndoCapsBoundIsStillOneUndo`, Actual 2 vs Expected 1 at
  ControlSessionRecordLandUndoTest.cpp:212). Mutation reverted with
  `git apply -R` EXIT=0; with the tree as-is: build logs/build-5.log EXIT=0,
  ctest logs/test-5.log EXIT=0 (2/2 family). An earlier additive mutation gave
  the same assertion failure, Actual 3 (logs/test-2.log EXIT=8).
- ? "The test is deterministic: no wall-clock timing, sleeps or races (name the
  seam or injected values it uses)." - Fixed recorder ticks 0/96/192/288 are
  injected via `recordStart`/`recordStop`; the seam is the journal's own undo
  accounting: `ProjectJournal::setMaxUndoStates(1)`, `undoDepth()`,
  `evictedSteps()` (ControlSessionRecordLandUndoTest.cpp:134-218). No clock,
  sleep, thread or skip marker.
- ? "The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent." - Nothing was changed in this
  lane. The in-tree fix was checked complete: `landPairState()`'s only caller
  is the handler loop (ControlCommandsSessionRecordLand.cpp:569) and it holds
  no checkpoint (:460-490); `checkpointLandTracks()`'s only caller is :560,
  before that loop; the composite covers distinct tracks across all pairs
  (ControlCommandsSessionRecordInternal.h:191-204), matching the command
  description (:507-508) and transaction text (:625-631). The TAP sibling
  (ControlCommandsSessionRecord.cpp) lands no clips and is unaffected.
- ? "No collateral damage: old projects and saved data still load as before,
  and any limit or check you added does not hit other callers that legitimately
  exceed it." - No product change, no new limit or check in this lane; saved
  data, project format, command surface and undo semantics are byte-identical
  to the ancestor tree that already carried the fix. The composite checkpoint
  pushes one step total instead of N, so it evicts fewer user steps, never
  rejects a caller.
- ? "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
  or the intended contract that shows it." - ALREADY-FIXED:
  `src/core/ControlCommandsSessionRecordInternal.h:191-204` (one composite
  `addJournalCheckPoint(touched)` over distinct tracks),
  `src/core/ControlCommandsSessionRecordLand.cpp:557-560` (taken once before
  the loop) and `:460-490` (no per-pair checkpoint in `landPairState`); the
  contract at `:507-508`. Ancestor commit `383e29b8c1` verified in-tree this
  session (`git merge-base --is-ancestor 383e29b8c1 HEAD` EXIT=0).
- Realtime/undo/commands: nothing added on any thread; undo remains the single
  composite step the code already takes; `ControlCommandsSnapshot` surface is
  untouched (no command added/renamed/removed).
- Gates: `feature_check.py` EXIT=0 RESULT: PASS (logs/feature-check-1.log), and
  EXIT=0 RESULT: PASS with this report file present (logs/feature-check-2.log);
  `submit_check.py` EXIT=0 RESULT: PASS (logs/submit-check-1.log).
- Registration: no new product or test file in this lane (report only), so
  `tests/fork-sources.txt` / `tests/upstream-modifications.txt` are unchanged.

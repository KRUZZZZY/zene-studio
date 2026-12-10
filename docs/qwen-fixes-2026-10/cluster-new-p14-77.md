ALREADY-FIXED

Cluster: new-p14-77. The behaviour the finding describes — landing a
multi-track arrangement recording must be ONE undo step — is already the
behaviour on this branch. The composite checkpoint landed in commit
`383e29b8c1` ("fix(session): land checkpoints one track once so one undo
takes the whole pass (cluster new-p12-44-port-port)", an ancestor of HEAD:
`git merge-base --is-ancestor 383e29b8c1 HEAD` EXIT=0). What this job adds
is the multi-track one-undo regression case at the undo cap, in the
three-digit Undo test binary: the pre-existing cases in that binary cover
a multi-clip pass on ONE track, and the multi-track case in
`ControlSessionRecordLandTest` is not at the cap. No product code is
changed (`git diff --stat` on the product files named below is empty).

## Evidence (file:line, seen this session)

- The contract row the finding points at already names the composite
  mechanism: `src/core/ControlReversibilityTableSessionView.cpp:119-131` —
  "the inverse is one composite ProjectJournal checkpoint containing every
  touched Track's before-state, taken before its first clip is created" and
  "ProjectJournal (one composite checkpoint covering all touched tracks;
  … control.undo restores every touched track, which removes them all)".
  The header prose agrees: `include/ControlReversibility.h:341-344`.
- The handler takes it once, before creating any clip:
  `src/core/ControlCommandsSessionRecordLand.cpp:557-560`
  (`checkpointLandTracks(*song, pairs, pairCount);` before the per-pair loop
  at `:567-576`), and says so in the command description (`:507-508`) and
  in the recorded transaction (`:625-631`, inverse `control.undo`).
- `checkpointLandTracks` collects the DISTINCT touched tracks and makes
  ONE journal call over the vector:
  `src/core/ControlCommandsSessionRecordInternal.h:191-204` —
  `journal->addJournalCheckPoint( touched );` exactly once, guarded by
  `landTouchTrack` (`:175-180`). There is no per-track or per-pair
  checkpoint anywhere in the land path: the only
  `addJournalCheckPoint` in `src/core/ControlCommandsSessionRecord*` is
  that call, and `landPairState` (`ControlCommandsSessionRecordLand.cpp:460`)
  has exactly one caller, the loop at `:569`.
- The vector overload is one journal step by construction:
  `src/core/ProjectJournal.cpp:283-310` — "One checkpoint, N objects:
  undo() pops it once and restores all of them" (`:288-289`); a single
  `m_undoCheckPoints.push(step)` (`:306`) for all objects.
- Sibling entry point: the GUI "Land the recording" button invokes the
  same single command (`src/gui/SessionTransportBar.cpp:91`), so the GUI
  path gets the same one-step pass. No other path lands recorded clips.
- Measured on this branch: the new multi-track tests (below) pass at the
  undo cap against the unmodified product code (log 04, EXIT=0), and the
  pre-existing multi-track case
  (`tests/src/core/ControlSessionRecordLandTest.cpp:144-187`,
  `everyPairBecomesOneClipAtItsRecordedTicks`, which asserts one
  `control.undo` clears clips on two tracks at `:182-186`) passes
  (logs 02/08/10, EXIT=0).

## The regression test added

`tests/src/core/ControlSessionRecordLandUndoTest.cpp` (existing binary,
ctest #711), two new cases plus a second instrument track in `init()`:

- `oneUndoTakesEveryTrackOfAMultiTrackPassBackEvenAtTheUndoCap` — undo
  bound set to ONE step via `ProjectJournal::setMaxUndoStates(1)` (the
  seam `control.set_undo_depth` uses, no clock/sleep/race); a recorded
  pair on track 0 and one on track 1 land one clip each; ONE
  `control.undo` must clear BOTH tracks, and one `control.redo` brings
  both back.
- `aMultiTrackPassAtTheUndoCapIsStillOneUndo` — undo stack filled to its
  default cap; the two-track pass must evict exactly ONE older step
  (`evictedSteps()` delta == 1, not one per touched track), and one undo
  clears both tracks.

### RED proof (the test catches the described bug shape)

The historical fix commit's patch no longer applies cleanly to this tree
(`git apply -R --check` on `git show 383e29b8c1 -- <its four product
files>` EXIT=1, log 12 — later work changed those files), so the RED run
reintroduces the finding's described shape directly: in
`checkpointLandTracks`, replace the single vector call with one
`addJournalCheckPoint(jo)` per touched track (patch in
`logs/fix.patch`, generated with `git diff` from that temporary edit,
EXIT=0; never committed — `git apply -R logs/fix.patch` EXIT=0 restored
the tree byte-for-byte, `git diff` on the product files is empty).

- RED: build EXIT=0 (log 05); `ctest -R
  "^ControlSessionRecordLandUndoTest$"` EXIT=8 (log 06) —
  `aMultiTrackPassAtTheUndoCapIsStillOneUndo` fails with
  `Actual (journal->evictedSteps() - evictedBefore): 2, Expected (1)`.
  The cap=1 two-track case passes even under this split-before-loop
  simulation because both split checkpoints predate any clip and the
  surviving one carries the pre-pass snapshot; the binary as a whole
  still fails, which is the RED evidence. (The historical per-pair
  interleaved shape is what the pre-existing single-track cap case
  catches; it passes under this simulation because one track de-duplicates
  to one push.)
- GREEN (restored, unmodified product code): build EXIT=0 (log 07);
  `ctest -R "ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest"`
  EXIT=0, 2/2 passed (log 08).

## Commands and exit codes

Log folder:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-77.r1/logs`

- `cmake --build build --target ControlSessionRecordLandUndoTest ControlSessionRecordLandTest -j4 > logs/01-build-existing.log 2>&1` — EXIT=0
- `ctest -R "ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest" --output-on-failure` (from `build/tests`) `> logs/02-test-existing.log 2>&1` — EXIT=0 (2/2 passed, pre-change tree)
- (after adding the multi-track tests, product untouched)
  `cmake --build build --target ControlSessionRecordLandUndoTest -j4 > logs/03-build-multitrack-green.log 2>&1` — EXIT=0
- `ctest -R "^ControlSessionRecordLandUndoTest$" --output-on-failure > logs/04-test-multitrack-green.log 2>&1` — EXIT=0 (1/1 passed)
- RED simulation: temporary per-track edit →
  `git diff -- src/core/ControlCommandsSessionRecordInternal.h > logs/fix.patch` — EXIT=0;
  `cmake --build build --target ControlSessionRecordLandUndoTest -j4 > logs/05-build-simulated-bug.log 2>&1` — EXIT=0;
  `ctest -R "^ControlSessionRecordLandUndoTest$" --output-on-failure > logs/06-test-simulated-bug-red.log 2>&1` — EXIT=8 (evicted 2, expected 1)
- `git apply -R logs/fix.patch` — EXIT=0;
  `cmake --build build --target ControlSessionRecordLandUndoTest ControlSessionRecordLandTest -j4 > logs/07-build-restored-green.log 2>&1` — EXIT=0;
  `ctest -R "ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest" --output-on-failure > logs/08-test-restored-green.log 2>&1` — EXIT=0 (2/2 passed)
- Family: `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest UndoBoundsTest UndoHonestyTest SessionArrangementRecordTest -j4 > logs/09-build-family.log 2>&1` — EXIT=0;
  `ctest -R "ControlSessionRecordLandUndoTest|ControlSessionRecordLandTest|ReversibilityContractTest|ReversibilityUndoTest|UndoBoundsTest|UndoHonestyTest|SessionArrangementRecordTest|ControlCommandsSnapshot" --output-on-failure > logs/10-test-family.log 2>&1` — EXIT=0 (8/8 passed, including the `ControlCommandsSnapshot` canary)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/11-feature-check.log 2>&1` — EXIT=0, all rows PASS (complexity and file-length: "no new item in your files")
- `git apply -R --check logs/historical-fix.patch` (from `git show 383e29b8c1 -- …`) `> logs/12-historical-revert-check.log 2>&1` — EXIT=1 (historical patch no longer applies; RED used the simulated shape above)
- `git merge-base --is-ancestor 383e29b8c1 HEAD` — EXIT=0

## Files committed

- `tests/src/core/ControlSessionRecordLandUndoTest.cpp` — second
  instrument track in `init()`, the two multi-track one-undo cases.
- `docs/qwen-fixes-2026-10/cluster-new-p14-77.md` — this report.
- `tests/fork-sources.txt` — this report registered (gate re-run after
  registering: `logs/14-feature-check-registered.log`, EXIT=0, all PASS).
- No product file is changed: the composite checkpoint the finding asks
  for already exists (evidence above).

## Other findings

- Stale mechanism prose (wording only; behaviour is correct):
  `include/ControlRegistryGroups.h:779-780` ("over one Track journal
  checkpoint per touched track") and `docs/SESSION-ARRANGEMENT-RECORD.md:143-148`
  ("one Track journal checkpoint per touched track", plural
  "checkpoints") could be read as separate journal steps — they describe
  the same one-step outcome. Not changed here: an ALREADY-FIXED closure
  should not carry a product/header change its tests cannot distinguish.

## Self-check

- **Regression test FAILS with the described bug shape reintroduced and
  PASSES with the composite checkpoint (exit codes).** There is no product
  change of mine to revert (verdict ALREADY-FIXED, commit `383e29b8c1`
  already in HEAD). The RED run replaced the single vector checkpoint in
  `checkpointLandTracks` with one push per touched track: build EXIT=0
  (log 05), `ctest -R "^ControlSessionRecordLandUndoTest$"` EXIT=8
  (log 06, evicted 2 vs 1). Restored with `git apply -R logs/fix.patch`
  EXIT=0: build EXIT=0 (log 07), test EXIT=0 (log 08), family EXIT=0
  (log 10, 8/8). The exact historical patch cannot be reverted on this
  tree (apply check EXIT=1, log 12), as recorded above.
- **Deterministic.** No wall-clock timing, sleeps, or races: events are
  written into the recorder ring directly with injected ticks
  (`recordStart`/`recordStop`), and the undo bound/eviction seam is
  `ProjectJournal::setMaxUndoStates` / `undoDepth` / `evictedSteps` —
  the engine's own accounting, same seam as the pre-existing cases in
  this binary.
- **Fix at the cause, complete.** No product change was needed: the
  cause-level fix (one composite checkpoint before the per-pair loop,
  distinct touched tracks) is at
  `src/core/ControlCommandsSessionRecordInternal.h:191-204`, called once
  at `src/core/ControlCommandsSessionRecordLand.cpp:560`. Siblings
  checked: `landPairState` has one caller (`:569`); the GUI land button
  invokes the same command (`src/gui/SessionTransportBar.cpp:91`); no
  other checkpoint exists in the SessionRecord files; the recorded
  transaction inverse is `control.undo` (`:622-631`), consistent with
  the reversibility row (`ControlReversibilityTableSessionView.cpp:119-131`).
- **No collateral damage.** Test-only change besides this report: no
  saved-data, format, command, or behaviour change; `init()` now makes
  the second song track an instrument track (plus the pre-existing
  pattern track) — the pre-existing cases in this binary still pass
  (logs 04/08), and no limit or check was added anywhere.
- **ALREADY-FIXED evidence.** `src/core/ControlCommandsSessionRecordInternal.h:191-204`
  (one vector checkpoint over distinct touched tracks),
  `src/core/ProjectJournal.cpp:283-310` (one push for N objects),
  `src/core/ControlCommandsSessionRecordLand.cpp:557-560` (taken before
  any clip), `src/core/ControlReversibilityTableSessionView.cpp:119-131`
  (row names the composite mechanism), ancestor commit `383e29b8c1`
  (`git merge-base --is-ancestor` EXIT=0), and the measured GREEN runs
  (logs 04/08/10, EXIT=0) against unmodified product code.
- **Realtime/undo/commands.** Nothing added runs on the audio thread;
  no product code changed at all. Undo stays one honest composite step;
  no command was added or changed, and the `ControlCommandsSnapshot`
  canary passes (log 10, EXIT=0).

FIXED

# Cluster new-p8-221: Scene Follow can mark an empty target cell as playing

## Verdict

REAL, fixed. A Scene Follow `SwitchScene` fire moved every playing column of the
launched row onto the target scene and marked it `Playing` without checking
whether the target cell holds content, so a column following into an empty cell
stayed "playing" while rendering silence. The column now stops instead.

## Evidence (code read this session)

- Before the fix, `src/core/SessionSceneFollow.cpp` `applySceneFire` (original
  lines 283-291, read this session before editing) set `slot.scene =
  fire.targetScene`, `phase = SlotPhase::Playing`, `startCount = 1` for every
  playing slot of the row, with no content check.
- The system's launch contract refuses empty cells: `session.launch_slot`
  rejects an empty slot (`src/core/ControlCommandsSessionLaunch.cpp:158-164`)
  and `launchCells`/`launchesCell` skip empty cells in a scene launch
  (`src/core/ControlCommandsSessionLaunch.cpp:324-347`). A follow fire bypasses
  both, which is exactly the gap.
- A cell that loses its clip while playing is stopped, not left playing:
  `syncSessionLauncher` stops it (`src/core/SessionTransitions.cpp:79`,
  `:106-110`). The fix gives an empty follow target the same end.
- At scheduler level "empty" means no published content entry: a negative
  `patternId` means "nothing to render - an empty cell"
  (`include/SessionPlayback.h:56-58`), and installing an empty cell removes /
  takes no entry (`src/core/SessionPlayback.cpp:44,52-81`), so
  `m_slotContent.find(track, scene) == nullptr` is the empty test. An audio
  cell keeps an entry via its clip (`SessionPlayback.cpp:44`), so it is not
  mistaken for empty.

## Fix

- `switchTargetHasContent` (`src/core/SessionSceneFollow.cpp:268`, declared
  `include/SessionScheduler.h:573`): true when the target cell has a content
  entry, or when the switch only restarts the scene the slot already plays.
- `applySceneFireToSlot` (`src/core/SessionSceneFollow.cpp:277-315`): on a
  switch into an empty target it records the stop of the old cell at the fire
  tick, sets the slot `Idle` (and clears `held`/`phaseOriginFor`), publishes no
  start and counts no launch for that column. Other columns of the row still
  move. Extracted from `applySceneFire` so both functions stay CCN <= 10.
- `applySceneFire` (`src/core/SessionSceneFollow.cpp:330-336`): the launched
  row becomes the switch target only if a slot is still playing there;
  a Stop, or a switch whose every column stopped on an empty target, ends the
  row (`startScene(-1, 0)`) instead of naming an empty row.
- Sibling kept consistent: the cell chain's `SwitchScene` arm, extracted in
  round 2 to `applyCellFollowSwitch` (`src/core/SessionFollow.cpp:267`, called
  at `:386`), applies the same check (`switchTargetHasContent`) and stops the
  column instead of marking the empty target playing.
- Deliberately unchanged: a manual launch of an empty cell. That is intended
  behaviour (an empty cell takes its column over silently, e.g. a recording
  cell): `SessionPlaybackTest::anEmptyCellStillTakesItsColumnOverAndHoldsNothing`
  still passes (test-12.log below). `Restart`/`PlayAgain` are also unchanged:
  they restart the cell already playing, not a switch to an empty target.

Existing tests in `SessionFollowTest` and `SessionArrangementRecordTest` that
followed between cells without ever publishing content now publish a clip for
the cells they follow between (setup only; no assertion changed), matching what
a launch command publishes for the whole grid before any press
(`publishContentBeforeLaunch`, `src/core/ControlCommandsSessionLaunch.cpp:99-105`).

## Regression tests

Added to `tests/src/core/SessionSceneFollowTest.cpp`:

- `aSceneChainStopsAColumnIntoAnEmptyTargetCell` (`:154`): row 0 has clips on
  tracks 0 and 1, row 1 only on track 0. After the Next fire: track 0 plays
  scene 1, track 1 is `Idle` at both scenes, its published column state is
  `Idle`, the track is no longer session-active, launches = 3 (2 row launches
  + 1 real move), active scene = 1.
- `aSceneChainIntoAnAllEmptyRowEndsTheRow` (`:177`): both targets empty ->
  both columns `Idle`, `activeScene() == -1`, one scene fire recorded.
- `aCellChainStopsItsColumnIntoAnEmptyTargetCell` (`:195`): the cell-chain
  sibling: follow fires once, column stops, no launch counted for the move.

## Commands run (logs in ~/.config/kads/zene/state/runs/new-p8-221.r1/logs)

RED (tests written before the fix):

- `cmake --build build --target SessionSceneFollowTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=8
  (3 new tests FAIL: `Actual (scheduler.slotPhase(1, 1)): 2` (Playing) vs
  `Expected (SlotPhase::Idle): 0`; the 10 pre-existing tests pass)

GREEN:

- `cmake --build build --target zene SessionSceneFollowTest SessionFollowTest SessionArrangementRecordTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionArrangementRecordTest)$' --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=0 (3/3)

RED/GREEN proof against the final product diff (procedure 4b, repeated after
the CCN refactor):

- `git diff -- src/core/SessionSceneFollow.cpp src/core/SessionFollow.cpp include/SessionScheduler.h > logs/fix.patch; echo DIFF_EXIT=$?` -> DIFF_EXIT=0
- `git apply -R logs/fix.patch; echo APPLY_R_EXIT=$?` -> APPLY_R_EXIT=0
- `cmake --build build --target SessionSceneFollowTest -j4 > logs/build-11-revert.log 2>&1; echo BUILD_EXIT=$?` -> BUILD_EXIT=0
- `cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure > logs/test-13-revert.log 2>&1; echo EXIT=$?` -> EXIT=8 (same 3 FAILs, 10 passed)
- `git apply logs/fix.patch; echo APPLY_EXIT=$?` -> APPLY_EXIT=0
- `cmake --build build --target zene SessionSceneFollowTest SessionFollowTest SessionArrangementRecordTest -j4 > logs/build-12.log 2>&1; echo BUILD_EXIT=$?` -> BUILD_EXIT=0
- `cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure > logs/test-14.log 2>&1; echo EXIT=$?` -> EXIT=0

Wider family with the final code:

- `cmake --build build --target zene SessionSceneFollowTest SessionFollowTest SessionArrangementRecordTest SessionPlaybackTest SessionSchedulerTest -j4 > logs/build-10.log 2>&1; echo BUILD_EXIT=$?` -> BUILD_EXIT=0
- `cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionArrangementRecordTest|SessionPlaybackTest|SessionSchedulerTest)$' --output-on-failure > logs/test-12.log 2>&1; echo EXIT=$?` -> EXIT=0 (5/5, including the manual empty-cell takeover control)

Gates:

- `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=1 (complexity: `applySceneFire` CCN 14) - fixed by extracting `applySceneFireToSlot`
- gates-2.log -> EXIT=1 (CCN 11) - fixed by the `rowPlaying(nextScene)` end-of-fire form
- `python3 .../qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1; echo EXIT=$?` -> EXIT=0 (all 8 gates PASS, RESULT: PASS)

## Round 2 (sent back: complexity ratchet regression on evaluateFollow)

The external check reported `evaluateFollow` CCN rose 11 -> 12 vs base
`8e48d6bd35` (the added empty-target `if` inside its SwitchScene arm). Fixed by
extracting that arm verbatim into `applyCellFollowSwitch`
(`src/core/SessionFollow.cpp:267`, called from the SwitchScene case at
`:386`; declared `include/SessionScheduler.h:529`). No baseline was touched.

Round-2 commands (logs in ~/.config/kads/zene/state/runs/new-p8-221.r2/logs):

- `cmake --build build --target zene SessionSceneFollowTest SessionFollowTest SessionArrangementRecordTest SessionPlaybackTest SessionSchedulerTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionArrangementRecordTest|SessionPlaybackTest|SessionSchedulerTest)$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (5/5)
- 4b against base-to-HEAD product diff: `git diff 8e48d6bd35 -- src/core/SessionSceneFollow.cpp src/core/SessionFollow.cpp include/SessionScheduler.h > logs/fix.patch` DIFF_EXIT=0; `git apply -R logs/fix.patch` APPLY_R_EXIT=0; build SessionSceneFollowTest (logs/build-2-revert.log) BUILD_EXIT=0; ctest (logs/test-2-revert.log) EXIT=8 - same 3 regression tests FAIL (Actual `Playing` 2 vs Expected `Idle` 0), 10 passed; `git apply logs/fix.patch` APPLY_EXIT=0; rebuild zene + 3 follow tests (logs/build-3.log) BUILD_EXIT=0; ctest (logs/test-3.log) EXIT=0 (3/3); `git status --short` clean afterwards (STATUS_EXIT=0)
- `bash tests/complexity-gate.sh --check > logs/complexity-1.log 2>&1` -> EXIT=0: `evaluateFollow` CCN 11 current = 11 base; `applyCellFollowSwitch` 2, `applySceneFireToSlot` 4, `switchTargetHasContent` 2, `applySceneFire` 9 (base 10); no RATCHET REGRESSION lines for the touched files
- `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (all 8 gates PASS, RESULT: PASS)

## Self-check

- Regression test fails without the fix and passes with it: yes, proven twice
  (test-1.log EXIT=8 before the fix; test-13-revert.log EXIT=8 with the final
  product diff reverted; test-14.log / test-12.log EXIT=0 with it restored).
  Round 2 re-proved it against the base-to-HEAD diff after the CCN refactor:
  r2 logs/test-2-revert.log EXIT=8, r2 logs/test-3.log EXIT=0.
- Deterministic, no wall-clock/sleeps/races: yes. The tests inject the session
  clock (`clockAt`/`runTo` at a fixed 4-tick step) and drive `processAudio`
  directly; the fire time is fixed at one bar.
- Fix at the cause and complete: the check sits in both `SwitchScene`
  applications (scene `SessionSceneFollow.cpp:290`, cell
  `SessionFollow.cpp:267` via `applyCellFollowSwitch`) sharing
  `switchTargetHasContent`. Siblings checked:
  manual `Press` launch (intended empty takeover, left unchanged, its control
  test passes), `Restart`/`PlayAgain` (same cell, unchanged), scene
  `Stop` (unchanged; still passes in `stopEndsTheRowAndAnAbandonedRowEndsItsChainUnfired`),
  and the model-thread launch commands (already refuse/skip empty cells).
- Collateral damage: no saved-data or format code touched - follow state is
  transient engine state, so old projects load exactly as before. No existing
  assertion was changed or removed; three test setups gained `publishSlotContent`
  calls only. The one behaviour change beyond the bug: a follow into a
  non-empty cell whose content publish was refused because the 128-entry table
  was full now stops the column instead of silently "playing" it - an absent
  entry cannot distinguish empty from refused-unpublished
  (`src/core/SessionPlayback.cpp:141-143` documents that refusal edge).
- Realtime / undo / commands: `switchTargetHasContent` is one bounded walk of
  the fixed 128-entry content table on the audio thread (the same walk
  `recordArrangementStart` and `legatoOriginFor` already do per start) - no
  allocation, lock, logging or Qt call added; the allocation-proving tests in
  both follow families pass. No control command added. No undo surface touched.
  TSan does not run on this box (per brief); the helper reads only
  audio-thread-owned `m_slotContent`, the same access pattern as its existing
  readers, so no new cross-thread access is introduced.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable - the verdict is
  FIXED on a reproduced defect (RED test-1.log/test-13-revert.log EXIT=8 with
  the empty target reported `Playing`, GREEN test-14.log EXIT=0 with the fix).
- Registration and gates: no new product file, so no `fork-sources.txt` /
  `upstream-modifications.txt` entry is needed (the touched files are already
  registered fork-new / test sources); `feature_check.py` gates-3.log EXIT=0
  with fork-sources, complexity and file-length all PASS. The header change
  (`include/SessionScheduler.h:573-575`) was rebuilt into `zene` and all five
  test targets above (build-10.log EXIT=0).

## Other findings

- `ControlSessionTransitions` FAILS in this worktree both with the fix
  (logs/test-6-transitions.log, EXIT=8) and with the product fix reverted
  (logs/test-7-transitions-revert.log, EXIT=8): "the launched MIDI cell sounds"
  / "the landed clip sounds in the arrangement", and its transcript records a
  missing TripleOscillator device. Its transcript contains no follow actions,
  so it is unrelated to this change; left alone. (A wider `ctest -R Session`
  run, logs/test-5-session.log, also shows 28 "Not Run" entries whose binaries
  were never built in this tree.)
- Unverified static observation, not changed here: the scene `Stop` branch in
  `applySceneFireToSlot` leaves `phaseOriginFor` set on an `Idle` slot that the
  next period's `advanceSlots` reset clears; a relaunch drained in between
  would pass through `legatoOriginFor`'s stale-origin path. No test was run
  for this; the new empty-target branch clears the marker explicitly.

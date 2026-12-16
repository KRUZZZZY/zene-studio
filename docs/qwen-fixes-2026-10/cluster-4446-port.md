FIXED

# Cluster 4446-port: Scene follow actions drop stop-pending columns

## Verdict and evidence

REAL and fixed on this branch. This is the port of the fix that landed on
`bugs/qwen-4446` (commits `01a1994ee9`, `6d1d98266b`); neither commit is an
ancestor of this branch's HEAD (`git merge-base --is-ancestor 6d1d98266b HEAD`
returned EXIT=1, `... 01a1994ee9 HEAD` returned EXIT=1), and the current code
had neither hunk before this change.

A `StopPending` slot is still sounding its row - its scheduled stop has not
fired yet - matching the scheduler's own contract in the code read this session:
`trackIsSessionActive()` counts `Playing || StopPending` as active
(`src/core/SessionScheduler.cpp:498-515`), `playbackForColumn()` renders both
(`src/core/SessionPlayback.cpp:32`), `takeColumnOver()` and the reset path treat
both as the sounding set (`src/core/SessionFollow.cpp:205`, `:476`), and the
perform reader calls both sounding (`src/core/ControlCommandsSessionPerform.cpp:128`).
The scene-follow reader was the exception before the fix:

- `rowPlaying()` counted only `SlotPhase::Playing`, so a row whose columns were
  all stop-pending read as abandoned and `evaluateSceneFollow()` ended the chain
  unfired (`src/core/SessionSceneFollow.cpp` before this change).
- `applySceneFire()` filtered on `Playing` only, so a mixed row fired for the
  playing columns and left the stop-pending column behind on the old scene.
- The `PlayAgain` arm of `applySceneFireToSlot()` bumped `startCount` without
  returning a stop-pending slot to `Playing` and clearing `pendingTick`, so its
  cancelled scheduled stop stayed armed and stopped the restarted clip later.

## Fix (one product file)

`src/core/SessionSceneFollow.cpp`:

- `slotStillSounds()` (`:261-270`): `Playing` or `StopPending`.
- `rowPlaying()` (`:273-283`): uses `slotStillSounds()`, so an all-stop-pending
  row is still the launched row and its chain fires instead of ending unfired.
- `applySceneFire()` (`:340-361`): per-slot filter (`:349`) admits `Playing` or
  `StopPending`, so Stop, SwitchScene and PlayAgain all act on the whole
  sounding row on one grid line instead of splitting the row.
- `applySceneFireToSlot()` PlayAgain arm (`:323-332`): restores `Playing` and
  clears `pendingTick` (`:329-330`), cancelling the stop-pending column's stale
  scheduled stop. The Stop arm sets `Idle`; the SwitchScene arm resets the
  whole `SlotLaunchState`, so both already discard the pending transition.

No header change, no new control command, no save-format or undo change. The
added predicate is two phase comparisons inside the existing fixed-table
audio-thread loop: no allocation, lock, wait or log.

## Regression tests

Added to `tests/src/core/SessionSceneFollowTest.cpp` (deterministic injected
clock `clockAt`/`runTo`, no sleeps, wall clock or threads):

- Helper `launchRowWithStopPending()` (`:114-138`): launches a row where masked
  columns carry `TwoBars` press quantisation, then stops them; the stored press
  quantisation puts their stop two bars out, past the scene chain's one-bar
  action time. Each test asserts the `StopPending` precondition (`:247`,
  `:266-267`, `:282`, `:298`).
- `aStopPendingColumnMovesWithTheRowOnNext()` (`:241-256`): mixed row, Next:
  both columns are `Playing` on scene 1 on one start line (2 starts at tick 192).
- `aRowOfOnlyStopPendingColumnsStillFiresItsChain()` (`:260-273`): all columns
  stop-pending, Next: `sceneFollowFires() == 1` and both move to scene 1.
- `aStopPendingColumnStopsWithTheRowOnStop()` (`:277-288`): mixed row, Stop:
  both columns `Idle` at the action time, row ended (`activeScene() == -1`).
- `aStopPendingColumnRestartsWithTheRowOnPlayAgain()` (`:293-306`): mixed row,
  PlayAgain: both columns `Playing` after the fire and still `Playing` past tick
  384 where the cancelled stop was due (`runTo` to `2 * kTicksPerBar + 8`).

The two Next tests publish grid content (`publishGridCells`, `:244`, `:263`)
because this train already carries the empty-target guard
(`switchTargetHasContent`, `src/core/SessionSceneFollow.cpp:286-292`, used at
`:308`): a Next move into an unpublished target now stops the column by design,
so the target cells must hold clips for the move assertions. No existing test
or assertion was changed.

## Commands run (logs in `~/.config/kads/zene/state/runs/4446-port.r2/logs`)

RED (tests written before the product fix):

| Command | Work dir | EXIT | Log |
| --- | --- | ---: | --- |
| `cmake --build build --target SessionSceneFollowTest -j4 > .../logs/build-01-red.log 2>&1; echo EXIT=$?` | worktree | 0 | build-01-red.log |
| `ctest -R '^SessionSceneFollowTest$' --output-on-failure > .../logs/test-01-red.log 2>&1; echo EXIT=$?` | `build/tests` | 8 | test-01-red.log: 4 new tests FAIL (`slotPhase(1,1)` 0 vs Playing 2; `sceneFollowFires()` 0 vs 1; `slotPhase(1,0)` 3 vs Idle 0; `slotPhase(1,0)` 3 vs Playing 2), 15 passed |

GREEN (with the product fix):

| Command | Work dir | EXIT | Log |
| --- | --- | ---: | --- |
| `cmake --build build --target SessionSceneFollowTest -j4 > .../logs/build-02-green.log 2>&1; echo EXIT=$?` | worktree | 0 | build-02-green.log |
| `ctest -R '^SessionSceneFollowTest$' --output-on-failure > .../logs/test-02-green.log 2>&1; echo EXIT=$?` | `build/tests` | 0 | test-02-green.log: 1/1 passed |

Proof the test catches the bug (procedure 4b):

| Command | Work dir | EXIT | Log / note |
| --- | --- | ---: | --- |
| `git diff -- src/core/SessionSceneFollow.cpp > .../logs/fix.patch; echo DIFF_EXIT=$?` | worktree | 0 | fix.patch |
| `git apply -R .../logs/fix.patch; echo APPLY_R_EXIT=$?` | worktree | 0 | product change reverted, tests kept |
| `cmake --build build --target SessionSceneFollowTest -j4 > .../logs/build-03-revert.log 2>&1; echo EXIT=$?` | worktree | 0 | build-03-revert.log |
| `ctest -R '^SessionSceneFollowTest$' --output-on-failure > .../logs/test-03-revert.log 2>&1; echo EXIT=$?` | `build/tests` | 8 | test-03-revert.log: same 4 new tests FAIL, 15 passed |
| `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` | worktree | 0 | product fix restored |
| `cmake --build build --target zene SessionSceneFollowTest SessionFollowTest SessionArrangementRecordTest SessionSchedulerTest SessionPlaybackTest -j4 > .../logs/build-04-green.log 2>&1; echo EXIT=$?` | worktree | 0 | build-04-green.log |
| `ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionArrangementRecordTest|SessionSchedulerTest|SessionPlaybackTest)$' --output-on-failure > .../logs/test-04-family.log 2>&1; echo EXIT=$?` | `build/tests` | 0 | test-04-family.log: 5/5 passed |

Gate table:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4446-port > .../logs/gates-01.log 2>&1; echo EXIT=$?` -> EXIT=0; all 8 gates PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` no new item, `file-length` no new item; `RESULT: PASS`).
- Re-run with this report in the tree before commit: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4446-port > .../logs/gates-02.log 2>&1; echo EXIT=$?` -> EXIT=0; all 8 gates PASS (`RESULT: PASS`, 3 changed files).
- Completion check after commit: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4446-port 4446-port > .../logs/submit-01.log 2>&1; echo EXIT=$?` -> EXIT=0; `RESULT: PASS - submit` (report, clean tree, registered tests and gates all PASS).

## Self-check

- *Test fails without the fix and passes with it.* Yes, proven twice:
  `test-01-red.log` EXIT=8 before the product fix and `test-03-revert.log`
  EXIT=8 with the product diff reverse-applied (tests kept) both show the same
  4 failures; `test-02-green.log` and `test-04-family.log` EXIT=0 with the fix.
- *Deterministic.* Yes. Tests drive `SessionScheduler::processAudio()` with
  injected `SessionClockContext` ticks (`clockAt`/`runTo`, 4-tick deterministic
  step); the two-bar stop horizon (384) and one-bar action time (192) derive
  from the injected `ticksPerBar` and launch/stop quantisation; no sleeps,
  threads or wall clock.
- *Cause and siblings consistent.* Both scene-fire sounding checks share
  `slotStillSounds()` (`:265-268`, used at `:280` and `:349`); all three scene
  fire outcomes checked: Stop sets `Idle`, SwitchScene resets `SlotLaunchState`
  (clearing `pendingTick`), PlayAgain now clears `pendingTick` and restores
  `Playing` (`:329-330`). `evaluateSceneFollow()`'s `rowPlaying` gate is fixed
  through the same predicate; `dueScenePlan()`, `publishColumns()` and
  `sceneOverrides()` are phase-agnostic or display-only. The cell-chain
  `cellPlanFor()` still gates on `Playing` only, a deliberate per-cell contract
  and separate finding, left unchanged.
- *No collateral damage.* Only transient scheduler behaviour changed; no saved
  format, load path, limit or check changed, so old projects load byte-for-byte
  as before. The related family `SessionSceneFollowTest`, `SessionFollowTest`,
  `SessionArrangementRecordTest`, `SessionSchedulerTest`, `SessionPlaybackTest`
  all pass (`test-04-family.log` EXIT=0); the audio-path allocation test
  `theAudioPathDoesNotAllocateWithASceneChainFiring` passes inside the same
  binary.
- *Realtime / undo / commands.* The new predicate is a pure phase comparison
  in the existing fixed-table audio-thread loop; no allocation, lock, wait,
  logging or Qt call added; no control command or undo surface touched.
- *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable: this branch lacked
  both original fix commits (`git merge-base --is-ancestor` EXIT=1) and the RED
  runs reproduce the defect before the fix.
- *Registration and gates.* No new product or test file was added; both changed
  files are existing registered sources (`feature_check.py gates-01.log`
  EXIT=0, `fork-sources` PASS). No header changed.

## Other findings

- `cellPlanFor()` (`src/core/SessionSceneFollow.cpp`) still suppresses a cell's
  own follow chain while its slot is `StopPending`; for fixed-length recording
  takes this means the cell chain cannot fire. That is the documented per-cell
  contract and is noted here as a separate decision, not changed in this port.

FIXED

# Cluster new-p14-51: a failed freeze could leave its region cuts behind

new-p14-51: FIXED

## The finding

The finding (BUG 16) is at `src/core/ControlCommandsRenderBounce.cpp:191-200` (`applyFreeze`, the render-queue path). The
handler checkpointed the track and cut the clips crossing the region's edges (`isolateFreezeRegion`). Only then did it
call `Track::freezeTo`, which can still refuse: `src/core/Track.cpp` returned false for an empty path and for a take that
`SampleBuffer::fromFile` cannot decode. A refusal at that point came after the cuts.

## Verdict: REAL (both region-freeze paths, plus the freeze.tracks sibling), now FIXED

- **Synchronous sibling: `freeze.region` / `freeze.track`.** `freezeRange`, `src/core/ControlCommandsFreeze.cpp:211-228`
  on the base, used the same order: `addJournalCheckPoint()`, then `isolateFreezeRegion()`, then `freezeTo()`.
  `ControlRegistry::runHandler` (`src/core/ControlRegistry.cpp:441-529`) does not roll back a handler that fails. It
  only merges the checkpoints into one step. So a refused `freeze.region` left the cuts in the project and a journal step
  on the undo stack, while its reply said Refused.
- **Async path, as reported: `render.queue_bounce` with freeze_region.** `RenderQueue::applyFinishedBounce`
  (`src/core/RenderQueueBounce.cpp:252-272`) calls `rollbackBounceEdit` (`:93-97`) when the apply fails, and that runs
  `journal->undo()`. The undo puts the clip back. But `ProjectJournal::undo()` (`src/core/ProjectJournal.cpp:136-176`)
  pushes the step onto the redo stack, so the cuts of the failed job wait there: the next `control.redo` (or Ctrl+Y)
  applies cuts from a job that reported failure. The user's earlier redo history is also lost, because the checkpoint
  cleared it. The RED run shows this (`'!journal->canRedo()' returned FALSE`, below).
- **Sibling caller of `freezeTo`: `freeze.tracks`.** `freezeTargets` (`src/core/BatchFreeze.cpp:120-132` on the base)
  checkpointed and froze the targets one by one. When a later take could not be opened, `BatchFreeze::applyAll`
  (`:387-394`) undid the merged step, and the earlier tracks' freezes were left on the redo stack. This is the same
  defect class, without cuts.

## The fix: every fallible check runs before the checkpoint

- `Track::freezeTo()` is split in two, and its behaviour, error texts and callers stay the same
  (`src/core/Track.cpp:1371` freezeTo, `:1384` openFrozenTakeAudio, `:1402` freezeToAudio; `include/Track.h:274-281`):
  - `Track::openFrozenTakeAudio(path, error)` is the fallible part: an empty path, or a file that cannot be decoded.
  - `Track::freezeToAudio(audio, ...)` installs an already-opened take, and refuses only a bad window or a missing buffer.
- New `control::installFreezeTake()` (`src/core/ControlCommandsFreeze.cpp:96-116`, declared in
  `include/ControlBounceSupport.h`) runs these steps in order:
  1. Check the region window.
  2. Open the take's audio.
  3. If both succeed: add the journal checkpoint, make the `isolateFreezeRegion()` cuts, then install the opened buffer
     with `freezeToAudio`. Nothing fallible is left after the cuts.
- Both region paths now call it: `freezeRange` (`src/core/ControlCommandsFreeze.cpp:237`) and `applyFreeze`
  (`src/core/ControlCommandsRenderBounce.cpp:190`). Undo is still one honest step: one checkpoint covers the cuts and
  the freeze, as before.
- `freezeTargets` (`src/core/BatchFreeze.cpp`) opens every target's take before the first checkpoint, then installs
  each one with `freezeToAudio`. A take that cannot be read now fails the batch with no track frozen and no step
  recorded.
- Each file is decoded once, as before: the opened buffer is handed over, not re-read.
- Nothing new runs on the audio thread. The file loads and the cuts were already on the control thread. `freezeToAudio`
  keeps the existing `requestChangesGuard` publish.

## Regression test

`tests/src/core/RenderQueueFreezeRefusalTest.cpp` is a new file, because adding a case to `ControlRenderJobTest.cpp`
took that file over Gate 7: gates-1.log has `FAIL file-length NEW: ... ControlRenderJobTest.cpp (526)`. The test binary
is its own render child, as ControlRenderJobTest and BatchFreezeTest do.

- `unreadableRegionTakeFailsBeforeAnyCut`:
  1. Queues a freeze_region over [48, 96) of a one-bar clip.
  2. When RenderQueue publishes "applying" (a synchronous `TaskCenter::changed` on the main thread, just before the
     staged file is installed and applied), the test overwrites the staged take with bytes that are not audio.
  3. It asserts:
     - the job failed;
     - the track is not frozen;
     - it still has 1 clip;
     - the top journal serial is unchanged;
     - `!journal->canRedo()`;
     - after a `control.redo` there is still 1 clip.
- `unreadableBatchTakeFreezesNothing`:
  1. Runs `freeze.tracks` on two tracks.
  2. When every target is Rendered (measured, not yet installed), the test damages the last target's staged take.
  3. It asserts:
     - the batch failed;
     - neither track is frozen;
     - the serial is unchanged;
     - `!journal->canRedo()`;
     - after a `control.redo` neither track is frozen.

Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p14-51.r1/logs/`). `P` below is the explicit list
`include/ControlBounceSupport.h include/Track.h src/core/ControlCommandsFreeze.cpp src/core/ControlCommandsRenderBounce.cpp src/core/Track.cpp src/core/BatchFreeze.cpp`
(under zsh the delegate expanded it as `${=P}`).

| Step | Command | EXIT |
|---|---|---|
| first RED (case then inside ControlRenderJobTest) | `cmake --build build --target zene ControlRenderJobTest -j4` (build-1.log) / `ctest -R ControlRenderJobTest` (test-1.log) | 0 / 8, `'!journal->canRedo()' returned FALSE` |
| family after the region fix | `cmake --build build --target zene ControlRenderJobTest FreezeRegionRepairTest BatchFreezeTest FrozenTakeHandoffTest FrozenTakeRoundTwoTest MixerBusFreezeTest MixerBusFreezeMenuTest ControlVerbInverseTest AutomationRenderAllocationTest -j4` (build-3.log) | 0 |
| family after the region fix | `ctest -R "ControlRenderJob\|Freeze\|Frozen\|ControlVerbInverse\|AutomationRenderAllocation" --output-on-failure` (test-3.log) | 8: 11/12 pass, 2 of them Skipped; the one failure is `ControlFreezeCommandsTranscript` (see Other findings) |
| final GREEN, all product changes | `cmake --build build --target zene RenderQueueFreezeRefusalTest BatchFreezeTest ControlRenderJobTest -j4` (build-12.log) / `ctest -R "RenderQueueFreezeRefusal\|BatchFreeze\|ControlRenderJob" --output-on-failure` (test-12-green.log) | 0 / 0 (3/3 passed) |
| revert the whole product change | `git diff 3436a808b6 -- $P > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED | `cmake --build build --target zene RenderQueueFreezeRefusalTest -j4` (build-13-red.log) / `ctest -R RenderQueueFreezeRefusal --output-on-failure` (test-13-red.log) | 0 / **8**: both cases `FAIL! ... '!journal->canRedo()' returned FALSE` (lines 159 and 199) |
| re-apply | `git apply logs/fix.patch` (`git diff 3436a808b6 -- $P \| cmp - logs/fix.patch` matched afterwards) | 0 |
| GREEN | `cmake --build build --target zene RenderQueueFreezeRefusalTest -j4` (build-14-green.log) / `ctest -R RenderQueueFreezeRefusal --output-on-failure` (test-14-green.log) | 0 / **0** (`100% tests passed out of 1`) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-5.log) | 0, every row PASS |

Earlier proof runs of the region case alone (build-9/10/11 and test-9/10/11, red EXIT 8 / green EXIT 0) are also in the
log folder.

## Self-check

- **Fails without the fix, passes with it:** red ctest EXIT=8 (test-13-red.log). Both cases fail at
  `!journal->canRedo()`, lines 159 and 199. Green ctest EXIT=0 (test-14-green.log). The whole product diff against the
  base was reverted and re-applied (EXIT 0 / 0), with `zene` and the test rebuilt each time (build-13/14).
- **Deterministic:**
  - The damage is injected at synchronous seams that already exist. `TaskCenter::changed` is emitted on the main
    thread from `TaskCenter::progress` (`src/core/TaskCenter.cpp:75-83`, `:161-171`):
    - when RenderQueue sets phase "applying" (`src/core/RenderQueueBounce.cpp:256-258`);
    - when BatchFreeze reports its last Rendered target (`src/core/BatchFreeze.cpp` reportProgress / applyAll).
  - The waits are `QEventLoop`s that quit on the `TaskCenter::changed` emitted by `doFinish`
    (`src/core/TaskCenter.cpp:180-193`). The job state is set before it: `RenderQueue::finishBounceJob`, and
    `BatchFreeze::settle` once `inFlight == 0`.
  - There is no timer, no sleep and no polling interval. The render child writes fixed silent frames.
- **At the cause and complete:**
  - The cause was fallible work after an edit. Every fallible step now runs before the checkpoint.
  - Callers of what changed:
    - `isolateFreezeRegion` had only the two region paths as callers, and both now go through `installFreezeTake`.
    - `freezeTo` callers: `BatchFreeze` is fixed as above. The test callers (FreezeRegionRepairTest,
      FrozenTakeHandoffTest, ControlVerbInverseTest, AutomationRenderAllocationTest) keep the unchanged `freezeTo`
      contract and pass (test-3.log, test-12-green.log).
  - Sibling commands in the command files I changed:
    - `freeze.region` / `freeze.track`: fixed (`installFreezeTake`).
    - `freeze.tracks`: fixed (`freezeTargets`).
    - `freeze.unfreeze`: `Track::unfreeze` opens no file and cannot refuse.
    - `freeze.bus`: `MixerBusFreeze.cpp:224` opens the take before anything changes. It does not use `freezeTo`.
    - `freeze.unfreeze_bus`: opens no file.
    - `bounce.in_place`: renders only, and journals nothing (`ControlCommandsFreeze.cpp` bounceInPlace).
    - `bounce.land` (`ControlCommandsBounceLand.cpp:60-106`): renders before any step, and its only edit (landing a
      track) loads no take through `freezeTo`. It is unaffected.
- **No collateral damage:**
  - Project load uses `Track::loadFrozenTake`, which is unchanged and does not call `freezeTo`.
  - Saved data and formats are unchanged.
  - No limit or check was added. The window check and the decode check already existed and only run earlier.
  - Error texts are the same.
  - A batch now holds its N decoded takes a moment earlier (before the installs instead of during them). The tracks
    hold those buffers after the freeze anyway.
  - No control command was added (the ControlCommandsSnapshot canary is untouched).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable (verdict FIXED). The queue's existing rollback, cited above, only
  half covered the async path, and the sync path had no rollback.
- **Not covered by a test:** the synchronous `freeze.region` path has no seam between its render and its install, so
  no test drives an unreadable take through it. It runs the same `installFreezeTake` that the async case covers.

Delegation: Haiku ran the first RED build and test (build-1/test-1), the family build and tests (build-3/test-3), and the
first red/green proof (build-4/5, test-4/5). Its full `cmake --build build` attempt was refused by the build guard
(build-2.log, EXIT 97). Haiku's start budget (5) then ran out, so DeepSeek ran the three later red/green proof runs
(build-6..14, test-6..14) and I copied its logs into the log folder. Sonnet was unavailable this session. I did the
diagnosis, the design, the product code and the tests myself, because each change was small and already in my context.

## Other findings

- `ControlFreezeCommandsTranscript` (ctest #884) fails in this build tree: test-3.log ends with "no audible instrument
  in this build: Skipped, never Passed", and plugin.list shows 0 loadable instruments. The transcript stops before any
  freeze command is sent, so this change is not involved. Its sibling transcripts #885/#886 report the same condition
  as Skipped, but #884 counts it as Failed (a missing skip return code?). I did not run it on the base to compare.
- Other uses of the same rollback-by-undo pattern (for example `rollbackBounceEdit` for bounce_land, flatten and
  range_bounce) would leave a redo step if their apply failed after an edit. I found no fallible step after the edit in
  those paths, so I did not change them.

FIXED

# Cluster new-p14-51: a failed freeze could leave its region cuts behind

new-p14-51: FIXED

## The finding

The finding (BUG 16) is at `src/core/ControlCommandsRenderBounce.cpp:191-200` (`applyFreeze`, the render-queue path). The
handler checkpointed the track and cut the clips crossing the region's edges (`isolateFreezeRegion`). Only then did it
call `Track::freezeTo`, which can still refuse: `src/core/Track.cpp` returned false for an empty path and for a take that
`SampleBuffer::fromFile` cannot decode. A refusal at that point came after the cuts.

## Verdict: REAL (both freeze paths), now FIXED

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
- Both freeze paths now call it: `freezeRange` (`src/core/ControlCommandsFreeze.cpp:237`) and `applyFreeze`
  (`src/core/ControlCommandsRenderBounce.cpp:190`). Undo is still one honest step: one checkpoint covers the cuts and
  the freeze, as before.
- The file is decoded once, as before: the opened buffer is handed over, not re-read.
- Nothing new runs on the audio thread. The file load and the cuts were already on the control thread. `freezeToAudio`
  keeps the existing `requestChangesGuard` publish.

## Regression test

`tests/src/core/RenderQueueFreezeRefusalTest.cpp` has one case, `unreadableRegionTakeFailsBeforeAnyCut`. It is a new
file because adding the case to `ControlRenderJobTest.cpp` took that file over Gate 7: gates-1.log has
`FAIL file-length NEW: ... ControlRenderJobTest.cpp (526)`.

What the test does:
1. Queues a freeze_region over [48, 96) of a one-bar clip. The test binary acts as the render child, as
   ControlRenderJobTest does.
2. When RenderQueue publishes the "applying" phase (a synchronous `TaskCenter::changed` on the main thread, just
   before the staged file is installed and applied), the test overwrites the staged file with bytes that are not audio.
3. It then asserts:
   - the job failed;
   - the track is not frozen;
   - it still has 1 clip;
   - the top journal serial is unchanged;
   - `!journal->canRedo()`;
   - a `control.redo` still leaves 1 clip.

Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p14-51.r1/logs/`):

| Step | Command | EXIT |
|---|---|---|
| first RED (test then inside ControlRenderJobTest) | `cmake --build build --target zene ControlRenderJobTest -j4` (build-1.log) / `ctest -R ControlRenderJobTest` (test-1.log) | 0 / 8, `FAIL! ... '!journal->canRedo()' returned FALSE` |
| family after fix | `cmake --build build --target zene ControlRenderJobTest FreezeRegionRepairTest BatchFreezeTest FrozenTakeHandoffTest FrozenTakeRoundTwoTest MixerBusFreezeTest MixerBusFreezeMenuTest ControlVerbInverseTest AutomationRenderAllocationTest -j4` (build-3.log) | 0 |
| family after fix | `ctest -R "ControlRenderJob\|Freeze\|Frozen\|ControlVerbInverse\|AutomationRenderAllocation"` (test-3.log) | 8: 11/12 pass, 2 of them Skipped; the one failure is `ControlFreezeCommandsTranscript` (see Other findings) |
| final GREEN | `cmake --build build --target zene RenderQueueFreezeRefusalTest -j4` (build-9.log) / `ctest -R RenderQueueFreezeRefusal` (test-9-green.log) | 0 / 0 |
| revert fix | `git diff HEAD -- include/ControlBounceSupport.h include/Track.h src/core/ControlCommandsFreeze.cpp src/core/ControlCommandsRenderBounce.cpp src/core/Track.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED | `cmake --build build --target zene RenderQueueFreezeRefusalTest -j4` (build-10-red.log) / `ctest -R RenderQueueFreezeRefusal --output-on-failure` (test-10-red.log) | 0 / **8**: `FAIL! : RenderQueueFreezeRefusalTest::unreadableRegionTakeFailsBeforeAnyCut() '!journal->canRedo()' returned FALSE. Loc: RenderQueueFreezeRefusalTest.cpp(156)` |
| re-apply | `git apply logs/fix.patch` (byte-identical to the diff afterwards: `cmp` matched) | 0 |
| GREEN | `cmake --build build --target zene RenderQueueFreezeRefusalTest -j4` (build-11-green.log) / `ctest -R RenderQueueFreezeRefusal --output-on-failure` (test-11-green.log) | 0 / **0** (`100% tests passed out of 1`) |
| ControlRenderJobTest with the fix (file unchanged from base) | `ctest -R "RenderQueueFreezeRefusal\|ControlRenderJob"` (test-6-green.log) | 0 (2/2) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-4.log) | 0, every row PASS |

## Self-check

- **Fails without the fix, passes with it:** red ctest EXIT=8 (test-10-red.log, assertion
  `!journal->canRedo()` at line 156). Green ctest EXIT=0 (test-11-green.log). The patch was reverted and re-applied with
  the exact commands above, both EXIT=0, with a full rebuild of `zene` and the test each time (build-10/11 logs).
- **Deterministic:**
  - The damage is injected at a synchronous seam that already exists: `TaskCenter::changed` is emitted on the main
    thread when RenderQueue sets phase "applying" (`src/core/RenderQueueBounce.cpp:256-258`, `TaskCenter.cpp:75-83`).
  - The wait is a `QEventLoop` that quits on the `TaskCenter::changed` emitted by `doFinish`
    (`src/core/TaskCenter.cpp:180-193`). `RenderQueue::finishBounceJob` sets the job state before that emit.
  - There is no timer, no sleep and no polling interval, and the render child writes fixed silent frames.
- **At the cause and complete:**
  - The cause was fallible work after the arrangement edit. Every fallible step now runs before the checkpoint, in one
    shared function.
  - Callers checked:
    - `isolateFreezeRegion` had only the two freeze paths as callers. Both now go through `installFreezeTake`.
    - `freezeTo` callers keep their behaviour: `BatchFreeze.cpp:126` (whole-track, no cuts) and the tests in
      FreezeRegionRepairTest, FrozenTakeHandoffTest, ControlVerbInverseTest and AutomationRenderAllocationTest all
      pass (test-3.log).
  - Siblings: `MixerBusFreeze.cpp:224` already loads its take before it changes anything. `applyBounceLand`,
    `applyFlatten` and `applyRangeBounce` make no cut before a fallible step.
- **No collateral damage:**
  - Project load uses `Track::loadFrozenTake` (`src/core/Track.cpp`), which is unchanged and does not call `freezeTo`.
  - Saved data and formats are unchanged.
  - No limit or check was added. The window check and the decode check already existed and only run earlier.
  - Error texts are the same.
  - No control command was added (the ControlCommandsSnapshot canary is untouched).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable (verdict FIXED). The queue's existing rollback, cited above, only
  half covered the async path, and the sync path had no rollback.

Delegation: Haiku ran the first RED build and test (build-1/test-1), the family build and tests (build-3/test-3), and the
first red/green proof (build-4/5, test-4/5). Its full `cmake --build build` attempt was refused by the build guard
(build-2.log, EXIT 97). Haiku's start budget (5) then ran out, so DeepSeek ran the two red/green proof runs on the final
test (build-6..11, test-6..11) and I copied its logs into the log folder. Sonnet was unavailable this session. I did the
diagnosis, the design, the product code and the test myself, because the change was small and already in my context.

## Other findings

- `ControlFreezeCommandsTranscript` (ctest #884) fails in this build tree: test-3.log ends with "no audible instrument
  in this build: Skipped, never Passed", and plugin.list shows 0 loadable instruments. The transcript stops before any
  freeze command is sent, so this change is not involved. Its sibling transcripts #885/#886 report the same condition
  as Skipped, but #884 counts it as Failed (a missing skip return code?). I did not run it on the base to compare.

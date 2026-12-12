ALREADY-FIXED

# cluster new-p16-10: a failed regional freeze can leave source clips split

new-p16-10: ALREADY-FIXED (by commit 649f2cf1c8, cluster new-p14-51, an ancestor of this branch)

## The finding
`src/core/ControlCommandsFreeze.cpp:206` (historical): freeze.region split the clips crossing the region's
edges, then called `Track::freezeTo`, which opened the rendered file. If that file had become unreadable,
`freezeTo` refused after the cuts, and the clips stayed split.

## Evidence that this branch no longer does that
- `src/core/ControlCommandsFreeze.cpp:237`: `freezeRange` (the shared body of freeze.track and
  freeze.region) installs the take only through `control::installFreezeTake`.
- `src/core/ControlCommandsFreeze.cpp:96-116`: `installFreezeTake`:
  - checks the region window first (`:100`);
  - then opens the take's audio with `Track::openFrozenTakeAudio` and returns false while nothing is
    edited yet (`:107-108`);
  - only after that adds the journal checkpoint (`:109`) and cuts the clips (`:114`, `isolateFreezeRegion`);
  - finally installs the already-opened buffer with `Track::freezeToAudio` (`:115`).
- `src/core/Track.cpp:1402-1442`: `freezeToAudio` has exactly two refusal paths, and both are ruled out
  before the cuts:
  1. an invalid region window (`:1405`). `installFreezeTake` has already tested the same
     `start`/`rendered.range.end` pair at `:100`.
  2. a null or empty buffer (`:1410`). `openFrozenTakeAudio` (`Track.cpp:1384-1398`) never returns one.
  From that point the take is an in-memory `SampleBuffer`, so the file disappearing later cannot fail the
  install. In short, no path makes the cuts and then refuses.
- Sibling paths:
  - The queued freeze (`render.queue_bounce` `freeze_region`) goes through the same `installFreezeTake`
    (`src/core/ControlCommandsRenderBounce.cpp:190`).
  - The batch freeze (`src/core/BatchFreeze.cpp:126,134`) is whole-track only, so it makes no cuts. It
    opens every take before the first install.
- `git merge-base --is-ancestor 649f2cf1c8 HEAD` printed ANC=0, so the fix is on this branch. That commit
  ("fix(freeze): refuse an unreadable take before the region cuts (cluster new-p14-51)") split `freezeTo` into
  `openFrozenTakeAudio` and `freezeToAudio`, and it added `tests/src/core/RenderQueueFreezeRefusalTest.cpp`.
- The existing regression test `RenderQueueFreezeRefusalTest::unreadableRegionTakeFailsBeforeAnyCut`
  (`tests/src/core/RenderQueueFreezeRefusalTest.cpp:128-162`) tests exactly this case:
  - it damages the staged take at the "applying" seam, after the render and before the install;
  - it asserts that the job fails, the track is not frozen, the clip count stays 1 (no split), the
    journal gains no step, and nothing is left on the redo stack.

## Commands run (this session)
- `cmake --build build --target zene RenderQueueFreezeRefusalTest FreezeRegionRepairTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?`: EXIT=0
- `cd build/tests && ctest -R 'RenderQueueFreezeRefusalTest|FreezeRegionRepairTest' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?`: EXIT=0
  (`#44 RenderQueueFreezeRefusalTest ... Passed`, `#171 FreezeRegionRepairTest ... Passed`, `100% tests passed out of 2`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?`: EXIT=0.
  Every gate passed (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length); RESULT: PASS.

`logs/` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-10.r1/logs`.

No product code or tests were changed. No new regression test was added, because the defect is absent and
the existing test above already covers it.

Delegation: Haiku built zene plus the two freeze test targets, ran their ctest family and ran feature_check,
then reported the exit codes; I checked the test and gate tails in the logs myself. The diagnosis needed only
three reads, so I did it myself. Sonnet was not used: there was no fix or test to write.

## Self-check
- **Fails with the product change reverted, passes with it:** this session changed no product code, so there
  is nothing to revert. The covering test is `RenderQueueFreezeRefusalTest`. Its red/green proof belongs to
  the commit that fixed the bug: `docs/qwen-fixes-2026-10/cluster-new-p14-51.md:102-104` records red ctest
  EXIT=8 with that commit's product diff reverted and green ctest EXIT=0 with it re-applied. I did not rerun
  that red run here. On this branch the test passes (test-1.log, EXIT=0).
- **Deterministic:** the test uses no clock and no sleep.
  - The render child is the test binary itself (`fakeRender`), which writes silence.
  - The damage happens in a synchronous `TaskCenter::changed` hook when the job's phase is "applying"
    (`RenderQueueFreezeRefusalTest.cpp:144-151`).
  - `waitForJob` leaves its event loop on the queue's own completion signal (`:94-102`).
- **At the cause and complete:** every path that makes region cuts goes through `control::installFreezeTake`.
  - freeze.region / freeze.track: `ControlCommandsFreeze.cpp:237`.
  - The queued freeze_region: `ControlCommandsRenderBounce.cpp:190`.
  - `installFreezeTake` opens the audio (`ControlCommandsFreeze.cpp:107-108`) before the checkpoint (`:109`)
    and the cuts (`:114`).
  - `freezeToAudio`'s only two refusals (`Track.cpp:1405`, `:1410`) are ruled out before the cuts (`:100`,
    and `openFrozenTakeAudio` at `Track.cpp:1392-1396` never returns a null or empty buffer).
  - BatchFreeze is whole-track only, makes no cuts, and opens every take first (`BatchFreeze.cpp:126,134`).
- **No collateral damage:** the diff touches only this report (no product, test or data-format change), so
  project loading and every limit are exactly as before. feature_check RESULT: PASS (gates-1.log, EXIT=0).
- **ALREADY-FIXED evidence:** `src/core/ControlCommandsFreeze.cpp:105-115` (the take is opened before the
  checkpoint and the cuts) and `src/core/Track.cpp:1402-1414`. The fix came in commit 649f2cf1c8 (cluster
  new-p14-51), and `git merge-base --is-ancestor 649f2cf1c8 HEAD` gave ANC=0.

## Other findings
None.

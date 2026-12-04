FIXED

# cluster new-p11-66: a transport jump inside a block used stale automation for the rest of the block

new-p11-66: FIXED (round 3 implements the reviewer's diagnostic-checkpoint design on top of rounds 1-2)

## Verdict: REAL

- `Song::processNextBuffer()` builds every sample-accurate automation ramp once, at the block's start position (the
  `buildAutomationRamps(...)` call before the tick loop). `AutomatableModel::prepareValueBufferForRender()` reads that ramp
  for every frame of the period. Before this cluster, nothing rebuilt it when the play head moved mid-block:
  - a loop wrap (`enforceLoop` -> `Timeline::setTicks`, `include/Timeline.h:54`);
  - a GUI seek, which calls `Timeline::setTicks` directly, unsynchronised, at any moment
    (`src/gui/editors/TimeLineWidget.cpp:524`).
- The code listed this as limitation 5 of sample accuracy. It is not on the AGENTS.md "by design" list.
- The RED runs below measure it for seeks, and the round-1 RED runs measured it for wraps.

## Round 3: the reviewer's points and the checkpoint design, item by item

1. **A seek keeps its zero offset.** In `Song::processNextBuffer()`, the end-of-stretch `timeline.setFrameOffset(...)` is now
   `settleStretchFrameOffset(rampTicks, frameOffsetInTick)` (`src/core/Song.cpp`, after `enforceLoop`). It writes the offset
   only when the play position still equals `rampTicks`. After a seek it leaves the 0 that `Timeline::setTicks` set, so:
   - the seek takes effect at the next stretch's first frame, a tick start, at the destination tick itself;
   - a seek during the last stretch starts the next block at the destination with offset 0, and every frame of this block
     stays on the old position.

   The round-2 post-loop rebase and its `lastStretch*` state are deleted. Loop wraps are unchanged: they land at a tick start
   in the whole-tick branch, before the per-stretch check.
2. **The hold pass touches no clips.**
   - `AutomatableModel::linkRampTarget()` and `nextRampTarget()`, with `m_nextRampTarget` and `m_rampTargetGeneration`, form
     a render-thread-only intrusive list.
   - `Song::m_rampTargets` (a `RampTargetList`) is reset at the start of `buildAutomationRamps`, before any early return, by
     setting `head = nullptr` and incrementing `generation`.
   - Every delivery (publish, splice or begin) links its model. The generation stamp prevents linking a model twice into one
     list.
   - On a jump, `rebaseAutomationRampsAfterJump(expectedTicks, atFrame, framesPerPeriod, frameOffsetInTick)` calls
     `holdRampTargets()`, which walks the list and calls `rebaseAutomationRamp(atFrame, nullptr)`, i.e. `holdFrom`. It takes
     no `RenderLock`, reads no `objects()` and allocates nothing.
   - The round-1/2 `holdClipTargets` pass and the second `deliverClipRamp` pass are gone from the jump path.
3. **The destination splice runs inside the per-tick pass's existing lock.**
   - `rebaseAutomationRampsAfterJump` records a pending `AutomationRampSplice` (jump frame, frames left, framesPerTick,
     frame offset in tick, target list, and the global automation track to skip).
   - `Song::processAutomations()` takes the request and clears it at its very start, before any early return, so only the
     tick start that follows the jump uses it.
   - The request is passed only on the song's own top-level read, through `fillAutomatedValuesSpliced()`. The
     scratch-overflow retry re-splices the same tail, which gives the same result. The pattern store, its nested reads and
     `applyRelativeClips` get no request.
   - `TrackContainer::collectAutomatedValues()` has a new optional `splice` argument. Inside the `RenderLock` it already holds
     (`src/core/TrackContainer.cpp`, after `valueAt`), it unconditionally calls `Song::spliceAutomationRampLocked()`. That
     function applies the block build's own filters: `clipPublishesRamp`, the latency `shiftBlock`, and the start-position
     check. It then builds the ramp with the shared lock-free `deliverClipRampLocked()` and delivers it as a rebase.
   - The jump handling constructs zero `RenderLock`s of its own.
   - My addition: the splice skips the song's global automation track (`AutomationRampSplice::skipTrack`). The per-tick read
     gathers that track but the block build does not, so a splice there would give targets a ramp for the rest of one block
     that the next block would not carry on.
4. **The prefix is computed at render time.**
   - `rebaseAutomationRamp()` on a model with no ramp this period records only the ramp and `m_automationRampFrom`
     (`beginAutomationRampAt`). The round-2 prefix value is deleted.
   - `prepareValueBufferForRender()` routes the ramp case to `writeAutomationRampBuffer()`. When `from > 0`, that first runs
     the ordinary path, `fillValueBufferOrdinary()`, and fills the prefix with `m_renderValue` when the ordinary path has no
     per-sample data. It then overwrites frames `[from, length)` with the ramp and sets `m_hasSampleExactData`.
   - The ordinary path is the pre-existing code moved verbatim into `fillFromControllerBuffer`, `fillFromOwnController`,
     `fillFromLinkedController` and `fillValueBufferOrdinary` (each CCN <= 10, statement order kept).
   - A ramp published at the block start has `from == 0` and fills every frame from the ramp, exactly as before.
5. **Seek coverage and the allocation proof.**
   - New `tests/src/core/AutomationRampSeekTest.cpp` covers three seek cases and `theJumpPathAllocatesNothing`. That case
     counts allocations across `processNextBuffer()` and `valueBuffer()` over 16 periods, each driving a loop wrap AND a seek
     through the jump path. It asserts that the wrap and the seek happened and that a ramp was published.
   - The loop-wrap coverage is kept in `AutomationRampJumpTest.cpp`.
   - The shared fixture moved to `tests/src/core/AutomationRampJumpSupport.h`, so each file stays under 500 lines.
   - Seeks are driven by the committed LMMS_TESTING seam `Song::setTickStretchProbeForTest()` (commit 2a5fcde8c3), which calls
     `Timeline::setTicks` at the end of a chosen stretch, as the GUI does.

Realtime: everything new on the render thread is pointer and integer writes on existing members, stack `AutomationRamp`
copies, a list walk over models already delivered to, and `std::fill_n` on the model's existing buffer. Nothing allocates,
frees, locks, waits or logs. The allocation case measures 0. TSan does not run on this box, so the thread safety is argued
from the design:
- The target list and the pending request are touched only on the render thread.
- The list is reset at every block build and walked only later in the same `processNextBuffer`. Models are destroyed under
  the engine's change lock, never during a period, so the list never outlives its block.
- The seek itself remains the GUI's unsynchronised `setTicks` write, which is pre-existing (see Other findings).

Product files changed in round 3: `include/AutomatableModel.h`, `src/core/AutomatableModel.cpp`, `include/Song.h`,
`src/core/Song.cpp`, `include/TrackContainer.h`, `src/core/TrackContainer.cpp`. Docs: `docs/SAMPLE-ACCURATE-AUTOMATION.md`
item 5, and the comment item 5 in `src/core/ControlReversibilityTableAutomationRamp.cpp` (comment only). Registration:
- `tests/upstream-modifications.txt` (six round-3 lines);
- `tests/fork-sources.txt` and `tests/all-sources.txt` (the new test file and header);
- `tests/CMakeLists.txt` (the `AutomationRampSeekTest` entry and offscreen environment).

## Regression tests

Common settings: 900 BPM, 61.25 frames per tick, 256-frame period. Stretches start at frames 0, 62, 123, 184 and 245.

`tests/src/core/AutomationRampSeekTest.cpp` (new):
- `aSeekIntoAClipWithoutARampFollowsItFromTheNextStretch`: the clip starts at tick 300 and the block at tick 10, so no ramp is
  published at the start. The probe seeks to tick 400 after stretch 0. The test asserts:
  - the target's ramp follows the clip from tick 400 for frames 62 and later;
  - its value buffer matches that curve for frames 62 and later;
  - frames 0-61 equal the value buffer of a twin target. The twin's clip is identical but has RampSetting Off, so its buffer
    is the ordinary path for the same per-tick writes;
  - the twin has no ramp.
- `aSeekInsideABlockFollowsTheDestinationFromTheNextStretch`: the block starts at tick 499 inside the clip, and the probe
  seeks to tick 800 after the stretch at frame 62. Frames 0-122 follow the curve from tick 499; frames 123-255 follow it from
  tick 800, not 801.
- `aSeekDuringTheLastStretchStartsTheNextBlockAtTheDestination`: the probe seeks to tick 800 during the last stretch (frame
  245). The test asserts:
  - the whole block equals the block-start `writeBlockRamp`;
  - afterwards the play position is 800 and the frame offset is 0;
  - the next block's ramp follows the curve from tick 800 at frame 0.
- `theJumpPathAllocatesNothing`: 0 allocations and 0 frees over 16 periods, each with a wrap and a seek.

`tests/src/core/AutomationRampJumpTest.cpp` (rounds 1-2, kept): `aLoopWrapInsideABlockFollowsTheLoopStartCurve`,
`aWrapOutOfAClipHoldsTheValueBeforeTheJump`, `aBlockWithoutAJumpKeepsItsRamp`.

## Commands and EXIT codes, round 3 (logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-66.r3/logs)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (round-3 tests, round-2 product) | `cmake --build build --target zene AutomationRampJumpTest AutomationRampSeekTest -j4` | 02-build.log (01 was the same command before cmake knew the new target: EXIT 2, "No rule to make target") | 0 |
| RED run | `cd build/tests && ctest -R '^AutomationRamp(Jump\|Seek)Test$' --output-on-failure` | 03-test-red.log | 8 |
| GREEN build (final product diff) | `cmake --build build --target zene AutomationRampJumpTest AutomationRampSeekTest -j4` | 14-build.log | 0 |
| GREEN run | same ctest | 15-test.log | 0 (`100% tests passed out of 2`) |
| 4b revert | `git diff -- include/AutomatableModel.h src/core/AutomatableModel.cpp include/Song.h src/core/Song.cpp include/TrackContainer.h src/core/TrackContainer.cpp > .../r3/logs/fix.patch && git apply -R .../r3/logs/fix.patch` | - | 0 |
| build without fix | same build | 16-build-reverted.log | 0 |
| test without fix | same ctest | 17-test-reverted.log | 8 |
| 4b re-apply | `git apply .../r3/logs/fix.patch` | - | 0 |
| build with fix + family (22 targets) | `cmake --build build --target zene AutomationRampJumpTest AutomationRampSeekTest SampleAccurateAutomationTest AutomationPreFirstValueTest AutomationRenderLockTest AutomatableModelTest DelayLfoAutomationTest AutomationModesTest ControlAutomationScriptTest ControlAutomationModesTest AutomationRenderAllocationTest AutomationScratchWorkTest AutomationPrepassProofTest AutomationLanesTest AutomationLaneChildrenTest AutomationWriteToEndTest AutomationThinTest AudioAutomationToolsTest AutomationModeMenuTest AutomationEditorEditingTest AutomationClipDisconnectTest AutomationLaneChildGuiTest AutomationTrackTest -j4` | 18-build-reapplied-family.log | 0 |
| test with fix | same ctest | 19-test-reapplied.log | 0 (`100% tests passed out of 2`) |
| family | `cd build/tests && ctest -R 'Automation\|Automatable' --output-on-failure` | 20-test-family.log | 0 (`100% tests passed out of 25`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 21-feature-check.log | 0 (`RESULT: PASS`) |

`fix.patch` matched the final product diff byte for byte (`cmp` exit 0, checked after the re-apply).

There are other logs in this folder. Logs 04-13 are Sonnet's runs of an earlier version of the product diff: the same diff
minus the global-track skip, which I added after review. Every number in this report comes from logs 14-21. The
`build-*.log`, `test-*.log` and `gates-*.log` files predate this session's work; I did not use them.

RED output, without the round-3 product change (17-test-reverted.log; 03-test-red.log is identical). AutomationRampJumpTest
passed, and in AutomationRampSeekTest `theJumpPathAllocatesNothing` passed:
```
FAIL!  : AutomationRampSeekTest::aSeekIntoAClipWithoutARampFollowsItFromTheNextStretch() 'bad.isEmpty()' returned FALSE. (ramp from the jump (destination curve): frame 62 reads 0.101, expected 0.1 (tolerance 1e-05))
FAIL!  : AutomationRampSeekTest::aSeekInsideABlockFollowsTheDestinationFromTheNextStretch() 'bad.isEmpty()' returned FALSE. (from the jump (destination curve): frame 123 reads 0.80100006, expected 0.8 (tolerance 1e-05))
FAIL!  : AutomationRampSeekTest::aSeekDuringTheLastStretchStartsTheNextBlockAtTheDestination() 'untouched.isEmpty()' returned FALSE. (the block with a seek in its last stretch: frame 245 reads 0.80000001, expected 0.50300002 (tolerance 1e-06))
```

Gate table (21-feature-check.log):
```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Not done:
- A whole-tree build. I built `zene` and the 22 automation-family targets; `PatternStoreTest` and `TrackContainerTest` do not
  exist as targets in this tree.
- Other CI platforms (MSVC, macOS, Qt 5) were assessed by reading the code only. The new code is standard C++ (`std::clamp`,
  `std::fill_n`, `[[maybe_unused]]`, `std::uint64_t`) and uses no Qt-6-only API.

## Self-check

- **The test fails with the product change reverted and passes with it.** I reverted the round-3 product diff with
  `git apply -R .../r3/logs/fix.patch` (EXIT 0) and rebuilt (16-build-reverted.log, EXIT 0). The tests then gave EXIT 8
  (17-test-reverted.log): all three seek cases failed, with the FAIL! lines above. After `git apply` (EXIT 0) and a rebuild
  (18, EXIT 0), they gave EXIT 0 (19-test-reapplied.log). The loop-wrap cases pass in both runs, and their round-1 RED runs
  are r1 logs 34/36.
- **The tests are deterministic.** They use no clock, sleeps or threads. Each test stops the device thread and drives every
  period itself (`incrementPeriodCounter` and `processNextBuffer`). Seeks are injected through the LMMS_TESTING seam
  `Song::setTickStretchProbeForTest()` at a chosen stretch, checked to have fired exactly once. Tempo, loop, start tick,
  clips and curves are constants. RAII guards clear the probe and restore the transport.
- **The fix is at the cause and complete.** Callers and siblings checked:
  - Every move of the play head inside a block now takes effect at a tick start and is checked before the stretch it starts:
    the song, pattern and MIDI-clip loops (`enforceLoop`, whole-tick branch) and a GUI or control-thread `setTicks`.
  - The period-start loop correction and the Link re-lock run before the block build, so they need no rebase.
  - `processAutomations` has one caller path for the request: the song read. The pattern store, nested pattern reads and
    relative clips get none.
  - `collectAutomatedValues`'s other callers (the TrackContainer and PatternStore `fillAutomatedValues`) pass no request, so
    their behaviour is unchanged.
  - The splice uses the block build's own filters (`clipPublishesRamp`, `shiftBlock`, the start position, the Off gate and
    the per-target pre-first value through `deliverToTargets`). With the global-track skip it covers the same clip set.
  - `rebaseAutomationRamp` covers all three model states: a block-start ramp, a ramp begun at an earlier jump, and no ramp.
  - The other ramp publisher, `ModulationLayer.cpp:660`, goes through `publishAutomationRamp`, which resets `from` to 0.
    Modulated models are not linked into the list, so a jump never touches them.
- **No collateral damage.**
  - No saved data, serialization, project format or control command changed.
  - With no jump, `settleStretchFrameOffset` writes the offset exactly as before, the request stays inactive, `from` stays 0,
    and `fillAutomatedValuesSpliced` calls the original `fillAutomatedValues`. `aBlockWithoutAJumpKeepsItsRamp` pins that.
  - The ordinary value-buffer path was moved without changing a statement or its order, so every non-ramp model is computed
    as before. The 25-test family, including AutomatableModelTest, AutomationRenderAllocationTest and DelayLfoAutomationTest,
    passes (20-test-family.log).
  - No limit or check that could reject a caller was added.
- **Sibling commands** (automation.add_point, add_trim, clear, draw_shape, editor_mode, get_state, lane_add,
  lanes_set_collapsed, last_touched, latency_compensation, mode_set, move_point, ramp_get, ramp_set, record_mode_set):
  - The only change in a command-table file is the comment in `ControlReversibilityTableAutomationRamp.cpp`. No row string,
    class, handler or the ControlCommandsSnapshot changed.
  - These commands act on the control thread and reach the render through the same ramp build. The splice applies the same
    `clipPublishesRamp` predicate (which `ramp_set` and `latency_compensation` feed) and the same Off gate (`mode_set`).
  - `ramp_get` reads the ramp the audio path uses.
  - ControlAutomationScriptTest and ControlAutomationModesTest pass (20-test-family.log).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is REAL/FIXED, and the RED runs show the defect.

Delegation:
- Sonnet (run 1) moved the seek cases into `AutomationRampSeekTest.cpp` with the round-3 expectations, added the shared header
  and the allocation case, registered them, and ran RED (logs 01-03).
- Sonnet (run 2) implemented my checkpoint design and ran a first green, proof and family pass (logs 04-13).
- DeepSeek was asked to rerun the build and proof sequence after my global-track change. Its session hit its 20-minute wall
  timeout, left no logs of its own and a stale `fix.patch`, so I reran steps 14-21 myself.
- Haiku was unavailable this session (plan limit).
- I designed the change, reviewed both diffs, added the global-track skip, ran the final proof, family and gates, and wrote the
  report, commits and manifest.

## Other findings

- `src/gui/editors/TimeLineWidget.cpp:524` writes the song timeline (`Timeline::setTicks`) from the GUI thread with no
  synchronisation against the render thread. That is a pre-existing data race on `TimePos` and the frame offset. This cluster
  makes the render thread react correctly to the write wherever it lands; it does not make the write atomic.
- `clipPublishesRamp` (`src/core/Song.cpp`) does not exclude relative (trim) clips. The per-tick read applies them as offsets
  (`applyRelativeClips`), while the block build would publish their curve as an absolute ramp. This is pre-existing and
  outside this cluster. After a jump such a clip's targets are held, not spliced, because the per-tick read skips relative
  clips before its lock.

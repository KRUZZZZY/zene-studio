FIXED

# cluster new-p11-66: a transport jump inside a block used stale automation for the rest of the block

new-p11-66: FIXED (round 2 addresses the reviewer's two seek points on top of the round-1 loop-wrap fix)

## Verdict: REAL

- `Song::processNextBuffer()` (`src/core/Song.cpp`, the `buildAutomationRamps(...)` call before the tick loop) builds every
  sample-accurate ramp once, at the block's start position. `AutomatableModel::prepareValueBufferForRender()` reads that ramp
  for every frame of the period. Before round 1, nothing rebuilt it when the play head moved mid-block:
  - a loop wrap (`enforceLoop` -> `Timeline::setTicks`, `include/Timeline.h:54`);
  - a seek from the GUI, which calls `Timeline::setTicks` directly at any moment (`src/gui/editors/TimeLineWidget.cpp:524`).
- The code itself listed this as limitation 5 of sample accuracy. It is not on the AGENTS.md "by design" list.
- RED runs (below) measure the defect for a wrap, for a seek into a clip whose target had no ramp, and for a seek after the
  last tick boundary.

## Reviewer points from round 1, and what changed

1. **A seek into a clip whose target had no ramp at the block start lost the destination tail.**
   `AutomatableModel::rebaseAutomationRamp()` returned when no ramp was current. Now:
   - it calls `beginAutomationRampAt()` (`src/core/AutomatableModel.cpp`, after `rebaseAutomationRamp`). That publishes the
     destination tail from the jump frame, with `m_automationRampFrom` set to that frame;
   - it records the model's pre-jump render value (`consumePublishedValuePair(); m_automationRampPrefixValue = m_renderValue;`);
   - in the value buffer's ramp branch, frames before `m_automationRampFrom` hold that pre-jump value, and frames from it on
     follow the ramp (`std::fill_n` plus the existing per-frame loop). So the prefix before the jump is preserved.
   - `publishAutomationRamp()` resets `m_automationRampFrom` to 0, so every ramp published at the block start behaves exactly
     as before.
2. **A seek after the last tick boundary was never detected in that block.** The jump check ran only in the whole-tick branch.
   Now:
   - `rebaseAutomationRampsAfterJump(...)` and the `rampTicks` update run before EVERY stretch of the tick loop, not only
     after a whole-tick transfer;
   - one more check runs after the loop. A seek that arrived while the last stretch was played is rebased over that stretch
     (`lastStretchStart`, `lastStretchOffsetInTick`), from the frame offset the stretch started at. That is the position the
     next block continues from, so the two blocks join without a step.
   - `processNextBuffer` gained only calls and assignments, no branches.
3. **The regression did not exercise seeks.** Two seek cases were added. They drive a deterministic seam:
   `Song::setTickStretchProbeForTest()` (LMMS_TESTING only, `include/Song.h` / `src/core/Song.cpp`), called at the end of each
   stretch with the stretch's first frame. The test's probe calls `Timeline::setTicks` there, exactly as the GUI does. The seam
   was committed on its own first (2a5fcde8c3), so the 4b revert of the product fix leaves it in place and the tests still
   compile.

The round-1 mechanism is unchanged: the hold pass for clips the jump leaves, the splice for clips covering the new position,
and the helpers the block build and the rebase share.

Realtime: everything new is fixed-size member writes, stack `AutomationRamp` copies, two relaxed/acquire atomic loads in
`consumePublishedValuePair()`, and `std::fill_n` on the model's existing buffer. Nothing allocates, locks, waits or logs; the
clip lock is only tried (`RenderLock`), as in round 1. TSan does not run on this box, so the thread safety is argued from the
design. The seek check reads the play position on the render thread, the same read the tick loop already makes on every
stretch, and no new shared state is added. The GUI's unsynchronised `setTicks` itself is pre-existing.

Product files changed in this cluster: `include/AutomatableModel.h`, `include/AutomationRamp.h`, `include/Song.h`,
`src/core/AutomatableModel.cpp`, `src/core/AutomationRamp.cpp`, `src/core/Song.cpp`. Docs (comment/text only):
`docs/SAMPLE-ACCURATE-AUTOMATION.md` item 5, `src/core/ControlReversibilityTableAutomationRamp.cpp` comment item 5.
Registration: `tests/upstream-modifications.txt` has round-2 lines for AutomatableModel.h/.cpp, Song.cpp and Song.h. Round 1
registered `tests/fork-sources.txt` and `tests/all-sources.txt`.

## Regression test: `tests/src/core/AutomationRampJumpTest.cpp`

Each case renders one period through the real `Song::processNextBuffer()`. The settings are 900 BPM, 61.25 frames per tick
and a 256-frame period, so stretches start at frames 0, 62, 123, 184 and 245.
- `aLoopWrapInsideABlockFollowsTheLoopStartCurve` (round 1): a wrap at frame 62 makes the rest of the block follow the
  loop-start curve.
- `aWrapOutOfAClipHoldsTheValueBeforeTheJump` (round 1): a clip the wrap leaves holds its frame-61 value.
- `aBlockWithoutAJumpKeepsItsRamp` (round 1, control): an un-jumped block publishes exactly the block-start ramp.
- `aSeekIntoAClipWithoutARampFollowsItAfterTheJump` (round 2): the clip starts at tick 300 and the block at tick 10, so no
  ramp is published at the start; the model's value is 0.9. The probe seeks to tick 400 after the first stretch. The next
  stretch (frame 62) transfers one tick, giving position 401. The test asserts:
  - the ramp exists;
  - the ramp and the value buffer follow the clip from tick 401 for frames 62 and later;
  - the buffer holds the pre-jump value for frames 0-61.
- `aSeekAfterTheLastTickBoundaryIsRebasedOverTheLastStretch` (round 2): the block starts at tick 499 inside the clip. The
  probe seeks to tick 800 during the last stretch (frame 245, fired exactly once). Frames 0-244 keep the block-start curve;
  frames 245-255 follow the curve from tick 800.

## Commands and EXIT codes, round 2 (logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-66.r2/logs)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (seam committed, fix absent, tests added) | `cmake --build build --target zene AutomationRampJumpTest -j4` | 01-red-build.log | 0 |
| RED run | `cd build/tests && ctest -R '^AutomationRampJumpTest$' --output-on-failure` | 02-red-run.log | 8 |
| GREEN build | `cmake --build build --target zene AutomationRampJumpTest -j4` | 03-green-build.log | 0 |
| GREEN run | same ctest | 04-green-run.log | 0 (`100% tests passed out of 1`) |
| 4b revert | `git diff -- include/AutomatableModel.h src/core/AutomatableModel.cpp src/core/Song.cpp > .../r2/logs/fix.patch && git apply -R .../r2/logs/fix.patch` | - | 0 |
| build without fix | `cmake --build build --target zene AutomationRampJumpTest -j4` | 05-revert-build.log | 0 |
| test without fix | same ctest | 06-revert-run.log | 8 |
| 4b re-apply | `git apply .../r2/logs/fix.patch` | - | 0 |
| build with fix | `cmake --build build --target zene AutomationRampJumpTest -j4` | 07-reapply-build.log | 0 |
| test with fix | same ctest | 08-reapply-run.log | 0 |
| family build (22 targets incl. every automation test; AutomatableModel.h changed) | `cmake --build build --target zene AutomationRampJumpTest SampleAccurateAutomationTest AutomationPreFirstValueTest AutomationRenderLockTest AutomatableModelTest DelayLfoAutomationTest AutomationModesTest ControlAutomationScriptTest ControlAutomationModesTest AutomationRenderAllocationTest AutomationScratchWorkTest AutomationPrepassProofTest AutomationLanesTest AutomationLaneChildrenTest AutomationWriteToEndTest AutomationThinTest AudioAutomationToolsTest AutomationModeMenuTest AutomationEditorEditingTest AutomationClipDisconnectTest AutomationLaneChildGuiTest AutomationTrackTest -j4` | 09-family-build.log | 0 |
| family run | `cd build/tests && ctest -R 'Automation\|Automatable' --output-on-failure` | 10-family-run.log | 0 (`100% tests passed out of 24`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 11-feature-check.log | 0 (`RESULT: PASS`) |

`fix.patch` matched the final product diff byte for byte (`cmp` exit 0).

RED output (02-red-run.log, and identical in 06-revert-run.log). The three round-1 cases passed in both runs:
```
FAIL!  : AutomationRampJumpTest::aSeekIntoAClipWithoutARampFollowsItAfterTheJump() 'ramp.isEmpty()' returned FALSE. (the seek gave the target no ramp for the rest of the block)
FAIL!  : AutomationRampJumpTest::aSeekAfterTheLastTickBoundaryIsRebasedOverTheLastStretch() 'after.isEmpty()' returned FALSE. (the last stretch (destination curve): frame 245 reads 0.50300002, expected 0.8 (tolerance 0.001))
```

Gate table (11-feature-check.log):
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

Round 1 (logs in `.../new-p11-66.r1/logs`): the loop-wrap RED run was 34-test-red.log (EXIT 8), GREEN was 36-test-green.log
(EXIT 0), and the family was 41-test-family.log (EXIT 0, 24/24).

Not done: a whole-tree build and ctest. The changed headers are widely included; I built `zene` and the 22 automation-family
targets only. Other CI platforms (MSVC, macOS, Qt 5) were assessed by reading the code only. The new code uses only standard
C++ (`std::clamp`, `std::fill_n`, `[[maybe_unused]]`) and no Qt-6-only API.

## Self-check

- **The test fails with the product change reverted and passes with it.** Round 2: I reverted the fix with
  `git apply -R .../r2/logs/fix.patch` (EXIT 0) and rebuilt (05-revert-build.log, EXIT 0). The test then gave EXIT 8
  (06-revert-run.log): both seek cases failed, with the FAIL! lines above. After re-applying (EXIT 0) and rebuilding
  (07-reapply-build.log, EXIT 0), it gave EXIT 0 (08-reapply-run.log). Round 1 did the same for the loop wrap (r1 logs 34/36).
- **The test is deterministic.** It uses no clock, sleeps or threads. The test stops the device thread and drives each period
  itself (`AutomatableModel::incrementPeriodCounter()` and `Song::processNextBuffer()`). Seeks are injected through the
  LMMS_TESTING seam `Song::setTickStretchProbeForTest()` at a known stretch, chosen by its first frame and checked as fired
  exactly once. Tempo, loop points, start tick, clip position and curve are all fixed constants. An RAII guard clears the probe
  and restores tempo and loop state.
- **The fix is at the cause and complete.** Callers and siblings checked:
  - Every way the play head moves inside a block is now checked before each stretch and once after the last one: the song
    loop, the pattern loop and the MIDI-clip loop (`enforceLoop`, in the whole-tick branch just before the check), and a GUI
    or control-thread seek (`Timeline::setTicks`).
  - The period-start loop correction (`enforceLoop(..., false)`) and the Link re-lock (`followLinkSession`) run before the
    ramp build, so they need no rebase.
  - `rebaseAutomationRamp()` covers all three target states: a ramp published at the block start (splice or hold), a ramp
    begun at an earlier jump (splice or hold on its knots, prefix kept), and no ramp (begin at the jump frame if a tail is
    given; otherwise the target stays on its ordinary path, as before).
  - `publishAutomationRamp()` resets the prefix frame. That covers the other ramp publisher, `ModulationLayer.cpp:660`, and
    the block build.
  - `automationRamp()` (read by `automation.ramp_get`) returns the ramp the audio path uses.
  - Other callers of `buildAutomationRamps` (AutomationPreFirstValueTest, AutomationRenderLockTest) pass (10-family-run.log).
- **No collateral damage.** No saved data, project format, serialization or control command changed. With no jump, every
  check compares equal and returns, and `m_automationRampFrom` stays 0, so the value buffer is computed exactly as before.
  `aBlockWithoutAJumpKeepsItsRamp` pins that: the published ramp equals the block-start build. No limit or check that could
  reject a caller was added. Knots beyond `MaxKnots` are refused and counted, as before. The family run passed 24/24.
- **Sibling commands** (automation.add_point, add_trim, clear, draw_shape, editor_mode, get_state, lane_add,
  lanes_set_collapsed, last_touched, latency_compensation, mode_set, move_point, ramp_get, ramp_set, record_mode_set). The
  only change in a command-table file is the comment in `ControlReversibilityTableAutomationRamp.cpp`; no row string, class,
  handler or the ControlCommandsSnapshot changed. These commands edit clips, modes and flags on the control thread, and their
  effect reaches the render through the same ramp build:
  - the rebase uses the same `clipPublishesRamp` predicate (which `automation.ramp_set` and `automation.latency_compensation`
    feed) and the same Off gate (`automation.mode_set`);
  - `automation.ramp_get` reads the ramp the audio path uses;
  - ControlAutomationScriptTest and ControlAutomationModesTest pass (10-family-run.log).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is REAL/FIXED, and the RED runs show the defect.

Delegation: In round 2, Sonnet wrote the two seek cases, implemented the fix to my design (prefix-holding ramp start in
AutomatableModel, the per-stretch and post-loop checks in Song), and ran RED, GREEN, 4b and the family (logs 01-10). I
designed the fix, wrote and committed the test seam, reviewed the product diff and logs, added the registration lines, and ran
the gates, report and commits. Haiku and DeepSeek were not used in round 2: the only remaining runs were the gate and check
commands, whose output is a few lines. In round 1, Sonnet wrote the loop-wrap test and the proof, and Haiku ran the family
build.

## Other findings

- `src/gui/editors/TimeLineWidget.cpp:524` writes the song timeline (`Timeline::setTicks`) from the GUI thread with no
  synchronisation against the render thread. That is a pre-existing data race on `TimePos`, outside this cluster. This fix
  only makes the render thread react to the write wherever it lands; it does not make the write atomic.

FIXED

# cluster new-p11-66: a transport jump inside a block used stale automation for the rest of the block

new-p11-66: FIXED

## Verdict: REAL

Evidence, on this branch before the fix (base 34b5e30a24):

- `src/core/Song.cpp:584` (`Song::processNextBuffer`) called `buildAutomationRamps(trackList, getPlayPos(), framesPerPeriod, ...)`
  ONCE, before the tick loop, at the block's start position. Every sample-accurate clip's ramp covered the whole period from
  that start.
- Inside the tick loop (`src/core/Song.cpp:614-627` at base), `enforceLoop(..., true)` moves the play head back to the loop
  start (`Timeline::setTicks`, `include/Timeline.h:54`) at a tick boundary in the middle of the period. Nothing rebuilt the
  ramps, and `AutomatableModel::valueBuffer()` (`src/core/AutomatableModel.cpp:946-953`) reads the published ramp for every
  frame of the period. So the frames after the wrap followed the curve past the loop end, not the loop start.
- The code documented this as limitation 5 of sample accuracy (`src/core/ControlReversibilityTableAutomationRamp.cpp:73-75` at
  base, `docs/SAMPLE-ACCURATE-AUTOMATION.md` item 5). It is not on the AGENTS.md "by design" list. The fix is possible without
  allocating or locking, so this is a defect and not a contract.
- The RED run below measures it: frame 62 of the wrapped block read 0.50001222 (the curve past tick 500) where the loop-start
  curve is 0.1.

## The fix

- `Song::processNextBuffer()` (`src/core/Song.cpp:586-639`) keeps `rampTicks`, the position the published ramps assume, and
  advances it with every tick the loop counts. At each tick boundary, after the loop handling, it calls
  `Song::rebaseAutomationRampsAfterJump()`, which returns at once when the play position equals `rampTicks`. The comparison
  catches a loop wrap (song loop, pattern loop, MIDI-clip loop). It also catches a seek another thread made while the block
  renders, from the first tick boundary after that seek.
- `Song::rebaseAutomationRampsAfterJump()` (`src/core/Song.cpp`, after `buildAutomationRamps`) works in two steps:
  1. Every ramp-publishing clip's targets HOLD, from the jump frame J on, the value their ramp had on frame J-1. This is
     `AutomationRamp::holdFrom`, reached through `AutomatableModel::rebaseAutomationRamp(J, nullptr)`. A clip that does not
     cover the new position therefore stops following its old curve: it holds the last value, as the per-tick path does for a
     control no clip covers.
  2. Every clip that covers the new position builds a ramp there for the `period - J` frames left and splices it in from
     frame J (`AutomationRamp::spliceFrom`). Frames before J keep their curve exactly.
- The block build and the rebase share one set of helpers (`forEachRampClip`, `clipPublishesRamp`, `deliverClipRamp`,
  `deliverToTargets`). The publish semantics are unchanged: the Off-mode gate, the Q050-037 per-target pre-first value, the
  mixed-latency skip and the new-p12-248 try-lock are all kept. `buildAutomationRamps` keeps both signatures.
- Realtime: the rebase uses stack `AutomationRamp` values of fixed capacity and in-place edits of the model's fixed-size
  member. The clip lock is only tried (`RenderLock`), never waited for. Nothing is allocated, freed or logged. A knot that does
  not fit is refused and counted, as before.
- Limits that remain, stated in the docs: a model with no ramp at the block's start is not given one mid-block (it stays on
  its ordinary path for that block). A clip whose lock is held by a control-thread edit at the jump keeps its ramp for that
  block (it was already left out of whole blocks for the same reason). TSan does not run on this box. The seek half relies on
  the play-head read the tick loop already makes and adds no new shared state.
- Docs updated: `docs/SAMPLE-ACCURATE-AUTOMATION.md` item 5 and the comment in
  `src/core/ControlReversibilityTableAutomationRamp.cpp`. Only the comment changed; no table row string changed.

Product files: `include/AutomatableModel.h`, `include/AutomationRamp.h`, `include/Song.h`, `src/core/AutomatableModel.cpp`,
`src/core/AutomationRamp.cpp`, `src/core/Song.cpp`. Registration: `tests/fork-sources.txt` (new test) and
`tests/upstream-modifications.txt` (Song.h, Song.cpp, AutomatableModel.h, AutomatableModel.cpp, tests/CMakeLists.txt).

## Regression test

`tests/src/core/AutomationRampJumpTest.cpp`, registered in `tests/CMakeLists.txt`. It renders one period through the real
`Song::processNextBuffer()` at 900 BPM (about 61 frames per tick, 256-frame period), starting at tick 499 with the loop at
100..500. Timing is deterministic: no clock and no sleeps.

- `aLoopWrapInsideABlockFollowsTheLoopStartCurve`: frames before the wrap follow the curve from tick 499. Frames from the wrap
  frame on follow the curve from tick 100.
- `aWrapOutOfAClipHoldsTheValueBeforeTheJump`: the clip starts at tick 300, past the loop start. Frames from the wrap on hold
  the value of the frame before it.
- `aBlockWithoutAJumpKeepsItsRamp`: control. With the loop off, the published ramp equals `writeBlockRamp` at the block start,
  so an un-jumped block is untouched.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-66.r1/logs)

| Step | Command | Log | EXIT |
|---|---|---|---|
| build (first, regenerated cmake) | `cmake --build build --target zene AutomationRampJumpTest -j4` | 30-build.log | not captured (cmake regenerated; target not yet known) |
| build | `cmake --build build --target zene AutomationRampJumpTest -j4` | 31-build.log | 0 |
| test with fix | `cd build/tests && ctest -R '^AutomationRampJumpTest$' --output-on-failure` | 32-test.log | 0 |
| 4b revert | `git diff -- include/AutomatableModel.h include/AutomationRamp.h include/Song.h src/core/AutomatableModel.cpp src/core/AutomationRamp.cpp src/core/Song.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | - | 0 |
| build without fix | `cmake --build build --target zene AutomationRampJumpTest -j4` | 33-build-red.log | 0 |
| RED test | `cd build/tests && ctest -R '^AutomationRampJumpTest$' --output-on-failure` | 34-test-red.log | 8 |
| 4b re-apply | `git apply .../logs/fix.patch` | - | 0 |
| build with fix | `cmake --build build --target zene AutomationRampJumpTest -j4` | 35-build-green.log | 0 |
| GREEN test | `cd build/tests && ctest -R '^AutomationRampJumpTest$' --output-on-failure` | 36-test-green.log | 0 |
| family build | `cmake --build build --target SampleAccurateAutomationTest AutomationPreFirstValueTest AutomationRenderLockTest AutomatableModelTest DelayLfoAutomationTest -j4` | 37-build-family.log | 0 |
| family build (rest) | `cmake --build build --target zene AutomationModesTest ControlAutomationScriptTest ControlAutomationModesTest AutomationRenderAllocationTest AutomationScratchWorkTest AutomationPrepassProofTest AutomationLanesTest AutomationLaneChildrenTest AutomationWriteToEndTest AutomationThinTest AudioAutomationToolsTest AutomationModeMenuTest AutomationEditorEditingTest AutomationClipDisconnectTest AutomationLaneChildGuiTest AutomationTrackTest -j4` | 40-build-family.log | 0 |
| family test | `cd build/tests && ctest -R 'Automation\|Automatable' --output-on-failure` | 41-test-family.log | 0 (`100% tests passed out of 24`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 42-feature-check.log | 0 (`RESULT: PASS`) |
| all-sources manifest | `bash tests/all-sources-reproduce.sh` (after adding the new test path) | 45-all-sources.log | 0 (`REPRODUCES`) |
| gates (final, after commit) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 46-feature-check.log | 0 (`RESULT: PASS`) |

The fix.patch used for 4b matched the final product diff byte for byte (`cmp` exit 0).

RED output (34-test-red.log):
```
FAIL!  : AutomationRampJumpTest::aLoopWrapInsideABlockFollowsTheLoopStartCurve() 'after.isEmpty()' returned FALSE. (after the wrap (loop start curve): frame 62 reads 0.50001222, expected 0.1 (tolerance 0.001))
FAIL!  : AutomationRampJumpTest::aWrapOutOfAClipHoldsTheValueBeforeTheJump() 'after.isEmpty()' returned FALSE. (after the wrap (held value 0.19999592): frame 62 reads 0.20001225, expected 0.19999592 (tolerance 1e-06))
```
In the second case the first frame after the wrap is already off the held value. The gap then grows by about 1.6e-5 per frame
up to the end of the block, so it is far outside float round-off. The held value itself is copied exactly.

Gate table (46-feature-check.log, final; 42 was identical before the all-sources line was needed):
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

The headers changed are included widely. I built zene and the 22 automation-family test targets and ran the 24 family ctests
(100% pass). I did not build every test target in the tree.

## Self-check

- **The test fails with the product change reverted and passes with it.** Yes. I reverted the six product files with
  `git apply -R .../logs/fix.patch` (EXIT 0) and rebuilt (33-build-red.log, EXIT 0). `ctest -R '^AutomationRampJumpTest$'`
  then gave EXIT 8 (34-test-red.log): `aLoopWrapInsideABlockFollowsTheLoopStartCurve` and
  `aWrapOutOfAClipHoldsTheValueBeforeTheJump` failed and the control case passed. After `git apply .../logs/fix.patch`
  (EXIT 0) and a rebuild (35-build-green.log, EXIT 0), the same ctest gave EXIT 0 (36-test-green.log). The patch matched the
  committed product diff byte for byte (`cmp` exit 0).
- **The test is deterministic.** It uses no clock, sleeps or threads. The test drives each period itself: it stops the
  device thread in `initTestCase`, then calls `AutomatableModel::incrementPeriodCounter()` and `Song::processNextBuffer()`.
  Its inputs are injected: tempo 900, loop 100..500, start tick 499 at frame offset 0, and a Linear clip of known slope. The
  wrap frame comes from `Engine::framesPerTick()`, and `QVERIFY2` checks that it lies inside the period.
- **The fix is at the cause and complete.** The cause is the single ramp build at the block start (`Song.cpp:584`), which no
  jump inside the tick loop updated. I checked these callers and siblings:
  - Every in-loop jump runs before the rebase call at `Song.cpp:637`, in the same tick-boundary block: the song loop, the
    pattern loop and the MIDI-clip loop (`enforceLoop`). A seek another thread makes is caught by the `rampTicks` comparison.
  - The period-start correction `enforceLoop(..., false)` (`Song.cpp:570`) and the Link re-lock jump (`Song.cpp:494`) both run
    before the build, so they need no rebase.
  - Other callers of `buildAutomationRamps`: the tests (`AutomationPreFirstValueTest`, `AutomationRenderLockTest`) use the
    unchanged public signatures and still pass (41-test-family.log).
  - The block build and the rebase share one publish helper. The Off-mode gate, the per-target pre-first value, the
    mixed-latency skip and the try-lock therefore apply to both.
  - The other ramp publisher, `ModulationLayer.cpp:660`, is time-based modulation and not position-based automation, so it is
    out of scope. It is not rebuilt on a jump, and its targets are touched only if an automation clip also targets them.
- **No collateral damage.** Nothing that is saved or loaded changed: no serialization, project format or command changed, and
  no control command was added. A block with no jump takes the same path as before: the comparison is false and the function
  returns, and `aBlockWithoutAJumpKeepsItsRamp` shows the published ramp equals the pre-fix build. No new limit or check
  rejects anything. A spliced ramp beyond `AutomationRamp::MaxKnots` refuses and counts knots, which is the existing
  behaviour. The family run passed 24/24 and the gates passed.
- **Sibling commands.** The check lists these commands: automation.add_point, add_trim, clear, draw_shape, editor_mode,
  get_state, lane_add, lanes_set_collapsed, last_touched, latency_compensation, mode_set, move_point, ramp_get, ramp_set and
  record_mode_set. It names them because `src/core/ControlReversibilityTableAutomationRamp.cpp` changed. That change is ONLY
  the C++ comment listing where sample accuracy cannot hold (item 5). The row strings, classes and the
  ControlCommandsSnapshot are untouched, and no command handler changed. None of these commands runs on the render path
  this fix changes:
  - They edit clips or flags on the control thread. Their effect reaches the render through the same per-block ramp build
    as before.
  - `automation.ramp_get` still reads `AutomatableModel::automationRamp()`, which after a jump returns the spliced ramp the
    audio path actually uses.
  - `automation.ramp_set` (the per-clip `sample_accurate` flag) and `automation.latency_compensation` decide which clips
    publish ramps. The rebase applies exactly the same predicate (`clipPublishesRamp`) as the block build, so the two stay
    consistent.
  - `automation.mode_set` Off is honoured by the shared `targetTakesRamp` gate in both paths.
  - The automation family ctest, including ControlAutomationScriptTest and ControlAutomationModesTest, passed 24/24
    (41-test-family.log).
- **Registration follow-up.** After the commit, the gate also required `tests/all-sources.txt` (the derived whole-tree
  manifest) to list the new test. I added the one line where the recipe's output puts it, and
  `bash tests/all-sources-reproduce.sh` printed `REPRODUCES` (EXIT 0, 45-all-sources.log).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is REAL/FIXED, and the RED run shows the defect.

Delegation: Sonnet wrote `AutomationRampJumpTest.cpp` and ran the build, RED/GREEN (4b) and first family runs (logs 30-38).
Haiku built the 16 family test targets that were missing and ran the 24-test family (logs 40-41). DeepSeek was not used. I
reviewed the product diff, which came from an earlier session's leftover patch in this run folder, and changed its jump
detection to a running expected-tick counter. I also did the registration edits, the gates, the report and the commit.

## Other findings

- None outside this cluster.

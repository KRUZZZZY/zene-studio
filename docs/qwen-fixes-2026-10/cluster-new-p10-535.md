FIXED

# Automation ramps accepted knots beyond the block (BUG 15, cluster new-p10-535)

## The defect, and what it did

`AutomationRamp::addKnot` checked the knot array's capacity and the append order but never
checked the knot against the block length `reset()` stored:

- `src/core/AutomationRamp.cpp:29-34` - `reset()` sets `m_frames` (the block length).
- `src/core/AutomationRamp.cpp:36-52` (before this fix) - `addKnot` refused only at
  `m_knotCount >= MaxKnots` and on a backwards frame. Nothing compared `frame` with
  `m_frames`.
- `src/core/AutomationRamp.cpp:86-116` (present tree; `:71-101` at the base commit
  `34b5e30a24`) - `valueAt()` interpolates between the two knots that straddle the read
  frame, so the SECOND of those knots does not have to be inside the block.

A knot past the block's end therefore bent every read INSIDE the block toward a value the
block never reaches. Measured, not deduced: `reset(4)`, `addKnot(0, 0.0f)`,
`addKnot(100, 1.0f)` and `valueAt(2)` answered **0.02** where the block's own knots say
**0.0** (`Actual (ramp.valueAt(2)): 0.02` / `Expected (0.0f): 0`, test-11-red-ctest.log).
Verdict: **REAL**, at the API contract the class documents, not only in a hypothetical
caller: the product callers happen to stay inside the block today, so nothing was refused
that a caller needed - but nothing in the ramp held the invariant either.

## The fix

- `src/core/AutomationRamp.cpp:43-57`: a knot with `frame > m_frames` is refused and counted
  in `m_refusals`, exactly as a knot past the capacity already was. **`frame == m_frames`
  stays legal**: that frame is one past the block's last sample, and
  `AutomationClip::writeBlockRamp` writes the block's own end knot there
  (`src/core/AutomationClip.cpp:1167`) so the samples after the last tick boundary
  interpolate to where the curve ends. One frame stricter would flatten the tail of every
  rendered block.
- `include/AutomationRamp.h:91-93, 95-102, 122-124`: the header now states which frames are
  accepted, that `frames()` itself is inside the contract, and that a ramp that was never
  reset has no block length and so no endpoint to refuse.

`m_frames == 0` (a ramp that was never reset) stays permissive on purpose: that is "no block
yet", and the model-level callers build their ramps that way (see the self-check below).

## Tests

All in the existing file for the area, `tests/src/core/SampleAccurateAutomationTest.cpp`
(the file that already owns the ramp's capacity bound):

| slot | line | what it pins |
| --- | --- | --- |
| `theRampRefusesAKnotPastTheBlockEnd` | :786 | the regression: `addKnot(100)` in a 4-frame block is refused and counted, and `valueAt(2)`/`valueAt(3)` stay 0.0; the end frame `4` is still accepted and then reads 0.5 / 0.75 |
| `aResetMovesTheRampBlockEndpoint` | :824 | reconfiguration: the frame a 4-frame block accepted is outside a 2-frame one, refusals restart at each reset, and `setBlockValue()` still writes its knot at frame 0 |
| `aRampWithoutABlockLengthStillTakesItsKnots` | :854 | exhaustion/compatibility: `frames() == 0` has no endpoint, so knots 0 and 255 are still taken - the state the existing model tests build |
| `theRampBuilderStaysInsideTheBlock` | :872 | the real builder, `Song::buildAutomationRamps` (`src/core/Song.cpp:1621`), over six blocks: every knot `<= frames` and `refusals() == 0`, i.e. the check is not one frame too strict |

## Commands and exit codes (copied from the logs in the run folder)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-535.r1/logs`

RED before the fix (test file only in the tree):

- `cmake --build build --target SampleAccurateAutomationTest -j4` - build-1-red.log `EXIT=0`
- `cd build/tests && ctest -R SampleAccurateAutomationTest --output-on-failure` -
  test-1-red.log `EXIT=8` (both new rejection slots failed)

GREEN with the fix:

- `cmake --build build --target zene SampleAccurateAutomationTest AutomatableModelTest
  AutomationPrepassProofTest PhaseDSidechainTest MixerListenTest ModulationLayerValueTest
  ModulationLayerTest -j4` - build-2-green.log `EXIT=0`
- `cd build/tests && ctest -R
  '(SampleAccurateAutomationTest|AutomatableModelTest|AutomationPrepassProofTest|PhaseDSidechainTest|MixerListenTest|ModulationLayerValueTest|ModulationLayerTest)'
  --output-on-failure` - test-2-green.log `EXIT=0`, 7/7 passed

Step 4b, the final cycle (the pair recorded in `logs/proof.json`):

- `git diff -- src/core/AutomationRamp.cpp include/AutomationRamp.h > logs/fix.patch` -
  step4b-3.log `DIFF_EXIT=0`; `git apply -R logs/fix.patch` - step4b-5.log
  `APPLY_REVERSE_EXIT=0` (only the test file left in `git diff --stat`)
- rebuild `SampleAccurateAutomationTest` - build-8-red-ctest.log `EXIT=0`
- `cd build/tests && ctest -R '^SampleAccurateAutomationTest$' --output-on-failure` -
  test-11-red-ctest.log `EXIT=8`, failing on
  `Actual (ramp.valueAt(2)): 0.02` / `Expected (0.0f): 0` (line 800) and on
  `!ramp.addKnot(4, 1.0f)` (line 835)
- `git apply logs/fix.patch` - step4b-6.log `APPLY_EXIT=0`
- rebuild the seven targets - build-9-green-ctest.log `EXIT=0`
- `cd build/tests && ctest -R
  '(SampleAccurateAutomationTest|AutomatableModelTest|AutomationPrepassProofTest|PhaseDSidechainTest|MixerListenTest|ModulationLayerValueTest|ModulationLayerTest)'
  --output-on-failure` - test-12-green-ctest.log `EXIT=0`, 7/7 passed

The same reversal was run twice more while the test's assertion order was being settled
(step4b-1/2 and step4b-3/4, `EXIT`s 0/0, 0, 0, 2, 0, 0, 0); every cycle ended RED with the
product change reverted and GREEN with it applied.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -
  gates-1.log `EXIT=0`, `RESULT: PASS`; re-run on the final tree as gates-2.log `EXIT=0`,
  `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

No registration change was needed: `src/core/AutomationRamp.cpp:1700`,
`include/AutomationRamp.h:1074` and `tests/src/core/SampleAccurateAutomationTest.cpp` are
already listed in `tests/fork-sources.txt` / `tests/all-sources.txt`.

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit
codes).** RED: `git apply -R logs/fix.patch` (`APPLY_REVERSE_EXIT=0`, step4b-5.log), rebuild
(`EXIT=0`, build-8-red-ctest.log), `ctest -R '^SampleAccurateAutomationTest$'` ->
**`EXIT=8`** (test-11-red-ctest.log) with `Actual (ramp.valueAt(2)): 0.02` against
`Expected (0.0f): 0`. GREEN: `git apply logs/fix.patch` (`APPLY_EXIT=0`, step4b-6.log),
rebuild (`EXIT=0`, build-9-green-ctest.log), same `ctest` -> **`EXIT=0`**, 7/7 passed
(test-12-green-ctest.log).

**The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** The three ramp slots inject integer frames and float values straight into
a stack `AutomationRamp` (`reset(4)` / knots 0, 4, 100 / `reset(2)`), so the assertion is on
arithmetic, not on time. The builder slot injects its block geometry instead of waiting for
an engine clock: `song->getTimeline().setTicks(block * 2)` plus
`AutomatableModel::incrementPeriodCounter()` and one synchronous
`Song::buildAutomationRamps(...)` call per block, the same seam
`theSampleAccuratePathAllocatesNothing` already uses. No threads, no sleeps, no timers; the
`evidence()` lines only print what was measured.

**The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent.** Every `addKnot` call site in the tree was enumerated:
`AutomationClip::addRampKnot` (`src/core/AutomationClip.cpp:1069`, reached only from
`writeBlockRamp`, whose knots are frame 0, `before > 0` (<= `frames - 1`), `after` guarded by
`after < frames`, and the end knot at `frames` - `src/core/AutomationClip.cpp:1121-1167`),
`AutomationRamp::setBlockValue` (`src/core/AutomationRamp.cpp:80-84`, frame 0) and
`ModulationLayer::writeModulatedEntry` (`src/core/ModulationLayer.cpp:651-657`, knots
`0 .. frames - 1`). All of them stay `<= frames`, so none is refused. Siblings: `reset()`
now documents the endpoint it sets; `valueAt()` is unchanged (it still holds past the last
knot and still cannot read past the array); `setValueBefore()` moves values, never frames;
`setBlockValue()` goes through `reset()` so it inherits the bound; `refusals()` documents the
third reason a knot can be refused, and `automation.ramp_get`'s existing `refused_knots`
field (`src/core/ControlCommandsAutomationRamp.cpp:118-119`) reports it with the same key,
the same type and no schema change. Nothing was added to the control surface, undo or the
project journal.

**No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it.** The ramp is a
runtime, per-block object and never part of a project file: `AutomatableModel::m_automationRamp`
/ `m_automationRampPeriod` (`include/AutomatableModel.h:669-673`) are plain members written
only by `publishAutomationRamp` (`src/core/AutomatableModel.cpp:1055-1065`), with no save or
load path - so no XML attribute, no schema and no id changes. The one caller that writes the
block's end frame is still accepted, and that is asserted on the real path
(`theRampBuilderStaysInsideTheBlock`: six blocks, `refusals() == 0`, every knot `<= frames`).
The tighter cases that would otherwise have been hit - ramps that were never reset
(`AutomatableModelTest`, `PhaseDSidechainTest`, `AutomationPrepassProofTest`,
`MixerListenTest`) - keep taking their knots because `frames() == 0` means "no block yet";
that behaviour is pinned by `aRampWithoutABlockLengthStillTakesItsKnots`, and all four of
those tests still pass (test-12-green-ctest.log, 7/7). The render path stays allocation-,
lock- and log-free: the check is one integer comparison and one counter increment on an
existing member, and the file's own zero-allocation probe
(`theSampleAccuratePathAllocatesNothing`) still reports `allocations=0`.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.** Not applicable - the verdict is FIXED; the code at the base commit
(`34b5e30a24`) had only the capacity check (`src/core/AutomationRamp.cpp:38-42`) and the
order check (`:43-47`) and no block-length check, which the reverted-build run above shows.

## Other findings

- `tests/src/core/SampleAccurateAutomationTest.cpp:743` carries a pre-existing mis-indented
  line (`\tramp.reset(512);` with one tab inside a three-tab body). Cosmetic, unrelated to
  this defect, left alone.
- Nothing else was found in the files this fix touches. No unrelated defect was fixed here.

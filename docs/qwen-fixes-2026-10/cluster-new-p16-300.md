FIXED

# cluster new-p16-300 - Generated shapes play as steps on default clips

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-300`
(branch `bugs/qwen-new-p16-300`). Logs: round 1 in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-300.r1/logs`, round 2 (this round) in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-300.r2/logs`.

## Verdict: REAL, fixed

The finding is real on this branch. `AutomationClip::drawShape()` wrote each sample with
`m_timeMap[tick] = AutomationNode(this, value, tick)` and left the node's curve at its default,
`Curve::Clip` (`include/AutomationNode.h:190`). A Clip segment follows the clip's progression
(`src/core/AutomationClip.cpp:929-933`), and a new clip's progression is Discrete
(`src/core/AutomationClip.cpp:125`), so `valueAt()` returned the sample's OUT value for the whole
segment: a drawn sine, triangle or saw played as held steps. The render path reads the same function
through `AutomationClip::rampValueAt()` (`src/core/AutomationClip.cpp:1019-1055`), so this was
playback and not only a readback.

## Round 2: the thinning boundary the review sent back

The review's regression, reproduced by the QA case that landed on this branch: thinning could remove
the point where a drawn linear run changes to another curve, and the discrete segment after the shape
became part of the ramp. Cause, in `markThinningAnchors()`
(`src/core/AutomationClipTransforms.cpp:485`): a node is an anchor when it starts a segment of its own
(`startsOwnSegment`, `:461`) or when a custom segment reaches it (`keep[i + 1]`, skipped when the
successor only continues the linear run). A run's LAST node is inside the run, so it is not an anchor
and protects nothing; the node after it - the draw's sample at `end`, whose curve is the clip's
progression - therefore had no anchor of its own. When that node lay on the chord the simplifier would
replace it with, `thin()` dropped it and the previous linear node's curve took over the following
segment.

The branch already carried the fix, commit `b171226199` ("qa-fix(new-p16-300): preserve thinning
curve boundaries"): the node that ends a linear run starts the next segment, so it is kept
(`src/core/AutomationClipTransforms.cpp:493-500`). Round 2 keeps that rule, documents why it exists at
the rule, and turns its case into the assertion the review asked for - the VALUE of the following
segment, not only the presence of the point:

`tests/src/core/AutomationShapeCurveTest.cpp:199` `thinningPreservesTheSegmentAfterADrawnShape`:
a sine's samples are 50, 100, 50, 0, 50 at ticks 0, 48, 96, 144, 192; a point at 240 holds 100, and the
clip is Discrete, so 192..240 holds 50. The sample at 192 lies exactly on the line from (144, 0) to
(240, 100), which reads 75 at tick 216. The case asserts 50 at tick 216 and at tick 232 after
`thin(0.01f)` (`:209`, `:210`), then that the boundary point survives (`:211`) and still carries
`Curve::Clip` rather than the run's linear curve (`:212`).

Round-2 proof, boundary rule reverted with `git apply -R` and restored, logs in `new-p16-300.r2/logs`:

| step | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cd <worktree> && git diff b171226199^ -- src/core/AutomationClipTransforms.cpp > .../fix.patch; echo DIFF_EXIT=$?` | 0 | `step4b-exits.txt` |
| 2 | `git apply -R .../fix.patch` | 0 | `step4b-exits.txt` |
| 3 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-5-reversed.log 2>&1; echo BUILD_REVERSED_EXIT=$?` | 0 | `build-5-reversed.log` |
| 4 | `cd build/tests && ctest -R '^AutomationShapeCurveTest$' --output-on-failure > .../test-5-reversed.log 2>&1; echo TEST_REVERSED_EXIT=$?` | **8** | `test-5-reversed.log`: `0% tests passed, 1 tests failed out of 1`; `FAIL! ... thinningPreservesTheSegmentAfterADrawnShape() Compared floats are not the same`; `Actual (levelAt(clip, 216)): 75`, `Expected (50.f): 50`, `Loc: [../../tests/src/core/AutomationShapeCurveTest.cpp(209)]` |
| 5 | `git apply .../fix.patch` | 0 | `step4b-exits.txt` |
| 6 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-6-restored.log 2>&1; echo BUILD_RESTORED_EXIT=$?` | 0 | `build-6-restored.log` |
| 7 | `ctest -R 'AutomationShapeCurveTest\|AutomationLanesTest\|AutomationThinTest' --output-on-failure > .../test-6-restored.log 2>&1; echo TEST_RESTORED_EXIT=$?` | **0** | `test-6-restored.log`: `100% tests passed out of 3` |

The red run reaches the reported behaviour itself - the following segment's value, 75 instead of the
held 50 - and not a build error or a missing helper.

Also in round 2 (`new-p16-300.r2/logs`): the branch's own state first, unchanged, built and ran green
(`build-1.log` EXIT 0, `test-1.log` EXIT 0, `100% tests passed out of 1`); the complexity gate alone
(`gate-1-complexity.log` EXIT 0, no `REGRESSION` line for `AutomationClipTransforms.cpp`), then
`build-2.log` EXIT 0 and `test-2.log` EXIT 0 with the strengthened case; the family after the commit
(`test-7-family.log` EXIT 0, 7/7) and the full gate (`gate-2-feature-check.log` EXIT 0).

## The fix (product: `src/core/AutomationClipTransforms.cpp` only)

- `drawnCurve()` (`:243`) names the curve a drawn shape gives its own segments: `Curve::Linear` for
  the continuous shapes (sine, triangle, saw, adsr - their samples are joined by the line between
  them) and `Curve::Hold` for square and random, whose contours are piecewise constant by definition.
- `AutomationClip::drawShape()` (`:270`) sets that curve on every generated node whose segment lies
  inside the range (`:298`), and leaves the node at `end` alone: its segment runs to a point the draw
  did not write. The points before and after the range keep the clip's progression, so a draw over
  part of a clip does not rewrite its other segments. The clip's own progression type is never
  rewritten.
- Thinning sibling, same file: `markThinningAnchors()` (`:485`) treats a point INSIDE a run of linear
  segments as thinnable (the line that replaces it is the run's own line, within the simplifier's
  tolerance), through `startsOwnSegment()` (`:461`) and `continuesLinearRun()` (`:471`); a point that
  STARTS a linear run, every hold/bend/smooth point, and - round 2 - the point that ENDS a linear run
  (`:493-500`) stay anchors, so neither the segment before a run nor the segment after it loses its
  curve.

No header changed, no new control command (the `ControlCommandsSnapshot` canary is untouched), no
`src/gui` change.

## Regression test

New `tests/src/core/AutomationShapeCurveTest.cpp` (six cases, 218 lines, registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`). It is a companion to
`AutomationLanesTest`, whose suite sits at the file-length ratchet (491 of 500 code lines; the first
version of this work pushed it to 558 and Gate 7 refused it).

- `aDrawnShapeInterpolatesBetweenItsSamples` (`:90`) - the reported case: on a default Discrete clip a
  drawn sine reads 75 at tick 24 between samples 50 and 100; the clip's progression stays Discrete.
- `aDrawnShapeLeavesTheSegmentsOutsideItsRangeAlone` (`:113`) - points before/after the range and the
  draw's own last point keep `Curve::Clip`; their segments still hold; inside the range the triangle
  ramps.
- `aDrawnSquareAndRandomStayStepped` (`:135`) - the stepped siblings hold on a Linear clip.
- `aDrawnShapeKeepsItsCurveThroughSaveAndRedraw` (`:157`) - the curve survives save/load and a second
  draw replaces it.
- `thinningStillThinsADrawnShape` (`:180`) - `thin()` still removes the two collinear samples and the
  remaining segment is still the drawn straight line.
- `thinningPreservesTheSegmentAfterADrawnShape` (`:199`, round 2) - the point where the run changes
  curve survives the thin and the segment after the shape still holds at 50 (ticks 216 and 232).

`tests/src/core/AutomationLanesTest.cpp:554` changed one expectation: after undoing
`automation.set_curve`, the point returns to the curve the DRAW wrote (`Linear`), not `Clip`. The
check keeps its exact-value strength and still fails if the undo does not restore the previous curve.

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | sine/triangle/saw/adsr on a default Discrete clip: each generated segment interpolates | `AutomationShapeCurveTest::aDrawnShapeInterpolatesBetweenItsSamples`, `...LeavesTheSegmentsOutsideItsRangeAlone` |
| sibling shapes | square and random are steps: hold on a Linear clip | `aDrawnSquareAndRandomStayStepped` |
| boundary, draw range | points before the range, after it, and the last generated point keep the clip's progression | `...LeavesTheSegmentsOutsideItsRangeAlone` |
| boundary, thinning (round 2) | the point where a drawn linear run changes to another curve survives `thin()`, and the segment after the shape still holds (values at ticks 216 and 232) with its `Clip` curve | `thinningPreservesTheSegmentAfterADrawnShape` |
| reconfiguration | a second draw over the same range replaces the curves; save/load keeps them | `aDrawnShapeKeepsItsCurveThroughSaveAndRedraw` |
| persisted data | old projects have no `curve` attribute, so `loadCurve()` reads `Clip` (0) and nothing about them changes | `src/core/AutomationNode.cpp:127-138`, `src/core/AutomationClip.cpp:1314`; the existing `aPointsOwnCurveDecidesTheSegmentAfterIt` still passes |
| exhaustion / refusal | `end <= start`, `step <= 0` and the `DrawShapeMaxPoints` ceiling still return before anything is edited (the new curve is only assigned after those guards and after the range is cleared) | `aDrawThatWouldNameBillionsOfPointsIsRefused` (AutomationLanesTest) passes |
| thinning, interior | a drawn linear run still thins; a Hold point and its endpoint stay anchors | `thinningStillThinsADrawnShape`, `AutomationThinTest::thinningKeepsTheEndpointOfACustomSegment` |
| audio thread | `drawShape`/`thin` are control-thread edits under `m_clipMutex` (unchanged); the render reads node curves in `valueAt()`/`rampValueAt()` under the existing `RenderLock`; `setCurve()` stores an enum and a clamped float - no allocation, lock, wait or log added | new code, no realtime symbol used |
| platforms | only `AutomationNode::Curve` and existing API; no Qt-6-only call, nothing platform-specific | diff |

## Round-1 commands and exit codes (copied from the logs)

The drawn-shape RED/GREEN proof against the final round-1 product code (commit `fdcde76a7c`):

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `git diff 8e48d6bd3 HEAD -- src/core/AutomationClipTransforms.cpp > .../fix-final.patch` | 0 | `step4b-final2-exits.txt` |
| 2 | `git apply -R .../fix-final.patch` | 0 | `step4b-final2-exits.txt` |
| 3 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-13-reversed.log 2>&1` | 0 | `build-13-reversed.log` |
| 4 | `ctest -R AutomationShapeCurveTest --output-on-failure > .../test-14-reversed.log 2>&1` | **8** | `test-14-reversed.log`: `0% tests passed`; the five cases fail on the drawn-shape reads |
| 5 | `git apply .../fix-final.patch` | 0 | `step4b-final2-restore-exits.txt` |
| 6 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-14-restored.log 2>&1` | 0 | `build-14-restored.log` |
| 7 | `ctest -R 'AutomationShapeCurveTest\|AutomationLanesTest\|AutomationThinTest' --output-on-failure > .../test-15-restored.log 2>&1` | **0** | `test-15-restored.log`: `100% tests passed out of 3` |

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 8 | `cmake --build build --target tripleoscillator -j4` (the build tree had no plug-in binaries, so every instrument slot of `AutomationLanesTest` failed for an unrelated reason; an environment step, not a source change) | 0 | `build-2-plugin.log` |
| 9 | `ctest -R AutomationLanesTest --output-on-failure` with the five cases inline (RED) | 8 | `test-2-red.log`: exactly the five new slots fail, every pre-existing slot passes |
| 10 | `cmake --build build --target zene AutomationLanesTest -j4` | 0 | `build-3-green.log` |
| 11 | `ctest -R 'AutomationLanesTest\|AutomationThinTest\|AutomationLaneChildrenTest\|AutomationPreFirstValueTest\|ControllerConversionTest\|AutomationWriteToEndTest'` | 0 | `test-4-green-family.log`: `100% tests passed out of 6` |
| 12 | `cmake --build build --target AutomationShapeCurveTest AutomationLanesTest -j4` | 0 | `build-8-companion.log` |
| 13 | the same family `ctest` with the companion file | 0 | `test-10-green-family.log`: `100% tests passed out of 7` |
| 14 | `cmake --build build --target zene AutomationShapeCurveTest AutomationLanesTest AutomationThinTest -j4` and the family `ctest` after the complexity refactor | 0 / 0 | `build-12-exit.txt`, `test-13-family.log`: `100% tests passed out of 7` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-4-feature-check.log` |

Gate table, round 2 (`gate-2-feature-check.log`, the tree of commit `96f48436a8`):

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

Round 1's gate table was identical (`gate-4-feature-check.log` in `new-p16-300.r1/logs`). Earlier
round-1 runs found and this work fixed: `file-length` (the test file at 558 code lines -> companion
file), `fork-sources`/`all-sources-reproduce` (the new file must be committed before the manifests
derive it), `complexity` (CCN 11 in `markThinningAnchors` -> `startsOwnSegment()` and
`continuesLinearRun()`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 2, the boundary rule: `git apply -R fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R
  '^AutomationShapeCurveTest$'` -> **EXIT 8**, `0% tests passed, 1 tests failed out of 1`, failing on
  the value of the segment after the shape (`levelAt(clip, 216)`: actual 75, expected 50,
  `AutomationShapeCurveTest.cpp(209)`); restored: `git apply fix.patch` (EXIT 0), rebuild (EXIT 0),
  `ctest` -> **EXIT 0**, `100% tests passed out of 3`. Round 1, the drawn-shape curve: reverted ->
  **EXIT 8** with the five drawn-shape cases failing; restored -> **EXIT 0**, `100% tests passed out of
  3`. All eight echo values are in `step4b-exits.txt` (round 2) and `step4b-final2-exits.txt` /
  `step4b-final2-restore-exits.txt` (round 1).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Every case runs on the calling
  thread; the only inputs are tick numbers and values written by the test, and
  `AutomationClip::valueAt()` is a pure read of the time map. The random shape is drawn with the fixed
  `seed` 7, and that case first asserts the two samples it compares really differ. The round-2 case
  uses fixed ticks (192, 216, 232, 240) and fixed values; its endpoint is exactly on the chord it must
  not be replaced by, so the red run is deterministic rather than lucky. No `QThread`, no
  `QTest::qWait`, no clock, no audio device: `Engine::init(true)` only provides the `Song`.
- **The fix is at the cause and complete: every caller and sibling was checked.** `drawShape()` has one
  product caller, the `automation.draw_shape` handler
  (`src/core/ControlCommandsAutomationLanes.cpp:141-163`), whose only GUI entry is the Arranger's "Draw
  Shape..." item sending that same command (`src/gui/shell/ShellCommandMenus.cpp:131`) - no second path
  to patch. The wider type is `AutomationNode::Curve`, read by `valueAt()`
  (`src/core/AutomationClip.cpp:928-933`) and therefore by `rampValueAt()` and the render blocks, and
  written to the project by `saveCurve()`/`loadCurve()` (`src/core/AutomationNode.cpp:127-138`, loaded at
  `src/core/AutomationClip.cpp:1314`) - checked, and the new test round-trips it. The siblings in the
  same file keep their semantics: `flipX`'s mirror carries each segment's curve (`:112`, `:142`) and
  `transformRange` carries each point's curve (`:373`). Thinning is the one sibling a per-point curve
  changes, and both ends of a run are now handled: the point that STARTS a linear run stays an anchor
  (round 1, so the segment before the run keeps its curve), the point that ENDS it stays an anchor
  (round 2, so the segment after the run keeps its curve), and the run's interior still thins
  (`thinningStillThinsADrawnShape`, `AutomationLanesTest::shapesThinTransformAndCurvesAreCommands`
  expecting 2 removed, `AutomationThinTest` unchanged).
- **No collateral damage: old projects and saved data load as before, and no limit hit another
  caller.** A node element without a `curve` attribute loads as `Curve::Clip` (0), the value every
  saved project has today, so old files behave exactly as they did; only drawn segments gain the
  attribute (`saveCurve()` writes it only when it is not Clip). The clip's own progression is never
  rewritten, so a Discrete clip's other segments still step. The round-2 rule only ADDS an anchor: it
  can keep a point thinning would have removed, never remove one, and the points it keeps are exactly
  the curve boundaries whose removal changes a later segment. No limit or refusal was added or moved:
  the guards of `drawShape()` (`end <= start`, `step <= 0`, the `DrawShapeMaxPoints` ceiling) still
  return before the mutex is taken and before the range is cleared. The one existing test touched
  (`AutomationLanesTest.cpp:554`) kept its exact-value form; no test was skipped, weakened or removed,
  and no gate limit or baseline was changed.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable -
  the verdict is FIXED. The evidence for REAL is above: `include/AutomationNode.h:190` (the default
  curve), `src/core/AutomationClip.cpp:929-933` (Clip follows the clip's progression) and
  `src/core/AutomationClip.cpp:125` (that progression is Discrete on a new clip).

## Other findings

- `src/gui/clips/AutomationClipView.cpp:344` and `src/gui/editors/AutomationEditor.cpp:1355` choose
  the last value of a drawn segment from the CLIP's progression instead of the segment's own curve.
  The sampled body of the path goes through `valuesAfter()`/`valueAt()`, so the curve is drawn; only
  the one-tick endpoint of a custom-curve segment can be off. Pre-existing ED-185 behaviour for any
  per-point curve, unchanged here, and out of scope for this unit.
- `tests/src/core/AutomationLanesTest.cpp` sits at 491 of the 500 code lines Gate 7 allows; the next
  case added there needs a companion file (this unit already split one out).
- In this build tree the plug-in binaries were missing in round 1, so every instrument slot of
  `AutomationLanesTest` failed until `cmake --build build --target tripleoscillator` was run. That is
  a build-tree state, not a product defect; it is recorded so the next reader does not read those
  failures as a regression.
- `markThinningAnchors()` is the second consumer of `AutomationNode::Curve` that has to reason about
  runs of curves (the first is `valueAt()`). The rule is now "keep both ends of a run, thin its
  interior"; if a third consumer appears, a small shared helper over `timeMap` (run start / run end /
  interior) would be the place to state it once. Not added here: one consumer does not justify it.

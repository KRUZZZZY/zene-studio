FIXED

# cluster new-p16-300 - Generated shapes play as steps on default clips

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-300`
(branch `bugs/qwen-new-p16-300`). Logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-300.r1/logs`.

## Verdict: REAL, fixed

The finding is real on this branch. `AutomationClip::drawShape()` wrote each sample with
`m_timeMap[tick] = AutomationNode(this, value, tick)` and left the node's curve at its default,
`Curve::Clip` (`include/AutomationNode.h:190`). A Clip segment follows the clip's progression
(`src/core/AutomationClip.cpp:929-933`), and a new clip's progression is Discrete
(`src/core/AutomationClip.cpp:125`), so `valueAt()` returned the sample's OUT value for the whole
segment: a drawn sine, triangle or saw played as held steps. The render path reads the same function
through `AutomationClip::rampValueAt()` (`src/core/AutomationClip.cpp:1019-1055`), so this was
playback and not only a readback.

## The fix (product: `src/core/AutomationClipTransforms.cpp` only)

- `drawnCurve()` (`:243`) names the curve a drawn shape gives its own segments: `Curve::Linear` for
  the continuous shapes (sine, triangle, saw, adsr - their samples are joined by the line between
  them) and `Curve::Hold` for square and random, whose contours are piecewise constant by definition.
- `AutomationClip::drawShape()` (`:270`) sets that curve on every generated node whose segment lies
  inside the range (`:298`), and leaves the node at `end` alone: its segment runs to a point the draw
  did not write. The points before and after the range keep the clip's progression, so a draw over
  part of a clip does not rewrite its other segments. The clip's own progression type is never
  rewritten.
- Thinning sibling, same file: `markThinningAnchors()` (`:485`) now treats a point INSIDE a run of
  linear segments as thinnable (the line that replaces it is the run's own line, within the
  simplifier's tolerance), through `startsOwnSegment()` (`:461`) and `continuesLinearRun()` (`:471`).
  Without this the drawn points would all be anchors and `automation.thin` would stop thinning a
  drawn shape; a point that STARTS a linear run and every hold/bend/smooth point stay anchors.

No header changed, no new control command (the `ControlCommandsSnapshot` canary is untouched), no
`src/gui` change.

## Regression test

New `tests/src/core/AutomationShapeCurveTest.cpp` (five cases, 111 code lines, registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`). It is a companion to
`AutomationLanesTest`, whose suite sits at the file-length ratchet (491 of 500 code lines after this
change; the first version of this work pushed it to 558 and Gate 7 refused it).

- `aDrawnShapeInterpolatesBetweenItsSamples` - the reported case: on a default Discrete clip a drawn
  sine reads 75 at tick 24 between samples 50 and 100; the clip's progression stays Discrete.
- `aDrawnShapeLeavesTheSegmentsOutsideItsRangeAlone` - points before/after the range and the draw's
  own last point keep `Curve::Clip`; their segments still hold; inside the range the triangle ramps.
- `aDrawnSquareAndRandomStayStepped` - the stepped siblings hold on a Linear clip.
- `aDrawnShapeKeepsItsCurveThroughSaveAndRedraw` - the curve survives save/load and a second draw
  replaces it.
- `thinningStillThinsADrawnShape` - `thin()` still removes the two collinear samples and the
  remaining segment is still the drawn straight line.

`tests/src/core/AutomationLanesTest.cpp:553` changed one expectation: after undoing
`automation.set_curve`, the point returns to the curve the DRAW wrote (`Linear`), not `Clip`. The
check keeps its exact-value strength and still fails if the undo does not restore the previous curve.

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | sine/triangle/saw/adsr on a default Discrete clip: each generated segment interpolates | `AutomationShapeCurveTest::aDrawnShapeInterpolatesBetweenItsSamples`, `...LeavesTheSegmentsOutsideItsRangeAlone` |
| sibling shapes | square and random are steps: hold on a Linear clip | `aDrawnSquareAndRandomStayStepped` |
| boundary | points before the range, after it, and the last generated point keep the clip's progression | `...LeavesTheSegmentsOutsideItsRangeAlone` |
| reconfiguration | a second draw over the same range replaces the curves; save/load keeps them | `aDrawnShapeKeepsItsCurveThroughSaveAndRedraw` |
| persisted data | old projects have no `curve` attribute, so `loadCurve()` reads `Clip` (0) and nothing about them changes | `src/core/AutomationNode.cpp:127-138`, `src/core/AutomationClip.cpp:1314`; the existing `aPointsOwnCurveDecidesTheSegmentAfterIt` still passes |
| exhaustion / refusal | `end <= start`, `step <= 0` and the `DrawShapeMaxPoints` ceiling still return before anything is edited (the new curve is only assigned after those guards and after the range is cleared) | `aDrawThatWouldNameBillionsOfPointsIsRefused` (AutomationLanesTest) passes |
| thinning | a drawn linear run still thins; a Hold point and its endpoint stay anchors | `thinningStillThinsADrawnShape`, `AutomationThinTest::thinningKeepsTheEndpointOfACustomSegment` |
| audio thread | `drawShape`/`thin` are control-thread edits under `m_clipMutex` (unchanged); the render reads node curves in `valueAt()`/`rampValueAt()` under the existing `RenderLock`; `setCurve()` stores an enum and a clamped float - no allocation, lock, wait or log added | new code, no realtime symbol used |
| platforms | only `AutomationNode::Curve` and existing API; no Qt-6-only call, nothing platform-specific | diff |

## Commands and exit codes (copied from the logs)

The regression RED/GREEN proof of `4b`, against the final product code (commit `fdcde76a7c`):

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cd <worktree> && git diff 8e48d6bd3 HEAD -- src/core/AutomationClipTransforms.cpp > .../fix-final.patch` | 0 | `step4b-final2-exits.txt` |
| 2 | `git apply -R .../fix-final.patch` | 0 | `step4b-final2-exits.txt` |
| 3 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-13-reversed.log 2>&1; echo EXIT=$?` | 0 | `build-13-reversed.log` |
| 4 | `cd build/tests && ctest -R AutomationShapeCurveTest --output-on-failure > .../test-14-reversed.log 2>&1; echo EXIT=$?` | **8** | `test-14-reversed.log`: `0% tests passed`, the five cases above fail (`aDrawnShapeInterpolatesBetweenItsSamples`: `the drawn sine held its first sample instead of ramping`) |
| 5 | `git apply .../fix-final.patch` | 0 | `step4b-final2-restore-exits.txt` |
| 6 | `cmake --build build --target zene AutomationShapeCurveTest -j4 > .../build-14-restored.log 2>&1; echo EXIT=$?` | 0 | `build-14-restored.log` |
| 7 | `ctest -R 'AutomationShapeCurveTest\|AutomationLanesTest\|AutomationThinTest' --output-on-failure > .../test-15-restored.log 2>&1; echo EXIT=$?` | **0** | `test-15-restored.log`: `100% tests passed out of 3` |

An earlier pass of the same proof was run before the test file was split and again before the
complexity refactor (`step4b-exits.txt`: `TEST5_EXIT=8`, `step4b-exits-restore.txt`:
`TEST6_EXIT=0`); both gave the same verdicts.

Family and gates:

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 8 | `cmake --build build --target tripleoscillator -j4` (the build tree had no plug-in binaries, so every instrument slot of `AutomationLanesTest` failed for an unrelated reason; this is an environment step, not a source change) | 0 | `build-2-plugin.log` |
| 9 | `ctest -R AutomationLanesTest --output-on-failure` with the tests inline (RED) | 8 | `test-2-red.log`: exactly the five new slots fail, every pre-existing slot passes |
| 10 | `cmake --build build --target zene AutomationLanesTest -j4` | 0 | `build-3-green.log` |
| 11 | `ctest -R 'AutomationLanesTest\|AutomationThinTest\|AutomationLaneChildrenTest\|AutomationPreFirstValueTest\|ControllerConversionTest\|AutomationWriteToEndTest'` | 0 | `test-4-green-family.log`: `100% tests passed out of 6` |
| 12 | `cmake --build build --target AutomationShapeCurveTest AutomationLanesTest -j4` | 0 | `build-8-companion.log` |
| 13 | `ctest -R 'AutomationShapeCurveTest\|AutomationLanesTest\|AutomationThinTest\|AutomationLaneChildrenTest\|AutomationPreFirstValueTest\|ControllerConversionTest\|AutomationWriteToEndTest'` | 0 | `test-10-green-family.log`: `100% tests passed out of 7` |
| 14 | `cmake --build build --target zene AutomationShapeCurveTest AutomationLanesTest AutomationThinTest -j4` then the same family `ctest` after the complexity refactor | 0 / 0 | `build-12-exit.txt` (`BUILD_EXIT=0`, `TEST_EXIT=0`), `test-13-family.log`: `100% tests passed out of 7` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-4-feature-check.log` |

Gate table (`gate-4-feature-check.log`):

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

Earlier gate runs found and this work fixed: `file-length` (the test file at 558 code lines ->
companion file), `fork-sources`/`all-sources-reproduce` (the new file must be committed before the
manifests derive it), `complexity` (CCN 11 in `markThinningAnchors` -> `startsOwnSegment()` and
`continuesLinearRun()`); their logs are `gate-1`-`gate-3`.

The intermediate `build-7-split.log` exit 2 is the build tree regenerating its Makefiles on the new
`tests/CMakeLists.txt` entry before the target existed; the rebuild (`build-8-companion.log`, exit 0)
is the one that counts. `test-7-green-family.log` exit 8 is a segfault in the first version of the
companion test (a `FloatModel` built as a member before `Engine::init()`); moving the model into each
slot fixed it, and the direct run `test-9-direct.log` plus `test-10` are green.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R fix-final.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R
  AutomationShapeCurveTest` -> **EXIT 8**, 0% passed, the five cases fail on assertions about the
  reported behaviour (e.g. `the drawn sine held its first sample instead of ramping`,
  `test-14-reversed.log`). Restored: `git apply fix-final.patch` (EXIT 0), rebuild (EXIT 0), `ctest`
  -> **EXIT 0**, `100% tests passed out of 3` (`test-15-restored.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Every case runs on the
  calling thread; the only inputs are tick numbers and values written by the test, and
  `AutomationClip::valueAt()` is a pure read of the time map. The random shape is drawn with the
  fixed `seed` 7, and the case first asserts the two samples it compares really differ. No
  `QThread`, no `QTest::qWait`, no clock, no audio device: `Engine::init(true)` only provides the
  `Song`.
- **The fix is at the cause and complete: every caller and sibling was checked.**
  `AutomationClip::drawShape()` has one product caller, the `automation.draw_shape` handler
  (`src/core/ControlCommandsAutomationLanes.cpp:141-163`), whose only GUI entry is the Arranger's
  "Draw Shape..." item sending that same command (`src/gui/shell/ShellCommandMenus.cpp:131`) - no
  second path to patch. The wider type the value flows into is `AutomationNode::Curve`, read by
  `valueAt()` (`src/core/AutomationClip.cpp:928-933`) and therefore by `rampValueAt()` and the render
  blocks, and written to the project by `saveCurve()`/`loadCurve()` (`src/core/AutomationNode.cpp:127-138`,
  loaded at `src/core/AutomationClip.cpp:1314`) - checked, and the new test round-trips it. The
  siblings of the drawing in the same file keep their own semantics: `flipX`'s mirror carries each
  segment's curve (`:112`, `:142`) and `transformRange` carries each point's curve (`:373`), so a
  drawn shape flipped or transformed keeps the curve it was drawn with; the other six shapes are all
  covered by `drawnCurve()`. Thinning was the one sibling that a per-point curve changes, and its
  anchor rule was adapted so `automation.thin` keeps working (`thinningStillThinsADrawnShape` plus the
  unchanged `AutomationThinTest` and `AutomationLanesTest::shapesThinTransformAndCurvesAreCommands`,
  which still reports 2 removed).
- **No collateral damage: old projects and saved data load as before, and no limit hit another
  caller.** A node element without a `curve` attribute loads as `Curve::Clip` (0), the value every
  saved project has today, so old files behave exactly as they did; only drawn segments gain the
  attribute (`saveCurve()` writes it only when it is not Clip). The clip's own progression is never
  rewritten, so a Discrete clip's other segments still step. No limit or refusal was added or moved:
  the two guards of `drawShape()` (`end <= start`, `step <= 0`, the `DrawShapeMaxPoints` ceiling)
  still return before the mutex is taken and before the range is cleared, and the fix only writes
  after them. The one existing test touched (`AutomationLanesTest.cpp:553`) kept its exact-value
  form; no test was skipped, weakened or removed, and no gate limit or baseline was changed.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable -
  the verdict is FIXED. The evidence for REAL is above: `include/AutomationNode.h:190` (the default
  curve), `src/core/AutomationClip.cpp:929-933` (Clip follows the clip's progression) and
  `src/core/AutomationClip.cpp:125` (that progression is Discrete on a new clip).

## Other findings

- `src/gui/clips/AutomationClipView.cpp:344` and `src/gui/editors/AutomationEditor.cpp:1355` choose
  the last value of a drawn segment from the CLIP's progression instead of the segment's own curve.
  The sampled body of the path goes through `valuesAfter()`/`valueAt()`, so the curve is drawn; only
  the one-tick endpoint of a custom-curve segment can be off. That is pre-existing ED-185 behaviour
  for any per-point curve, unchanged here, and out of scope for this unit.
- `tests/src/core/AutomationLanesTest.cpp` now sits at 491 of the 500 code lines Gate 7 allows; the
  next case added there needs a companion file (this unit already split one out).
- In this build tree the plug-in binaries were missing, so every instrument slot of
  `AutomationLanesTest` failed until `cmake --build build --target tripleoscillator` was run. That is
  a build-tree state, not a product defect; it is recorded so the next reader does not read those
  failures as a regression.

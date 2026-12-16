FIXED

# cluster new-p15-21 - slicing a note did not split its pitch curve (round 3)

## Round 3 - what was left, and what changed

The round-2 code on this branch already passed the review's two named cases (a cut before a delayed first
point holds the initial value: `src/core/Note.cpp:943-957`, `startsLater`; Hold / Linear / cubic carried
with the progression and per-point shape: `shapeCutCurve()` `:978`). The red evidence for those is the
round-2 section below. What round 2 could NOT carry exactly is a segment whose shape depends on its own
span or on tangents that do not exist: a **Bend** segment with a bend (shaped(t) is parameterised from the
segment's own ends, so a shortened piece bends differently) and a **cubic segment with tension 0**
(`valueAt` multiplies every tangent by the tension, so the slope at the cut has nowhere to live). Round 2
copied the Bend onto the shortened piece and wrote a slope that no tangent carried; the new regressions
show the audible result (red below).

Round 3 bakes exactly those segments (the diagnostic checkpoint's design) and leaves the exact path alone:

- `shapeIsCarried()` (`src/core/Note.cpp:880`): Hold, Linear, a Bend with bend 0 (shaped(t) = t, linear),
  and a cubic segment (per-point `Smooth`, or `Clip` in a CubicHermite clip) with tension != 0 are carried
  as before. A Bend with a non-zero bend, and a cubic segment with tension 0, are not.
- `recordBakedSegment()` (`:892`), called by `planCut()` BEFORE either half is touched: only when the cut
  falls strictly inside a segment (`segmentTick < cut < afterTick`; a cut on a point, before the first
  point or after the last one has no segment shape to bake), it records the original `valueAt` of every
  tick strictly between `segmentTick` and `afterTick` into `CutPlan::baked`.
- `buildRightCurve()` (`:943`) adds one in==out point per tick across the right piece (`putBakedPoints`),
  `shapeOpeningPoint()` / `shapeCutCurve()` (`:978`) give the segment's start node (tick 0) and every baked
  point `Curve::Linear`. The next ORIGINAL point keeps its curve and tangents (`copyPointShape`), so later
  segments are untouched.
- `trimLeftCurve()` (`:1046`) does the same for the left piece (`restoreKeptShapes()`,
  `shapeClosingPoint()`): baked points from `segmentTick+1` to `cut-1`, the pinning point at the cut, and
  the segment's start node (`segmentTick`) set Linear instead of copying the Bend / cubic curve.

Limit, stated: a baked piece is exact at every integer tick (what `valueAt(TimePos)` and the tests read),
and linear between ticks. Cost: one point per tick of the cut segment, on the two halves together.

New regressions (same file, `tests/src/core/NoteSlicePitchCurveTest.h:251-`, declared on the existing slot
line `tests/src/core/NoteEditingCommandsTest.cpp:499`), each comparing every tick of both halves with the
whole note's reading taken before the cut, through `note.slice`:

| Slot | Curve | Cuts |
|---|---|---|
| `aBendCurveKeepsItsShapeOnBothSidesOfTheCut` | `{0:0, 40:6, 80:2}`, node 0 Bend +0.6, node 40 Bend -0.6 | 1, 10, 25, 40 (on a point), 60, 79, 90 (past the last point) |
| `aCubicCurveWithoutTensionKeepsItsShapeOnBothSidesOfTheCut` | CubicHermite, tension 0, `{0:0, 24:6, 48:0, 72:4}` | 1, 12, 23, 24 (on a point), 36, 48 (on a point), 60, 80 (past the last point) |
| `aMixedPerPointCurveKeepsItsShapeOnBothSidesOfTheCut` | CubicHermite clip, node 0 Hold, 20 clip-cubic, 40 Linear, 60 Bend -0.4, `{0:1, 20:6, 40:2, 60:5, 80:1}` | 10, 20, 30, 40, 50, 60, 70, 95 |

### Round-3 proof (step 4b; product file `src/core/Note.cpp` only)

```
git diff -- src/core/Note.cpp > logs/fix.patch       EXIT=0 (207 lines)
git apply -R logs/fix.patch                          EXIT=0
cmake --build build --target NoteEditingCommandsTest -j4   EXIT=0   (build-12-red.log)
cd build/tests && ctest -R NoteEditingCommandsTest --output-on-failure   EXIT=8   (test-12-red.log)
git apply logs/fix.patch                             EXIT=0
cmake --build build --target NoteEditingCommandsTest -j4   EXIT=0   (build-12-green.log)
cd build/tests && ctest -R NoteEditingCommandsTest --output-on-failure   EXIT=0   (test-12-green.log)
```

Red (`test-12-red.log`, 25 passed, 3 failed; the five older slice slots pass): `aBendCurve...` fails 6
times ("the right half reads 0.0539017 at its tick 1, the whole note read 0.074453 there"),
`aCubicCurveWithoutTension...` 8 times ("the left half reads 0.0590278 at its tick 1, the whole note read
0.0303819 there"), `aMixedPerPointCurve...` once ("the left half reads 4.19961 at its tick 61, the whole
note read 4.50059 there"). Green (`test-12-green.log`): all pass. One earlier green run (`test-10.log`,
EXIT=8) failed only on my own fixture assertion in the Bend slot (`valueAt(60) > 4` on a falling segment);
I corrected the fixture sanity check, not any expectation about the halves (`test-11.log` EXIT=0).

Gates (round 3), `feature-1.log`: EXIT=0, all eight rows PASS (fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

Delegation: Haiku ran every build / ctest / gate command and the red-green patch reversal (four starts);
I wrote the fix, the tests and this report and reviewed the results.

---

# Round 2 (kept: the evidence for the delayed-first-point, Hold and cubic cases)

Round 1 cut the curve at the cut point but got two things wrong, and the reviewer was right on both:

1. **A cut before the curve's first point ramped.** Round 1 put a point at the right half's tick 0 with the
   value the curve read at the cut (0 there), and the shifted first point after it - so a Linear curve
   ramped 0 -> first value where the whole note had HELD its initial value and then stepped
   (`AutomationClip::valueAt` answers the pre-first value before the first node, `src/core/AutomationClip.cpp:885-898`).
   Red evidence: `logs/test-5-red.log`, "the right half reads 0.5 at its tick 1, the whole note read 0 there".
2. **Hold and cubic curves lost their shape.** Round 1 recreated the right half's curve with
   `createDetuning()`, which sets the Linear progression (`src/core/Note.cpp:804-813`), and put the cut
   point with no tangent and no curve of its own - so a Discrete curve ramped and a cubic segment bent.
   Red evidence (`logs/test-5-red.log`): "the right half reads 4.08333 at its tick 1, the whole note read 4"
   and, on the cubic case, "the left half reads 0.336372 ... the whole note read 0.259983" /
   "the right half reads 3.9375 ... the whole note read 4.05686".

## Decision: REAL, and both points were live defects of the round-1 fix

The finding itself was already established in round 1: `sliceNotes` built the right half with
`Note half = *note;` (`src/core/ControlCommandsNoteClipboard.cpp:152`), the copy constructor shares the
curve (`src/core/Note.cpp:224`), `Note::clone()` deep-copies it unchanged (`src/core/Note.cpp:326`), and a
point is a tick from ITS OWN note's start (`src/core/ControlCommandsNoteCurves.cpp:25-29`). Round 2 keeps
that diagnosis and fixes the two defects in the way the round-1 fix re-anchored the curve.

## The fix (round 2)

**One reading of the curve, from the code that plays it.** `AutomationClip` now publishes what a cut needs:

- `AutomationClip::CurveSample { value, slope }` and `sampleAt()` / `sampleBefore()`
  (`include/AutomationClip.h:307-329`, definitions `src/core/AutomationClip.cpp:1014-1060`), where
  `sampleBefore()` is the limit FROM THE LEFT (the value the segment ending at the tick reaches) and
  `sampleAt()` the right-hand one.
- They share one formula with playback: `valueAt(timeMap::const_iterator, offset)` is now
  `sampleSegment(v, offset).value` (`src/core/AutomationClip.cpp:918-923`), and `sampleSegment` /
  `progressionSample` (`:934-1010`) hold the Discrete / Linear / CubicHermite arithmetic and add the
  derivative, term for term from the same expressions - so the value a cut pins can never drift from the
  value playback reads.
- A Bend segment's slope is the derivative of the shaped() term `bendValueAt()` uses
  (`src/core/AutomationClipTransforms.cpp:472-484`).

**Why a truncated cubic is exactly representable.** A stored tangent is the segment's slope per tick
OVER the clip's tension (`m1 = outTangent * span * tension`), so it does not change when a segment's span
does. Re-anchoring a Hermite segment at the cut therefore needs exactly the value and the derivative
there, which is what `sampleAt()`/`sampleBefore()` return; `tangentFor()` (`src/core/Note.cpp:848-851`)
converts them back.

**Both halves from that one reading** (`CutPlan planCut()` `src/core/Note.cpp:870-886`, read before
anything is touched):

- The right half (`buildRightCurve()` `src/core/Note.cpp:894-908`) takes the source's progression type and
  tension, so a Discrete curve still holds and a cubic still curves; it opens on a point with the value
  and the rate at the cut - or, when a point sits exactly on the cut, on a copy of that point - and keeps
  every later point moved back to its own start.
- **A cut before the curve's first point** puts no opening point at all and removes the `0@0` point
  `AutomationClip::addObject()` seeds (`src/core/AutomationClip.cpp:209-213`), so the half holds the
  initial value until the shifted first point, exactly as the whole note did.
- Every carried point keeps its own curve, bend, tangents and locked flag (`shapeCutCurve()`
  `src/core/Note.cpp:913-930`); removing points regenerates neighbours' tangents, so the kept points take
  their shape back from the source (`trimLeftCurve()` `src/core/Note.cpp:936-963`).
- The left half drops the points at or after the cut and pins the value it had reached at the cut, with
  the rate it was climbing at, so its last segment keeps the shape it was cut through. A curve whose
  points all lie before the cut is not touched at all; one that begins at or after it ends up empty, which
  is what the whole note played there.

`Note::splitDetuning` itself (`src/core/Note.cpp:967-982`) is now just the orchestration, and its header
contract (`include/Note.h:407-428`) states the behaviour this round implements.

**What round 2 left inexact (fixed in round 3 above):** a Bend segment was re-anchored at the cut value
with the same bend parameter and the derivative there; a bend is parameterised from its own start, so a
truncated one was close, not identical (likewise tension-0 cubics). No project file, control command, undo step or audio-thread path is touched: the work is the
command handler / piano-roll knife on the control thread, one checkpoint each, and `valueAt`'s results are
unchanged (the same expressions, term for term).

## The regression tests

`tests/src/core/NoteSlicePitchCurveTest.h` (slots of the existing `NoteEditingCommandsTest` target,
declared `tests/src/core/NoteEditingCommandsTest.cpp:498-499`, registered in `tests/fork-sources.txt` and
`tests/all-sources.txt`). It compares **evaluated curve values at every tick**, through the same
`AutomationClip::valueAt` playback uses (`NotePlayHandle` reads the note's detuning with it), against the
whole note's readings taken before the cut - not just the points, which is what lets a ramp where the
curve held fail:

| Slot | Case | Asserts |
|---|---|---|
| `sliceCutsThePitchCurveAtTheCut` (:111) | Linear `{0:0, 48:+6}` cut at 24; and a cut at 36 past the last point | the halves' points and the cut value, one undo restores the whole curve, and a cut past the last point gives the right half `{0@6}` and leaves the left untouched |
| `theKnifeCutSplitsThePitchCurveToo` (:147) | `MidiClip::splitNotesAlongLine` (the piano roll knife) | both halves' points, the same cut |
| `aCutBeforeTheCurveStartsHoldsTheInitialValue` (:164) | curve `{24:+6, 72:+3}` (the tick-0 seed removed, as a loaded project can have), cut at 12 | every tick of both halves equals the whole note's: held before the first point, stepped at it |
| `aHoldCurveKeepsHoldingOnBothSidesOfTheCut` (:184) | Discrete `{0:4, 48:6}`, cut at 24 | every tick of both halves stays 4 until the shifted point |
| `aCubicCurveKeepsItsShapeOnBothSidesOfTheCut` (:203) | CubicHermite `{0:0, 24:6, 48:0, 72:4}`, cut at 12 | every tick of both halves matches the spline it was cut out of (tolerance 1e-3 semitones, i.e. 1/1000 of a semitone) |

Deterministic: no clock, no sleep, no second thread; fixed literals through `note.pitch_curve_set`, a
fixed progression type on the clip (what a project's `prog` attribute loads), fixed cut ticks, and every
assertion reads `valueAt` on state that exists when the command returns.

## Commands and exit codes (this session)

From the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-21`
unless a row says `build/tests`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-21.r2/logs`. EXIT codes are the unpiped ones.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| first build of the round-2 fix | `cmake --build build --target zene NoteEditingCommandsTest -j4` | 2 | `build-1-round2.log` (`sampleAt` declared `float`; fixed) |
| fix build | same | 0 | `build-2-round2.log` |
| first run (fixture bug in the new slot: the `addObject()` seed) | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` | 8 | `test-1-green.log` (24 passed, 1 failed: `before[23]` 5.75) |
| diagnosis build+run | `cmake --build build --target NoteEditingCommandsTest -j4` then the same ctest | 0 / 8 | `build-3-diag.log`, `test-2-diag.log` (`DIAG points 0@0.000 24@6.000 72@3.000`) |
| GREEN build | `cmake --build build --target zene NoteEditingCommandsTest -j4` | 0 | `build-4-green.log` |
| GREEN run | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` | 0 | `test-3-green.log` (100% passed) |
| family build (34 targets, notes + automation) | `cmake --build build --target NoteEditingCommandsTest AutomationPreFirstValueTest SampleAccurateAutomationTest AutomationRenderLockTest AutomationRenderAllocationTest AutomationScratchWorkTest AutomationPrepassProofTest AutomationLanesTest AutomationWriteToEndTest AutomationThinTest AutomationClipDisconnectTest AutomationTrackTest AutomationModesTest NoteCurvesAcrossTest NoteNoOpEditUndoStepTest NoteCommandTransactionsTest NoteTransformTest NoteShapeValidationTest NoteSelectionIdentityTest NoteToolsTest NoteToolsValidationTest SlideNotesTest ControlNoteNoOpUndoTest ControlNoteScaleVerbsTest ControlNoteExpressionCommandsTest NotePlaybackTest UndoHonestyTest ClipLinkTest NoteEditorTest MidiClipControllersLoadTest MidiClipLinkedEditTest PianoRollUndoKeyTest NoteStartAllocationTest NoteGridTest -j4` | 0 | `build-5-family.log` |
| family run | `ctest -R '^(…the same 34…)$' --output-on-failure` | 0 (34/34) | `test-4-family.log` |

### Step 4b - the tests catch both defects (product files only)

```
git diff -- include/Note.h include/AutomationClip.h src/core/Note.cpp \
  src/core/AutomationClip.cpp src/core/AutomationClipTransforms.cpp > $LOG/fix.patch   DIFF_EXIT=0  (527 lines)
git apply -R $LOG/fix.patch                                                            REVERT_EXIT=0
cmake --build build --target zene NoteEditingCommandsTest -j4 > build-6-red.log         BUILD=0
cd build/tests && ctest -R '^NoteEditingCommandsTest$' --output-on-failure \
  > $LOG/test-5-red.log                                                                TEST_EXIT=8
git apply $LOG/fix.patch                                                               REAPPLY_EXIT=0
cmake --build build --target zene NoteEditingCommandsTest -j4 > build-7-green.log       BUILD=0
cd build/tests && ctest -R '^NoteEditingCommandsTest$' --output-on-failure \
  > $LOG/test-6-green.log                                                              TEST_EXIT=0
```

`test-5-red.log` without the round-2 product change (round 1's behaviour, which the reviewer rejected):

```
PASS   : NoteEditingCommandsTest::sliceCutsThePitchCurveAtTheCut()
PASS   : NoteEditingCommandsTest::theKnifeCutSplitsThePitchCurveToo()
FAIL!  : NoteEditingCommandsTest::aCutBeforeTheCurveStartsHoldsTheInitialValue() 'std::abs(actual - expected) < 1e-3f' returned FALSE. (the right half reads 0.5 at its tick 1, the whole note read 0 there)
FAIL!  : NoteEditingCommandsTest::aHoldCurveKeepsHoldingOnBothSidesOfTheCut() 'std::abs(actual - expected) < 1e-3f' returned FALSE. (the right half reads 4.08333 at its tick 1, the whole note read 4 there)
FAIL!  : NoteEditingCommandsTest::aCubicCurveKeepsItsShapeOnBothSidesOfTheCut() 'std::abs(actual - expected) < 1e-3f' returned FALSE. (the left half reads 0.336372 at its tick 1, the whole note read 0.259983 there)
FAIL!  : NoteEditingCommandsTest::aCubicCurveKeepsItsShapeOnBothSidesOfTheCut() 'std::abs(actual - expected) < 1e-3f' returned FALSE. (the right half reads 3.9375 at its tick 1, the whole note read 4.05686 there)
Totals: 22 passed, 3 failed, 0 skipped, 0 blacklisted, 547ms
0% tests passed, 1 tests failed out of 1
```

`test-6-green.log` with it: `100% tests passed out of 1`, EXIT=0 (25 slots).

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1.log 2>&1
EXIT=0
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

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Yes. Round 3 (the Bend, tension-0 and mixed slots): `git apply -R` EXIT=0, build EXIT=0, ctest EXIT=8
(`test-12-red.log`, 3 slots failing), `git apply` EXIT=0, build EXIT=0, ctest EXIT=0 (`test-12-green.log`). Round 2 (the
delayed-first-point, Hold and cubic slots):
step 4b above, with the final test layout: `git apply -R` EXIT=0, build EXIT=0 (`build-6-red.log`), ctest
EXIT=8 with the three new slots failing for exactly the reviewer's reasons (`test-5-red.log`), `git apply`
EXIT=0, build EXIT=0 (`build-7-green.log`), ctest EXIT=0 (`test-6-green.log`). The two round-1 slots keep
passing in both directions, so the red is the two reported defects and nothing else.

**The test is deterministic: no wall-clock timing, sleeps or races (the seam and the injected values are named here).** No clock, no sleep, no second
thread. The seam is `AutomationClip::valueAt` - the same call `NotePlayHandle` makes for the note's
detuning - driven on injected values: fixed curve literals through `note.pitch_curve_set`, a fixed
progression type set on the clip (what a project's `prog` attribute loads), fixed cut ticks, a fixed note
length, and comparisons against readings taken from the whole note in the same process. No render period,
timer or thread is involved; the cubic case uses a 1e-3-semitone tolerance for float arithmetic, not for
timing.

**The fix is at the cause and complete: every caller and sibling of what I changed was checked and stays consistent.** The cause is
that the halves were re-anchored without the curve's shape. Round 2 takes the value AND the rate from the
code that plays the curve (`sampleAt`/`sampleBefore`, sharing `valueAt`'s formula), copies the progression
type and tension, and keeps every point's own curve/tangents. Callers/siblings: `note.slice`
(`src/core/ControlCommandsNoteClipboard.cpp:160`), `MidiClip::splitNotes` (`src/tracks/MidiClip.cpp:370`)
and `MidiClip::splitNotesAlongLine` (the piano roll knife, `src/tracks/MidiClip.cpp:406`, driven by
`src/gui/editors/PianoRoll.cpp:2432`) all go through `Note::splitDetuning`; the knife has its own slot.
`valueAt`'s own results are unchanged - the refactor keeps its expressions term for term - and
`AutomationPreFirstValueTest`, `SampleAccurateAutomationTest`, `AutomationRenderLockTest`,
`AutomationRenderAllocationTest`, `AutomationScratchWorkTest` and `AutomationPrepassProofTest` all pass in
the 34-test family run (`test-4-family.log`).

**No collateral damage: old projects and saved data still load as before, and any limit or check I added does not hit other callers that legitimately exceed it.** No serialization, loader,
file-format, command, vocabulary or gate change; `Note::splitDetuning` still returns before touching
anything when a note has no curve (`src/core/Note.cpp:969`), and a curve whose points all lie before the
cut is not rewritten at all (`trimLeftCurve()` returns without a point when nothing was dropped), so the
saved bytes of an unaffected half do not change. No limit or check was added, so no other caller can start
being refused. `include/AutomationClip.h`, `src/core/AutomationClip.cpp`, `include/Note.h` and
`src/core/Note.cpp` are declared in `tests/upstream-modifications.txt`; `AutomationClipTransforms.cpp` is
fork-NEW and already registered in `tests/fork-sources.txt`.

**Undo, commands, realtime.** No control command was added or renamed (the commands snapshot is
untouched), and the curve edits ride the checkpoint each path already took - `sliceCutsThePitchCurveAtTheCut`
asserts that one `control.undo` brings the whole note and its whole curve back. `sampleAt`/`sampleBefore`
take the clip's own recursive mutex exactly as `valueAt` does and allocate nothing; they are called only
from the command handler and the piano-roll knife (control thread), nothing on the audio thread changed,
and `valueAt` keeps the lock it always took (the render thread reaches it under `AutomationClip::RenderLock`).

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.** Not
applicable: the verdict is FIXED, with the red output quoted above.

**Sibling commands in the command file I changed.** `src/core/ControlCommandsNoteClipboard.cpp` registers
`note.remove_many`, `note.slice`, `note.copy`, `note.cut`, `note.paste` and `note.duplicate`. Only
`note.slice` changes a note's timing in place, so only it cuts a curve: the removals delete notes (their
curves leave with them), `note.copy` puts whole notes on the process clipboard (correct unchanged), and
`note.paste`/`note.duplicate` place copies of whole notes, which get a fresh deep-copied curve through
`Note::clone()`. `note.ratchet` (a different file) is listed under Other findings.

## Other findings

- `AutomationClip::addObject()` seeds a point at tick 0 (`src/core/AutomationClip.cpp:209-213`) on a fresh
  clip. That is invisible in playback (it matches the model's own value) but it means a curve authored
  through a command always has a point at 0, and a test that wants a delayed first point has to remove it -
  a loaded project's curve has no such seed. Worth stating in the class's own documentation; not changed
  here.
- (Round 3) A Bend segment (non-zero bend) and a tension-0 cubic cannot be truncated by moving end
  points, so a cut through one now bakes a point per tick (exact at integer ticks, linear between them).
  Hold, Linear and tension != 0 CubicHermite stay on the exact tangent path.
- `note.ratchet`, `note.repeat` and `note.flam` still shorten or repeat notes without trimming the pitch
  curve - the same class of defect as `note.slice` had, in a different verb family. Not touched here.
- The lane build tree cannot take a new test target: configuring is refused by the build guard, so new
  tests live in an existing target and Gate 7 headroom decides where (`NoteEditingCommandsTest.cpp` is at
  499 of 500 code lines, hence the companion header).

FIXED

# Cluster new-p17-94: Clone Steps extends notes but leaves controller curves un-cloned

Round 2. Round 1's repeat was stored-point based and a reviewer showed it broke three things: it
turned the repeated boundary point into an interpolation target for the *original* half (tick 144
played 50 instead of 100), it overwrote an existing point at a copied tick, and its offset guard did
not cover the sum `point.tick + offset`. This round replaces it with a value contract: the first half
plays exactly what it played, the second half plays those same values one half further along, a lane
that already carries points in the second half is left alone, and every copied tick is checked in wide
arithmetic before it is narrowed.

## The finding, and why it is REAL on this branch

`MidiClip::cloneSteps()` doubles a beat clip's step count and copies the step notes into the new
second half. Before this cluster it never touched `m_controllers`, so the new half held the curve's
last value. `m_controllers` is serialised as a child of the clip's own element
(`src/tracks/MidiClip.cpp:484`), and `InstrumentTrack::play` reads the lanes under `tryLock` - the
lanes are clip content with clip-time ticks, exactly like note positions, which is what
`scaleControllers()` already assumes when a time scale moves both by the same factor
(`src/core/ControlCommandsClipArrange.cpp:144-159`).

A step's tick is `TimePos::stepPosition(step)` = `step * ticksPerBar() / stepsPerBar()`
(`include/TimePos.h:153`), the position `setStep()` places the copied notes at; with
`DefaultTicksPerBar = 192` and `DefaultStepsPerBar = 16` (`include/TimePos.h:39-41`) a one-bar clip's
second half starts at tick 192.

## What the repeat does now (current tree)

| Line | What |
| --- | --- |
| `src/tracks/MidiClip.cpp:634` | `secondHalfStart()`: the second half's tick in `long long` |
| `src/tracks/MidiClip.cpp:645` | `laneIsRepeatable()`: the lane must carry points, every one inside the first half, and `offset + last tick` must still fit a `tick_t` - the wide check over every tick the repeat will write, before anything is narrowed |
| `src/tracks/MidiClip.cpp:656` | `needsTailPin()`: whether a point just before the boundary is needed to keep the first half's held tail from sloping toward the repeat |
| `src/tracks/MidiClip.cpp:667` | `repeatedPoints()`: the tail pin at `offset-1`, the boundary step at `offset` (the value the first half holds at tick 0, so a curve whose first point is later still repeats its held value), then the shifted copies |
| `src/tracks/MidiClip.cpp:682` | `repeatControllerCurves()`: builds every lane first, then writes them through `MidiClip::setControllerPoints` (`:487`), the existing locked seam |
| `src/tracks/MidiClip.cpp:721` | the call in `cloneSteps()`, after the note loop and before `updateLength()` |

Why the boundary pair is needed: `ControllerLane::valueAt()` (`src/core/MidiClipControllers.cpp:64`)
interpolates linearly between points, holds before the first and after the last, and is stepped (not
interpolated) for program change. With `0:0, 96:100` and copies at `192:0, 288:100` the segment
`(96, 192)` interpolates 100 -> 0, so tick 144 plays 50 where it used to play 100. The tail pin at
`191:100` makes `(96, 191)` constant 100 - exactly the held value the first half already played - and
`191`/`192` are adjacent integers, so no tick in between exists. The boundary step at `192` is the
value the first half holds at tick 0 (`points.front().value`), which is what a curve whose first point
is at, say, tick 48 is held at everywhere before it.

**Non-destructive destination.** A lane that already carries a point at or past `offset` is left
exactly as it is. This is not laziness: with a point `q >= offset`, the first half's tail interpolates
`last -> q`, and every construction of the repeat writes a point between them - so repeating there
would rewrite values the first half already plays, which is the round-1 defect the reviewer measured.
The order of priorities is therefore: (1) never change a value the first half plays, (2) never move or
delete a point the lane already has, (3) repeat the curve in the free destination. The reviewer's
example (`0:0, 192:20`) now keeps `192:20` and leaves the lane untouched; the case and the played
values are pinned by a test.

## Test matrix (written before the product change; checked against the round-1 code for RED)

The cases live in the existing controller-lane test file, `tests/src/core/MidiClipControllersLoadTest.cpp`
(a new test target is impossible in a lane: the build guard refuses to reconfigure, `cmake -S . -B
build` exits 97 - round 1's `build-1.log`/`configure-1.log` in the r1 log folder).

| Path | Case | What it asserts |
| --- | --- | --- |
| normal | `clonedStepsRepeatTheControllerCurve` (`:223`) | stored `0:0 96:100 191:100 192:0 288:100`, `steps` 32, 8 notes |
| regression (values) | `theFirstHalfKeepsEveryValueItPlayed` (`:246`) | `valueAt` at ticks `0,1,48,95,96,144,191` is byte-identical before and after; 144 is 100 |
| normal (values) | `theSecondHalfReplaysTheFirstHalf` (`:262`) | the same values one half further along (`+192`) |
| held value | `aLaneWhoseFirstPointIsAfterZeroRepeatsItsHeldValue` (`:276`) | `48:10, 96:60` -> `48:10 96:60 191:60 192:10 240:10 288:60`; 0/48/96/144/191 and 192/240/288/336/383 both mapped |
| no data loss | `aPointInTheSecondHalfIsKeptAndItsLaneIsLeftAlone` (`:296`) | `0:0, 192:20` survives and the played values do not move |
| reconfiguration | `clonedStepsFollowTheClipsStepCount` (`:311`) | after `addSteps()` the repeat is at 384, not 192 |
| every lane kind | `everyLaneKindRepeats` (`:329`) | CC, pitch bend and stepped program change each repeat with their identity; stepped values before the boundary unchanged |
| persistence | `theRepeatedCurveSurvivesASaveAndLoad` (`:352`) | the cloned curve is what the element carries and what `restoreState` brings back |
| no lane | `aClipWithNoLaneStillClonesItsNotes` (`:374`) | a clip with no lane clones exactly as before |
| exhaustion | `aCopiedTickThatDoesNotFitLeavesTheLaneAlone` (`:390`) | after 24 clones the second half (1,610,612,736) fits but `+1000000000` does not; the lane is untouched |
| audio thread | not applicable | `cloneSteps()` is a GUI slot (`src/gui/clips/MidiClipView.cpp:332`, `src/gui/editors/PatternEditor.cpp:309`); the lane write takes the track mutex through the same seam the CC command path uses and the render thread only `tryLock`s. No render code touched. |
| platform | not applicable | no new API beyond `QStringList`/`QLatin1Char`; plain C++ containers the file already uses; Qt 5/MSVC unaffected |

## Commands and results (logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-94.r2/logs/`)

| Step | Command (from the worktree unless stated) | Result |
| --- | --- | --- |
| save the product diff | `git diff -- src/tracks/MidiClip.cpp > logs/fix.patch` | **EXIT=0**, 109 lines, md5 `1e00f9b836802f68e2cab9318b34487f` |
| revert it (RED state = committed round-1 code) | `git apply -R logs/fix.patch` | **EXIT=0** |
| RED build | `cmake --build build --target MidiClipControllersLoadTest -j4 > logs/build-7-red-final.log 2>&1; echo BUILD_EXIT=$?` | **BUILD_EXIT=0** |
| RED run | from `build/tests`: `ctest -R MidiClipControllersLoadTest --output-on-failure > logs/test-7-red-final.log 2>&1; echo TEST_EXIT=$?` | **TEST_EXIT=8** - `Totals: 6 passed, 8 failed` |
| re-apply | `git apply logs/fix.patch` | **EXIT=0** |
| GREEN build | `cmake --build build --target MidiClipControllersLoadTest zene -j4 > logs/build-8-green-final.log 2>&1; echo BUILD_EXIT=$?` | **BUILD_EXIT=0** (test binary and `zene`) |
| GREEN run | from `build/tests`: `ctest -R "MidiClip\|ClipSerialisationTest\|ControllerConversionTest\|MidiExportTest\|LegacyPatternUpgradeTest\|ClipTransposeTest" --output-on-failure > logs/test-8-green-final.log 2>&1; echo TEST_EXIT=$?` | **TEST_EXIT=0** - 8/8 targets passed |
| family build (all GUI siblings) | `cmake --build build --target zene MidiClipControllersLoadTest MidiClipStepMenuTest MidiClipLinkedEditTest ClipSerialisationTest ControllerConversionTest MidiExportTest LegacyPatternUpgradeTest ClipTransposeTest -j4 > logs/build-4-family.log 2>&1; echo BUILD_EXIT=$?` | **BUILD_EXIT=0** |
| family run | from `build/tests`: `ctest -R "MidiClip\|ClipSerialisationTest\|ControllerConversionTest\|MidiExportTest\|LegacyPatternUpgradeTest\|ClipTransposeTest" --output-on-failure > logs/test-4-family.log 2>&1; echo TEST_EXIT=$?` | **TEST_EXIT=0** - 8/8 targets passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check.log 2>&1; echo EXIT=$?` | **EXIT=0** - all eight rows PASS, `RESULT: PASS` |

The RED run is the same test file that the GREEN run exercised: the product patch is the only thing
reverted between them (the git diff of the test file is identical in both builds).

### What the RED run shows, per review item

The round-1 code, with the new cases:

- **"Adding the repeated boundary point changes the original curve."** `theFirstHalfKeepsEveryValueItPlayed`:
  actual `0:0 1:1 48:50 95:99 96:100 144:50 191:1`, expected `0:0 1:1 48:50 95:99 96:100 144:100 191:100`
  - exactly the reviewer's 144: 100 -> 50 (and the tail down to 1).
- **"An existing point at a copied tick is overwritten."** `aPointInTheSecondHalfIsKeptAndItsLaneIsLeftAlone`:
  actual `0:0 192:0`, expected `0:0 192:20` - `192:20` was lost to the appended `192:0`.
- **"The offset guard does not guard the sum."** `aCopiedTickThatDoesNotFitLeavesTheLaneAlone`:
  actual `-1684354560:42 1000000000:42`, expected `1000000000:42` - the copied tick wrapped
  (`2,610,612,736 - 2^32`), proving the sum needed the wide check.

`theSecondHalfReplaysTheFirstHalf` passes in the RED run on purpose: round 1's second half did replay
the values; its defect was the first half. It is kept as the contract for that half.

## Collateral, realtime and undo

- **Old projects / saved data.** No loader, serialiser or format change. A clip with no lane, and a
  clip that is never cloned, are untouched (`aClipWithNoLaneStillClonesItsNotes`,
  `theRepeatedCurveSurvivesASaveAndLoad`). Points outside the first half are neither moved nor lost.
- **The checks cannot hit a legitimate clone.** The loader caps `steps` at
  `INT_MAX / (2 * ticksPerBar)` (`src/tracks/MidiClip.cpp:544-549`) = 5,592,405 here, whose second half
  is tick 67,108,860 - far inside `tick_t`, and whose copies of any first-half point are inside it too.
  Only nested doublings past `INT_MAX / 12` steps reach the refusal, where the note-copy loop's own
  `stepPosition()` is already past `int` (the separate unbounded-doubling finding below).
- **Siblings checked.** `addSteps()` adds empty steps and repeats nothing (unchanged); `removeSteps()`
  drops notes and leaves lanes as data it does not own; the command path (`scaleControllers`) and this
  fix both write through `MidiClip::setControllerPoints`, which sorts, de-duplicates per tick and resets
  the lane's `lastSent`/`lastTick` so the render thread sends the new curve from wherever the clip is.
  `ControllerLane`'s copy constructor (which drops the render thread's `lastSent`/`lastTick`) is what
  the lane copies use.
- **Realtime.** Nothing added runs on the audio thread; `cloneSteps()` is reached from the clip context
  menu and the Pattern Editor toolbar. The lane write takes the instrument track's mutex exactly as the
  existing CC command path does, and the render thread only ever `tryLock`s.
- **Undo.** `cloneSteps()` had no journal checkpoint before this cluster and still has none: no
  checkpoint added or removed, no control command added.

## Other findings (not fixed here)

1. `ClipLinks::writeContent()` mirrors notes only (`src/core/ClipLinks.cpp:189`), so members of a link
   group can carry different controller curves while their notes agree.
2. `cloneSteps()` still doubles `m_steps` without a bound (cluster new-p15-117, cluster
   review-5d126c685); this fix only makes its own tick arithmetic overflow-safe.
3. A lane with a point at or past the second half's start keeps its own curve there instead of getting
   the repeat (documented above). Making that case repeat would need a representation that can both
   keep the first half's interpolation toward that point and insert a step at the boundary; the
   existing `ControllerPoint` list cannot express both, so it is left as a stated limit.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuild): **TEST_EXIT=8**, `Totals: 6 passed, 8 failed`
   (`logs/test-7-red-final.log`). Restored (`git apply logs/fix.patch`, rebuild): **TEST_EXIT=0**, 8/8
   targets (`logs/test-8-green-final.log`). Builds were `BUILD_EXIT=0` both times.
2. **Deterministic.** No timers, sleeps, threads or wall-clock values. The cases inject clip points,
   tick samples and step counts, and the only external input is `Engine::init(true)` in `initTestCase`
   (the `ClipSerialisationTest` idiom). The exhaustion case is a pure integer chain of 24 clones.
3. **Fix at the cause, every caller and sibling checked.** Both entries into `cloneSteps()` are covered
   (`src/gui/clips/MidiClipView.cpp:332` menu action, `src/gui/editors/PatternEditor.cpp:309` editor
   loop over every instrument track); the writer is the existing `setControllerPoints` seam whose
   sort/de-duplicate/`lastSent` semantics are kept; `addSteps()`/`removeSteps()`/`scaleControllers()`
   were read and are consistent; `valueAt()`'s held/interpolated/stepped rules are what the tests
   assert.
4. **No collateral damage.** See "Collateral" above: no serialisation or limit change, and the two new
   refusals (destination occupied, tick unstorable) cannot fire for a clip whose lane lies in its own
   first half, i.e. every clip written by the UI. `ClipSerialisationTest`, `ControllerConversionTest`,
   `MidiExportTest`, `LegacyPatternUpgradeTest`, `ClipTransposeTest`, `MidiClipLinkedEditTest` and
   `MidiClipStepMenuTest` all pass (exit 0).
5. **Verdict is FIXED**, not ALREADY-FIXED or FALSE-POSITIVE: the pre-cluster
   `src/tracks/MidiClip.cpp:627` copies notes and nothing else, and the RED run above shows the lanes
   un-repeated (round 1) and the three reviewer-measured defects on this branch.

### The three review items, answered

- *First-half values / interpolation / first point after zero*: the tail pin at `offset-1` plus the
  boundary step at `offset` (from the value held at tick 0). Pinned by
  `theFirstHalfKeepsEveryValueItPlayed` (values at 0,1,48,95,96,144,191 unchanged) and
  `aLaneWhoseFirstPointIsAfterZeroRepeatsItsHeldValue` (0/48 held value, repeated).
- *Non-destructive treatment of existing destination points*: such a lane is left exactly as it is;
  `aPointInTheSecondHalfIsKeptAndItsLaneIsLeftAlone` asserts the points and the played values.
- *Checked wide arithmetic for every copied tick*: `laneIsRepeatable()` checks
  `offset + last tick` in `long long` against `tick_t` before any narrowing, and every copy is formed
  in `long long` too; `aCopiedTickThatDoesNotFitLeavesTheLaneAlone` drives the exact case
  (1,000,000,000 + 1,610,612,736) and the RED run shows the wrap it prevents.

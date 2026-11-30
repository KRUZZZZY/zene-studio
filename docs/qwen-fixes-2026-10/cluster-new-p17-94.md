FIXED

# Cluster new-p17-94: Clone Steps extends notes but leaves controller curves un-cloned

`MidiClip::cloneSteps()` doubles a beat clip's step count and copies the step notes into the new
second half, so the second half is the first half over again. It never touched the clip's controller
lanes (`MidiClipControllers`, "0.5.0 L07"), so the new half held the curve's last value instead of
replaying it. The fix repeats the first half's points at the tick of the step the first copied note
lands on.

## Evidence (file:line, current tree)

**The gap.** Pre-fix `src/tracks/MidiClip.cpp:627` is `MidiClip::cloneSteps()`; the finding's `:632`
is the note-copy loop inside it (`setStep(oldLength + i, true)` plus key/length/panning/volume
copies). Nothing in that function referenced `m_controllers`, and nothing else repeated a lane:
`grep`-equivalent search for `m_controllers` in `src/tracks/MidiClip.cpp` finds only the copy
constructor (`:65`), `saveSettings` (`:484`), `setControllerPoints` (`:487`) and `loadSettings`
(`:573`). So a clone left the lanes exactly as they were.

**The content is the clip's, so it must repeat with the clip.** `m_controllers` is serialised as a
child of the clip's own element (`src/tracks/MidiClip.cpp:484`), and `InstrumentTrack::play` reads
the lanes under `tryLock`; a lane is clip content with clip-time ticks, exactly like note positions -
that is what `scaleControllers()` already assumes when a time scale moves both by the same factor
(`src/core/ControlCommandsClipArrange.cpp:144-159`).

**The offset.** A step's tick is `TimePos::stepPosition(step)` = `step * ticksPerBar() /
stepsPerBar()` (`include/TimePos.h:153`), which is the position `setStep()` places the copied notes
at. With `DefaultTicksPerBar = 192` and `DefaultStepsPerBar = 16` (`include/TimePos.h:39-41`) one
step is 12 ticks, so the default one-bar clip's second half starts at tick 192.

**Fixed (current tree):**

| Line | What |
| --- | --- |
| `src/tracks/MidiClip.cpp:635` | `secondHalfIsStorable()`: the second half's tick in `long long`, refused when no `tick_t` can hold it |
| `src/tracks/MidiClip.cpp:646` | `repeatControllerCurves()`: every lane's points plus a copy of the points that lie in the first half, at `+offset`; applied with `setControllerPoints()` (the existing locked write seam) |
| `src/tracks/MidiClip.cpp:693` | the call in `cloneSteps()`, after the note loop and before `updateLength()` |

## Test matrix (written before the fix)

The regression cases live in the existing controller-lane test file
(`tests/src/core/MidiClipControllersLoadTest.cpp`), as the brief asks. A new test target is not
available in this lane: the build guard refuses to reconfigure a lane build tree, so
`cmake --build build --target MidiClipCloneStepsTest` has no rule and `cmake -S . -B build` exits 97
(`logs/build-1.log`, `logs/configure-1.log`). The file already builds and runs as ctest target 329.

| Path | Case | Expectation |
| --- | --- | --- |
| normal | `clonedStepsRepeatTheControllerCurve` (`:177`) | 1-bar clip, CC 7 points `0:0 96:100` → `0:0 96:100 192:0 288:100`, 8 notes, `steps` 32 |
| reconfiguration | `clonedStepsFollowTheClipsStepCount` (`:213`) | after `addSteps()` (32 steps) the repeat is at 384, not 192 |
| boundary / failure | `aPointAlreadyInTheSecondHalfStaysPut` (`:199`) | a point at 192 and 200 stays put and is not duplicated; only `48:10` repeats, at 240 |
| every lane kind | `everyLaneKindRepeats` (`:230`) | CC, pitch bend and program each repeat with their own kind and CC number |
| persistence | `theRepeatedCurveSurvivesASaveAndLoad` (`:248`) | the cloned curve is what the element carries and what `restoreState` brings back |
| exhaustion | `anOffsetNoTickCanHoldLeavesTheLanesAlone` (`:271`) | 25 clones (16 → 536,870,912 steps): the 25th second half is past `INT_MAX`, the lanes are left untouched (never written at a wrapped tick) |
| audio thread | not applicable | `cloneSteps()` is a GUI slot (`src/gui/clips/MidiClipView.cpp:332`, `src/gui/editors/PatternEditor.cpp:309`); the lanes are published under the track lock through the same `setControllerPoints` seam the CC command path uses. No render code touched. |
| platform | not applicable | no new API, no Qt beyond `QStringLiteral`/`QLatin1Char`, no absolute paths; plain C++17/20 containers the file already uses |

## Commands and results

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-94.r1/logs/`.

| Step | Command (from the worktree unless stated) | Result |
| --- | --- | --- |
| new target (prerequisite) | `cmake --build build --target MidiClipCloneStepsTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | **EXIT=2** - `make: *** No rule to make target 'MidiClipCloneStepsTest'` |
| reconfigure (prerequisite) | `cmake -S . -B build > logs/configure-1.log 2>&1; echo EXIT=$?` | **EXIT=97** - `bunny-guard: configuring is the parent's job; the lane build tree is already configured.` |
| RED build | `cmake --build build --target MidiClipControllersLoadTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| RED run | from `build/tests`: `ctest -R MidiClipControllersLoadTest --output-on-failure > logs/test-1-red.log 2>&1; echo EXIT=$?` | **EXIT=8** - `Totals: 5 passed, 4 failed`; the new cases fail on the un-cloned lanes |
| GREEN build | `cmake --build build --target MidiClipControllersLoadTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| GREEN run | from `build/tests`: `ctest -R MidiClipControllersLoadTest --output-on-failure > logs/test-2-green.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| product target | `cmake --build build --target zene -j4 > logs/build-4-zene.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| family (before the GUI binaries existed) | from `build/tests`: `ctest -R MidiClip --output-on-failure > logs/test-3-family.log 2>&1; echo EXIT=$?` | **EXIT=8** - `MidiClipLinkedEditTest` and `MidiClipStepMenuTest` were **Not Run** (`Unable to find executable`), not failed |
| build the two GUI tests | `cmake --build build --target MidiClipStepMenuTest MidiClipLinkedEditTest -j4 > logs/build-5-guitests.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| family, final | from `build/tests`: `ctest -R MidiClip --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$?` | **EXIT=0** - 3/3 passed |
| collateral set build | `cmake --build build --target ClipSerialisationTest ControllerConversionTest MidiExportTest LegacyPatternUpgradeTest ClipTransposeTest -j4 > logs/build-8-collateral.log 2>&1; echo EXIT=$?` | **EXIT=0** |
| collateral set run | from `build/tests`: `ctest -R "ClipSerialisationTest\|ControllerConversionTest\|MidiExportTest\|LegacyPatternUpgradeTest\|ClipTransposeTest\|MidiClip" --output-on-failure > logs/test-7-collateral.log 2>&1; echo EXIT=$?` | **EXIT=0** - 8/8 passed |

### Proof that the test catches the bug (step 4b, run against the final test file)

| Step | Command | Result |
| --- | --- | --- |
| save the product diff | `git diff -- src/tracks/MidiClip.cpp > logs/fix.patch` | **EXIT=0**, 68 lines, md5 `7ca1249b42f7f30ddedb60f5daa4debc` |
| revert it | `git apply -R logs/fix.patch` | **EXIT=0** - `git diff --stat` then shows only the test file |
| rebuild | `cmake --build build --target MidiClipControllersLoadTest -j4 > logs/build-10-red-final.log 2>&1; echo BUILD_EXIT=$?` | **BUILD_EXIT=0** |
| RED | from `build/tests`: `ctest -R MidiClipControllersLoadTest --output-on-failure > logs/test-9-red-final.log 2>&1; echo TEST_EXIT=$?` | **TEST_EXIT=8** - `Totals: 5 passed, 5 failed`: `clonedStepsRepeatTheControllerCurve`, `aPointAlreadyInTheSecondHalfStaysPut`, `clonedStepsFollowTheClipsStepCount`, `everyLaneKindRepeats`, `theRepeatedCurveSurvivesASaveAndLoad` |
| re-apply | `git apply logs/fix.patch` | **EXIT=0** |
| rebuild | `cmake --build build --target MidiClipControllersLoadTest zene -j4 > logs/build-11-green-final.log 2>&1; echo BUILD_EXIT=$?` | **BUILD_EXIT=0** (test binary and `zene`) |
| GREEN | from `build/tests`: `ctest -R "MidiClip\|ClipSerialisationTest\|ControllerConversionTest\|MidiExportTest\|LegacyPatternUpgradeTest\|ClipTransposeTest" --output-on-failure > logs/test-10-green-final-family.log 2>&1; echo TEST_EXIT=$?` | **TEST_EXIT=0** - 8/8 passed |

`anOffsetNoTickCanHoldLeavesTheLanesAlone` passes with and without the fix by construction: it is the
bound test for the guard (nothing writes a lane without the fix, and the guard refuses to write one
after it), so it is not one of the five RED cases.

### Gates

| Command | Result |
| --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1; echo EXIT=$?` | **EXIT=0** - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and file-length all **PASS**; `RESULT: PASS` |

Registration: no new file, so no manifest changed. `src/tracks/MidiClip.cpp` is already in
`tests/upstream-modifications.txt` and `tests/all-sources.txt`; the test file is already in
`tests/fork-sources.txt` and `tests/all-sources.txt`. `bash tests/all-sources-reproduce.sh` prints
`REPRODUCES` (`logs/allsrc-reproduce.log`, EXIT=0).

## Collateral, realtime and undo

- **Old projects.** No loader, no serialiser, no format change: a clip with no lane runs the loop over
  zero lanes, and a clip that is never cloned is untouched. Points outside the first half are not
  moved, so nothing is written past the clip's new end.
- **The guard cannot reject a legitimate clone.** The loader caps `steps` at
  `INT_MAX / (2 * ticksPerBar)` (`src/tracks/MidiClip.cpp:544-549`), i.e. 5,592,405 steps here, whose
  second half is tick 67,108,860 - well inside `tick_t`. Only nested doublings past `INT_MAX / 12`
  steps reach the refusal, and there the note-copy loop's own `stepPosition()` is already past `int`
  (the separate unbounded-doubling finding below).
- **Siblings checked.** `addSteps()` deliberately adds empty steps and repeats nothing, so it is
  unchanged; `removeSteps()` drops notes and leaves lanes as data it does not own; the command path
  (`scaleControllers` in `src/core/ControlCommandsClipArrange.cpp`) and this fix both write through
  `MidiClip::setControllerPoints`, which sorts and de-duplicates per tick and resets the lane's
  `lastSent`/`lastTick`, so the render thread sends the new curve from wherever the clip is.
- **Realtime.** Nothing added runs on the audio thread. `cloneSteps()` is reached from the clip
  context menu and the Pattern Editor toolbar; the lane write takes the instrument track's mutex
  exactly as the existing CC command path does, and the render thread only ever `tryLock`s. No new
  allocation, lock, wait, log or signal on a render path.
- **Undo.** `cloneSteps()` had no journal checkpoint before this change and still has none: no
  checkpoint added or removed, no control command added, so the undo surface is unchanged.

## Other findings (not fixed here)

1. `ClipLinks::writeContent()` mirrors notes only (`src/core/ClipLinks.cpp:189-199`), so members of a
   link group can carry different controller curves while their notes agree. That is a link-group
   gap, not this bug.
2. `cloneSteps()` still doubles `m_steps` without a bound (already recorded by cluster new-p15-117
   and cluster review-5d126c685); this fix only makes its own tick arithmetic overflow-safe.
3. Add steps, clone steps and remove steps are available from the Pattern Editor toolbar for every
   instrument track, not only beat clips; unchanged.

## Self-check

1. **Regression test fails without the product change and passes with it.** With
   `git apply -R logs/fix.patch` the suite exits **8** (`Totals: 5 passed, 5 failed`,
   `logs/test-9-red-final.log`); restored it exits **0** (8/8, `logs/test-10-green-final-family.log`).
   The five failing cases are listed in the step 4b table above.
2. **Deterministic.** No timers, sleeps, threads or wall-clock values: the cases inject ticks
   (`0/48/96/192/200/300`), one step count grown by `addSteps()`, and one 25-clone chain that is pure
   integer arithmetic; the only external input is `Engine::init(true)` in `initTestCase`, as in
   `ClipSerialisationTest`.
3. **Fix at the cause, every caller and sibling checked.** Both entries into `cloneSteps()` are
   covered (`src/gui/clips/MidiClipView.cpp:332` menu action and
   `src/gui/editors/PatternEditor.cpp:309` toolbar loop over every instrument track); the writer used
   is the existing `setControllerPoints` seam, whose sort/de-duplicate/`lastSent` reset semantics are
   kept; `addSteps()`/`removeSteps()` were read and left alone for the reasons above; the lane data
   type (`MidiClipControllers`, one point per tick) and the wider `tick_t` range are respected.
4. **No collateral damage.** No serialisation, loader or limit change (see "Collateral" above); the
   new refusal only fires when the offset cannot be stored, which no loaded clip can reach; a clip
   with no lanes and a clip that is never cloned are byte-identical afterwards; `ClipSerialisationTest`,
   `ControllerConversionTest`, `MidiExportTest`, `LegacyPatternUpgradeTest`, `ClipTransposeTest`,
   `MidiClipLinkedEditTest` and `MidiClipStepMenuTest` all pass (exit 0).
5. **Verdict is FIXED**, not ALREADY-FIXED or FALSE-POSITIVE: the pre-fix
   `src/tracks/MidiClip.cpp:627-645` copies notes and nothing else, and the RED run above shows the
   lanes un-repeated on this branch before the change.

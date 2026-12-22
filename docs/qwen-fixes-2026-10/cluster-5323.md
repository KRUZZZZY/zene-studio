ALREADY-FIXED

# Cluster 5323 - Disabling scene follow plans does not free their table entries

Finding: `src/core/SessionSceneFollow.cpp:100` - "Disabling a plan for an existing scene
replaces its plan but leaves `scene` assigned, while free entries are identified by
`scene < 0`. Install plans for the available scene slots, disable them, then install a
plan for a new scene; the table still appears full and the new plan is dropped."

## Verdict evidence

The branch already carries the fix for exactly this defect, committed as
`46c0e38938 fix(follow): a disabled scene plan consumed its entry of the fixed table`
(an ancestor of the review base `050/m0-train-56`, tip `34b5e30a2`, and therefore of this
branch's HEAD):

- `src/core/SessionSceneFollow.cpp:102-111` - a plan with `enabled == false` now gives its
  entry back (`*target = InstalledScenePlan{}`), instead of the old
  `target->scene = scene; target->plan = plan;` that kept the entry addressed to the scene.
- `src/core/SessionSceneFollow.cpp:129-138` - `sceneEntry()` only claims a free entry when
  `installed.scene < 0`; `include/SessionScheduler.h:549` defaults `scene` to `-1`, so the
  reset entry above is claimable again on the next install.
- `src/core/SessionSceneFollow.cpp:101` - disarming a scene that carries no plan still
  returns `true` and consumes no entry, unchanged.
- Regression test already in the tree: `tests/src/core/SessionSceneFollowTest.cpp:212`
  `aDisabledScenePlanGivesItsEntryBack`.

I re-proved this session that the test still catches the bug: with the product hunk reversed
in the working tree the test fails (`EXIT=8`, `droppedCommands` 1 vs 0), and with the branch
code restored it passes (`EXIT=0`).

## Test matrix

| Path | Covered by | Result |
| --- | --- | --- |
| Normal: arm an enabled scene plan, then disarm it | `aDisabledScenePlanGivesItsEntryBack` (loop over `MaxFollowPlans`), `aSceneChainMovesTheWholeRowOnOneLine` | PASS |
| Exhaustion: every entry of the fixed table armed and disarmed in turn, then a new scene armed | `aDisabledScenePlanGivesItsEntryBack` (final block: `droppedCommands()` unchanged, `armedFollowScenes() == 1`) | PASS |
| Failure/no-op: disarm a scene that carries no plan | `installScenePlan` returns `true` without consuming an entry (`src/core/SessionSceneFollow.cpp:101`) - by inspection; no test drives it, and this closure changes no code | by inspection |
| Reconfiguration: re-arm the same scene (replace in place), scene chain firing after a disable | `aSceneChainMovesTheWholeRowOnOneLine`, `theSceneOverridesTheClip`, `stopEndsTheRowAndAnAbandonedRowEndsItsChainUnfired` | PASS |
| Audio-thread constraints: no allocation while scene chains fire and while the table is rewritten | `theAudioPathDoesNotAllocateWithASceneChainFiring` (AllocationProbe, 0 allocations over ~20000 periods) | PASS |
| Audio-thread constraint of the fix itself | `*target = InstalledScenePlan{}` is a plain aggregate assignment of a fixed `std::array` element: no allocation, no lock, no I/O, no logging | by inspection |
| Supported platforms (Qt 5.15 / Qt 6, MSVC) | the changed code is plain C++20 over `std::array` and `std::uint32_t`; no Qt-6-only API, no POSIX path test; build-only requirement | build EXIT=0 (Linux/Qt 6, this box); hosted Qt 5 / MSVC legs not run here |

## Commands run this session (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/5323.r1/logs`)

GREEN baseline on the branch code:

```
cmake --build build -j4 --target zene SessionSceneFollowTest   > logs/01-build-green.log 2>&1   EXIT=0
cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure
                                                               > logs/02-test-green.log  2>&1   EXIT=0
   1/1 Test #732: SessionSceneFollowTest ... Passed  0.69 sec
```

RED - product hunk reversed (the pre-fix code from `46c0e38938^`), test rebuilt and run:

```
git diff 46c0e38938^ 46c0e38938 -- src/core/SessionSceneFollow.cpp > logs/03-defix.patch     EXIT=0
git apply -R logs/03-defix.patch                                                             EXIT=0
cmake --build build -j4 --target zene SessionSceneFollowTest   > logs/04-build-red.log 2>&1   EXIT=0
    (log line: Building CXX object src/CMakeFiles/lmmsobjs.dir/core/SessionSceneFollow.cpp.o)
cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure
                                                               > logs/05-test-red.log   2>&1   EXIT=8
   FAIL!  : SessionSceneFollowTest::aDisabledScenePlanGivesItsEntryBack() Compared values are not the same
      Actual   (scheduler.droppedCommands()): 1
      Expected (droppedBefore)              : 0
      Loc: [../../tests/src/core/SessionSceneFollowTest.cpp(234)]
   Totals: 9 passed, 1 failed, 0 skipped
   0% tests passed, 1 tests failed out of 1
```

GREEN - fix restored, rebuilt, rerun, then the `ctest -R` family:

```
git apply logs/03-defix.patch                                                                EXIT=0
cmake --build build -j4 --target zene SessionSceneFollowTest > logs/06-build-green-again.log  EXIT=0
cd build/tests && ctest -R '^SessionSceneFollowTest$' --output-on-failure
                                                             > logs/07-test-green-again.log   EXIT=0
cmake --build build -j4 --target SessionFollowTest SessionPlaybackTest
                                                             > logs/09-build-family.log       EXIT=0
cd build/tests && ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionPlaybackTest)$'
                             --output-on-failure             > logs/10-test-family.log         EXIT=0
   SessionPlaybackTest Passed 0.77 s | SessionFollowTest Passed 0.07 s | SessionSceneFollowTest Passed 0.62 s
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                             > logs/11-feature-check.log       EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length      RESULT: PASS
```

## Self-check

ASK 1 - "The regression test FAILS with your product change reverted and PASSES with it
(exit codes)." Reversed the non-test hunk (`git apply -R logs/03-defix.patch`, EXIT=0),
rebuilt (`logs/04-build-red.log`, EXIT=0) and ran `ctest -R '^SessionSceneFollowTest$'`
(`logs/05-test-red.log`, EXIT=8; `aDisabledScenePlanGivesItsEntryBack` fails, Actual 1 /
Expected 0). Restored (`git apply logs/03-defix.patch`, EXIT=0), rebuilt
(`logs/06-build-green-again.log`, EXIT=0), reran (`logs/07-test-green-again.log`, EXIT=0).

ASK 2 - "The test is deterministic: no wall-clock timing, sleeps or races." The test drives
`SessionScheduler::processAudio(ctx, frames)` with an explicit `SessionClockContext`
(`positionTicks`, `ticksPerBar`, `framesPerTick`, `transportRunning` built by the local
`clockAt()` helper) - injected timestamps, no `QTest::qWait`, no sleep, no threads. The plan
crosses to the audio half through `requestSceneFollowPlan` and is applied by a single
`processAudio(clockAt(0), 16)` call, so arm/disarm ordering is fixed.

ASK 3 - "The fix is at the cause and complete: every caller and sibling checked." The only
caller of `installScenePlan` is `applySceneCommand` (`src/core/SessionSceneFollow.cpp:172`);
the only caller of `sceneEntry` is `installScenePlan` (`:100`); `resetSceneFollow` (`:199`)
already clears the whole table. The sibling cell path `installFollowPlan`
(`src/core/SessionFollow.cpp:89-125`) already freed its entry on disable; the scene path now
follows the same two rules (replace in place when enabled, give the entry back when
disabled, consume nothing when disarming a scene that carries no plan). Model-thread entry
is single: `session.scene_follow_set` -> `requestSceneFollowPlan`
(`src/core/ControlCommandsSessionSceneFollow.cpp:114`); `session.set_scene` only persists the
chain in the model. Reversibility stays `NotMutating`
(`src/core/ControlReversibilityTableSessionView.cpp:73`), so no command or undo class moved.

ASK 4 - "No collateral damage." No file format, model or control-surface code is touched by
this closure: the report is the only change I make on the branch. The fix itself only clears
a table entry that carried a disabled plan, and `scenePlanFor()` (`:142`) never returned a
plan for such an entry anyway, so lookups, the armed counter (`:117-122`) and save/load
(a `Scene` attribute in `SessionModel`, untouched) behave as before; a disabled plan for a
scene with no entry still consumes nothing and still answers `true`.

ASK 5 - "If your verdict is ALREADY-FIXED: the code or contract that shows it."
`src/core/SessionSceneFollow.cpp:102-111` (the disabled branch that resets the entry),
`src/core/SessionSceneFollow.cpp:136` (free entries are `scene < 0`),
`include/SessionScheduler.h:549` (`int scene = -1`), commit `46c0e38938` in this branch's
history, and the test at `tests/src/core/SessionSceneFollowTest.cpp:212`.

## Other findings

None outside this cluster. The pre-existing Linux/Qt 6 build warns
`hwloc/linux: failed to find sysfs cpu topology directory` in this container; it is
environment noise, not this code.

## Final confirmation (after the report commits)

```
cd <worktree>/build/tests && ctest -R '^(SessionSceneFollowTest|SessionFollowTest|SessionPlaybackTest)$'
                             --output-on-failure             > logs/13-test-final-family.log   EXIT=0
   3/3 tests passed (SessionPlaybackTest 0.77 s, SessionFollowTest 0.07 s, SessionSceneFollowTest 0.62 s)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
        /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5323
                                                             > logs/14-feature-check-final.log EXIT=0
   PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length   RESULT: PASS
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
        /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5323 5323
                                                             > logs/15-submit-check-final.log  EXIT=0
   PASS commits on the branch / working tree clean / report / tests added or changed / gates
   RESULT: PASS - submit
```

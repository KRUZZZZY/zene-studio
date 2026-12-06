ALREADY-FIXED

# Cluster new-p12-12 — a removed take lane's clips keep its index; the index is never handed out again

## The finding and where it points today

> BUG 12: Removing a lane may leave its clips tagged with a reusable index
> where: `src/core/ControlCommandsComp.cpp:202`
> what: The handler removes the lane but does not visibly update clips assigned to it. If `removeLane()`
> only changes the lane model, those clips retain the removed index.
> when: Remove lane 0, then add a lane that reuses index 0; old clips may silently become takes in the new lane.

The line has moved. The handler is `registerCompLaneRemove` (`src/core/ControlCommandsComp.cpp:155-229`):
it takes a Track checkpoint (line 208) and calls `model.removeLane(lane)` (line 209). The historical line 202
is inside this handler.

`TakeLaneModel::removeLane` (`src/core/TakeLane.cpp:329-343`) removes the lane, re-points every composite
segment that named it to the track's base lane (`segmentsAfterRemovingLane`, line 337; the composite stays
gapless, I6), and deliberately leaves the clips' `laneIndex` tags alone.

## Decision: ALREADY-FIXED

The finding has two halves that separate.

**1. Clips keeping the removed tag is the intended contract, not the defect.**
`docs/COMPING.md:32-38` states invariant I7: a removal never renumbers the survivors, a removed index is
never recycled, "Clips retain their lane tag after removal, so reusing that number could make an earlier
pass alias a later pass", and the model persists its next index even when the last lane is removed.
`include/TakeLane.h:172-178` repeats it as the contract of `addLane`: "returns its next never-used index.
Removed indices are not reused". Retention is what makes the never-recycle rule necessary; reassigning the
clips instead would be a different, unreviewed product decision that the docs do not make.

**2. The harm the finding describes — a new lane reusing the index and adopting those clips — is prevented
on this branch.** `TakeLaneModel::addLane` (`src/core/TakeLane.cpp:288-294`) hands out a monotonic
high-water mark (`const int index = m_nextLaneIndex++;`), never the lowest free slot. The mark is persisted
(`src/core/TakeLanePersistence.cpp:113` writes `nextlane`; `:146-176` reads it back and raises it above every
lane index), so the guarantee survives a save/load and every journal checkpoint (a Track checkpoint writes
`<takelanes>` with the same `saveSettings`, `src/core/Track.cpp:766-770`). Every product path that creates a
lane goes through that one allocator: `comp.lane_add` (`src/core/ControlCommandsComp.cpp:136`),
`comp.split_passes` (`src/core/ControlCommandsCompGroup.cpp:303`, preflighted with `canAddLanes` at `:284`)
and loop recording (`src/core/SampleClip.cpp:418` for audio, `src/core/MidiTakeRecorder.cpp:391` for MIDI,
which checks `lane >= 0`). And nothing can tag a clip onto a retired index on purpose: `comp.assign` refuses
a lane the track does not have (`src/core/ControlCommandsComp.cpp:322-328`).

The guard landed in commit `6fb450db1e` (2026-10-15, "Clips keep their lane tag when a lane is removed.
Never recycle an index") and is an ancestor of this branch's HEAD `8e48d6bd35`:
`git merge-base --is-ancestor 6fb450db1e HEAD` → `EXIT=0`. Three existing regressions already hold it, and
they pass in this session (see the log table):

- `tests/src/core/TakeLaneTest.cpp:127` `laneIndexesAreStableAndNeverReused` — add 0/1/2, remove 1, add → 3;
  `removeLane(99) == false`.
- `tests/src/core/TakeLaneTest.cpp:148` `aRemovedTakeLaneIdentityIsNotReusedForALaterPass` — the clip on the
  removed lane keeps tag 1, the next pass gets lane 2, and after `reloadTrack()` the next lane is 3.
- `tests/src/core/TakeLaneTest.cpp:188` `aRetiredLaneIdentitySurvivesRemovingEveryLaneAndReloading` — with
  every lane removed, `hasPersistentState()` is still true and the reloaded model's next lane is 2.

## Commands I ran, with their exit codes

All logs are under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-12.r1/logs/`; in the commands below
`logs/` abbreviates that folder and every command ended with `> logs/<file>.log 2>&1; echo EXIT=$? >> logs/<file>.log`
so the exit code is the last line of the same log. Builds ran from the worktree root and ctest from
`build/tests`; `QT_QPA_PLATFORM=offscreen` is already set.

| # | Command | Exit | Result |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target TakeLaneTest TakeLaneCompTest -j4 > logs/build-1-baseline.log 2>&1; echo EXIT=$? >> logs/build-1-baseline.log` | 0 | both targets built |
| 2 | `ctest -R '^(TakeLaneTest\|TakeLaneCompTest)$' --output-on-failure > logs/test-1-baseline.log 2>&1; echo EXIT=$? >> logs/test-1-baseline.log` | 0 | 2/2 passed, 100% |
| 3 | `cmake --build build --target TakeLaneCompTest -j4 > logs/build-2-scratch.log 2>&1; …` (scratch slot added) | 0 | built |
| 4 | `ctest -V -R '^TakeLaneCompTest$' > logs/test-2-scratch.log 2>&1; …` | 0 | `20 passed, 0 failed`; `scratchARemovedLaneIndexIsNotHandedToTheNextLane()` PASS |
| 5 | `cmake --build build --target TakeLaneCompTest -j4 > logs/build-3-scratch-mutation.log 2>&1; …` (scratch `addLane` = lowest free index) | 0 | `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/TakeLane.cpp.o` |
| 6 | `ctest -V -R '^TakeLaneCompTest$' > logs/test-3-scratch-mutation.log 2>&1; …` | 8 | `FAIL! … Compared values are not the same / Actual (newLane): 1 / Expected (2): 2`; `Totals: 19 passed, 1 failed` |
| 7 | `cmake --build build --target TakeLaneCompTest -j4 > logs/build-4-restored.log 2>&1; …` (product restored) | 0 | rebuilt |
| 8 | `ctest -V -R '^TakeLaneCompTest$' > logs/test-4-restored.log 2>&1; …` | 0 | `Totals: 20 passed, 0 failed` |
| 9 | `cmake --build build --target TakeLaneCompTest TakeLaneCompPlaybackTest TakeLanesPanelTest MidiCompLaneGuiTest LanesUpconvertTest -j4 > logs/build-5-family.log 2>&1; …` (scratch slot removed) | 0 | all five targets built |
| 10 | `ctest -R '^(TakeLaneTest\|TakeLaneCompTest\|TakeLaneCompPlaybackTest\|TakeLanesPanelTest\|MidiCompLaneGuiTest\|LanesUpconvertTest)$' --output-on-failure > logs/test-5-family.log 2>&1; …` | 0 | 6/6 passed, 100% |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-12 > logs/feature-check-1.log 2>&1; …` | 0 | `RESULT: PASS` (8 gates PASS, 0 changed files) |
| 12 | `git status --short` after removing the scratch edits | 0 | no output (clean) |
| 13 | the same gate command after the report was committed (> `logs/feature-check-2.log`) | 0 | `RESULT: PASS`, `1 changed files` (this report) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-12 > logs/submit-check-1.log 2>&1; …` | 0 | `RESULT: PASS - submit`, no FAIL |

Gate table (`logs/feature-check-1.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity
"no new item in your files", file-length "no new item in your files", RESULT: PASS.

## The finding's scenario, driven through the command surface

Because an "already fixed" claim is only worth what its proof is worth, I drove the finding's own sequence at
the command level (a scratch QtTest slot in `tests/src/core/TakeLaneCompTest.cpp`, reverted afterwards — the
final tree has no diff in that file):

1. `comp.lane_add` twice → lanes 0 and 1; `comp.assign` puts the second take (a `SampleClip`) on lane 1;
   `comp.select` paints lane 1 over the clip's span.
2. `comp.lane_remove` lane 1 — the *highest* lane, the case where a "lowest free index" allocator would hand
   the retired number straight back. The clip keeps `laneIndex() == 1` (the intended contract).
3. `comp.lane_add` → the returned `lane` is **2**, and lane 2's `takes` array is empty: the old take did not
   become a take of the new lane.
4. The finding's literal variant: `comp.lane_remove` lane 0, then `comp.lane_add` → lane **3**.

Run 4 (`logs/test-2-scratch.log`, EXIT=0) and run 8 (`logs/test-4-restored.log`, EXIT=0) show the scenario
passing on the shipped code. To show the check is not vacuous I temporarily replaced the body of
`TakeLaneModel::addLane` with the allocator the finding assumes — the lowest index the track does not use —
rebuilt (`logs/build-3-scratch-mutation.log`, EXIT=0) and reran. The same check failed at its first lane-index
assertion (`logs/test-3-scratch-mutation.log`, EXIT=8):

```
FAIL!  : TakeLaneCompTest::scratchARemovedLaneIndexIsNotHandedToTheNextLane() Compared values are not the same
   Actual   (newLane): 1
   Expected (2)      : 2
   Loc: [../../tests/src/core/TakeLaneCompTest.cpp(840)]
Totals: 19 passed, 1 failed, 0 skipped, 0 blacklisted, 746ms
```

With `src/core/TakeLane.cpp` restored (`git diff` empty for every product file) the same run passed again
(`logs/test-4-restored.log`, `20 passed, 0 failed`, EXIT=0). So the monotonic allocator is load-bearing for
exactly the defect the finding describes, and the shipped tree has it.

## Test matrix

| Path | What covers it | Result this session |
| --- | --- | --- |
| normal | add 0/1, remove 1, add → 3 (`TakeLaneTest.cpp:127-144`); remove the highest lane through `comp.lane_remove`, add → 2 (`test-2`/`test-4` scratch slot) | PASS |
| failure / refusal | `comp.lane_remove` on a lane the track lacks → `ControlErrorKind::NotFound` (`TakeLaneCompTest.cpp:622-624`); `removeLane(99) == false` (`TakeLaneTest.cpp:143`); `comp.assign` refuses a lane the track lacks (`ControlCommandsComp.cpp:322-328`) | PASS (family, `test-5`) |
| exhaustion | the high-water mark loaded near `INT_MAX` (`tests/src/core/RecordToolsTestParts1.h:221,237`), `addLane()` → -1 once exhausted (`tests/src/core/RecordToolsTest.cpp:162`), `split_passes` preflights with `canAddLanes` before cutting (`ControlCommandsCompGroup.cpp:284`) | PASS (family, `test-5`) |
| reconfiguration (save/load, undo) | `nextlane` round-trips (`TakeLanePersistence.cpp:113,146-176`); `aRemovedTakeLaneIdentityIsNotReusedForALaterPass` reloads at `TakeLaneTest.cpp:181`; `aRetiredLaneIdentitySurvivesRemovingEveryLaneAndReloading` at `:201-204`; the project-level `<z:lanes>` form is `LanesUpconvertTest` (in `test-5`) | PASS |
| audio thread | no product change; `addLane`/`removeLane` run on the control thread under `changeLockForEdit` (`TakeLane.cpp:290,331`) and the render path only reads published atomics (`publishTakeGroup`, `synchronizeTakePlayback`) — nothing was added | n/a |
| supported platforms | no product change, so no new build requirement; the family built and ran on Linux/RelWithDebInfo here | n/a |

## Registration and gates

No product file changed: before the report was added `feature_check.py` reported `0 changed files`; with the
report committed it counts `1 changed files` (this document) and still `RESULT: PASS` (EXIT=0, both runs in
the log table). No new test file was added, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt`
are untouched, and no header/definition pair was edited.

## Other findings (not fixed here)

- `comp.lane_add`'s wire description still says "The index is the lowest one the track does not use"
  (`src/core/ControlCommandsComp.cpp:109-113`), and a comment repeats it (`:223`). That describes the
  pre-`6fb450db1e` allocator; the implementation is the high-water mark. It is a documentation drift, not
  behaviour, and the description text is part of the frozen
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`, which a bug-fix job must not move. Worth a
  separate surface job that regenerates the snapshot.
- Nothing else in the removal path looked wrong: the take-group's `activeLane` may keep naming a removed
  lane, but that is consistent with the retained clip tags — the take is still in the track and can still be
  chosen (`comp.take_select`), and the composite can no longer name the lane (`removeLane` re-points it,
  `loadSettings` drops a segment whose lane is absent, `TakeLanePersistence.cpp:187-192`).

## Self-check

1. **Regression test fails with the product change reverted, passes with it.** There is no product change in
   this job, so the literal reversal is not applicable. Instead I proved the check is sensitive to the
   finding's mechanism: with `TakeLaneModel::addLane` temporarily replaced by the "lowest free index"
   allocator, the scratch check failed (`logs/test-3-scratch-mutation.log`, `Actual (newLane): 1`,
   `Expected (2)`, `Totals: 19 passed, 1 failed`, ctest EXIT=8); with the shipped code it passed
   (`logs/test-2-scratch.log` and `logs/test-4-restored.log`, `20 passed, 0 failed`, EXIT=0). Both scratch
   edits were removed; `git status --short` is empty.
2. **The test is deterministic.** The scratch check drives `comp.lane_add` / `comp.assign` / `comp.select` /
   `comp.lane_remove` through `revtest::run` and asserts the returned lane indices and the per-lane `takes`
   arrays. No wall-clock timing, sleep, thread or injected timestamp is involved; the fixture is the shared
   2-second tone WAV from `TakeLaneTestSupport.h`.
3. **The fix is at the cause and complete; every caller and sibling checked.** No fix was needed. The cause
   level guarantee is one allocator: `TakeLaneModel::addLane` (`TakeLane.cpp:288-294`), used by all three lane
   creators — `comp.lane_add` (`ControlCommandsComp.cpp:136`), `comp.split_passes`
   (`ControlCommandsCompGroup.cpp:303`), recording (`SampleClip.cpp:418`, `MidiTakeRecorder.cpp:391`) — and
   `removeLane` is called from exactly one product site (`ControlCommandsComp.cpp:209`). The high-water mark
   is persisted in both serialisation contexts (`TakeLanePersistence.cpp:113,146-176`), and `comp.assign`
   cannot write a retired lane (`ControlCommandsComp.cpp:322-328`).
4. **No collateral damage.** No product file is modified in this branch's diff for this job, so old projects
   and saved data load and render exactly as before; the gate's only changed file is this report. The take-lane
   family (including the project-level `<z:lanes>` upconvert, the take-lanes panel and the MIDI comp lane GUI
   test) passes 6/6 (`logs/test-5-family.log`, EXIT=0).
5. **Evidence for ALREADY-FIXED (code/contract).** `src/core/TakeLane.cpp:288-294` (monotonic
   `m_nextLaneIndex++`), `src/core/TakeLanePersistence.cpp:113,146-176` (`nextlane` written and read back),
   `include/TakeLane.h:172-178` and `docs/COMPING.md:32-38` (the intended contract), the guard commit
   `6fb450db1e` (ancestor of HEAD, `git merge-base --is-ancestor` EXIT=0), and the three existing regressions
   at `tests/src/core/TakeLaneTest.cpp:127,148,188`.

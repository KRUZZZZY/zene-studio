ALREADY-FIXED

# cluster new-p16-3 - the first take group cannot be selected

## Verdict

`ALREADY-FIXED` on this branch. The finding's historical line
`src/core/ControlCommandsCompGroup.cpp:339` (`groupId <= 0`) is no longer in the
tree: the current gate is at `src/core/ControlCommandsCompGroup.cpp:345` and reads

```cpp
if (!ref.clip->hasTakeGroup() || groupId < 0 || !model.canSelectTake(groupId, lane, ref.track->getClips()))
```

so only the no-group sentinel is rejected. `Clip` keeps that sentinel out of the
public value: `include/Clip.h:201` returns 0 for an ordinary clip,
`include/Clip.h:202` is `bool hasTakeGroup() const noexcept { return m_takeGroupId >= 0; }`,
and `include/Clip.h:427` defaults `m_takeGroupId` to -1 with the comment
"Loop-pass group key; -1 means ordinary, and 0 is a valid group id."

The change is present, deliberate and already committed: `git show 3ad4801347`
("fix(new-p15-221,new-p14-439): support take group ID zero") changes exactly this
line from `groupId <= 0 ||` to `!ref.clip->hasTakeGroup() || groupId < 0 ||`. That
commit is an ancestor of this branch's HEAD, checked with
`git merge-base --is-ancestor 3ad4801347 HEAD; echo ANCESTOR_EXIT=$?` ->
`ANCESTOR_EXIT=0`.

No product code is changed by this job. The only changes are the regression test
below, its ledger entry, and this report.

## What the test proves on this tree

`tests/src/core/TakeLaneCompTest.cpp:566` adds
`zeroIdTakeGroupIsSelectableByTheCommand`:

- fixture: three real take clips on real WAVs; clips 0 and 1 get
  `setTakeGroupId(0)` and lanes 0/1, `recordTake(0, 0, ...)` and
  `recordTake(0, 1, ...)` make lane 1 the newest active pass;
- normal path: `comp.take_select` on a group-0 clip, lane 0, succeeds, reports
  `active_lane` 0, and the model shows the user's choice (`userChoseTake(0)`);
- failure paths: a lane the group does not hold (lane 5) is `NotFound`, and an
  ordinary clip (`!hasTakeGroup()`) is still `NotFound` - the sentinel is not
  widened into "every clip";
- reconfiguration/undo: `control.undo` is ONE step and puts the group back on its
  newest pass with no user choice;
- exhaustion: lane 5 on a group that has lanes 0 and 1 - there is no larger lane
  to exhaust; the model's lane list is the bound the command checks;
- audio thread: untouched (no product change); the test drives control handlers
  on the calling thread and reads model state, it never renders;
- platform: Qt-5/6-neutral API only (`QVector`, `QStringLiteral`, `QTemporaryDir`),
  no POSIX-only path, no Qt-6-only call.

Before the assertion was final it also exercised the point that a Track checkpoint
restores the clips themselves; using a clip pointer after `control.undo` made the
ordinary-clip assertion read a restored, grouped clip. The test now asks both
refusals before the undo, and the first run's failure is in the log
(`logs/test-1.log`, EXIT=8, `errorKind` 0 vs `NotFound` 1 at the then-current
line 601). That was a defect in my test, not in the product, and it is fixed in
the committed test.

## The RED/GREEN proof

Because the fix is already in the product, step 4b is performed against the
historical defect: the current line was replaced with the finding's
`groupId <= 0` form, a patch of that one-line product change was written to
`logs/reintroduce-bug.patch`, and the test was rebuilt and run. It FAILED with the
finding's exact symptom:

```
FAIL!  : TakeLaneCompTest::zeroIdTakeGroupIsSelectableByTheCommand() 'selected.ok' returned FALSE. (clip-62 is not in a recorded take group containing lane 0)
   Loc: [../../tests/src/core/TakeLaneCompTest.cpp(598)]
...
0% tests passed, 1 tests failed out of 1
EXIT=8
```

Then `git apply -R logs/reintroduce-bug.patch` (EXIT=0) restored the committed
line (`sed -n '345p'` shows `groupId < 0` again), the target was rebuilt and the
test PASSED: `100% tests passed out of 1`, EXIT=0.

## Siblings checked

The prior fix touched every sibling take-group gate; each is still consistent at
HEAD (read from `git show 3ad4801347` and the current files):

| site | current gate |
| --- | --- |
| `src/core/ControlCommandsCompGroup.cpp:345` | `!hasTakeGroup() \|\| groupId < 0` |
| `src/core/TakeLane.cpp` `TakeLaneModel::recordTake` | `groupId < 0` |
| `src/core/TakeLane.cpp` `loadTakeGroup` | `groupId < 0` restores a saved group 0 |
| `src/core/TakeLane.cpp` `canSelectTake`/`publishTakeGroup`/`containsTake` | `belongsToTakeGroup(groupId)` |
| `src/core/SamplePlayHandle.cpp` gate | `m_takeGroupId < 0` (render gate, allocation-free) |
| `include/Clip.h:202` | `hasTakeGroup()` is `m_takeGroupId >= 0` |
| `src/core/Clip.cpp` save/load | saves `takegroup` when `m_takeGroupId >= 0`, restores 0 as membership |
| `src/core/Track.cpp` `removeClip` | `hasTakeGroup()` |
| `src/core/ControlCompSupport.cpp` | `belongsToTakeGroup(selection.groupId)` |
| `src/core/ControlCommandsRange.cpp` paste | `clearTakeGroupId()` (an ordinary pasted clip) |

`comp.play_all_takes` is track-wide and group-agnostic; `comp.split_passes` and
`comp.select_group` go through the same model helpers and never read a group id
as "truthy". No control command was added and no command file changed.

## Test matrix

| path | case | evidence |
| --- | --- | --- |
| normal | group 0, lane 0 selected through `comp.take_select` | test assertion + `logs/test-4-green.log` |
| failure: absent lane | group 0, lane 5 -> `NotFound` | same test |
| failure: no group | ordinary clip -> `NotFound` | same test |
| reconfiguration | `control.undo` returns the group to its newest pass, choice cleared | same test, `REV_UNDO_OR_FAIL()` |
| undo shape | one command, one Track checkpoint, one undo | same test |
| audio thread | no product change; no render code touched | `git status`, gate table |
| platforms | Qt-5/6-neutral test API, no POSIX-only path | gate `no-upstream-regression`, `check-namespace` |

## Commands and EXIT codes (all run in this session)

Builds from `.../kads-new-p16-3/build`, tests from `.../build/tests`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-3.r1/logs/`.

| # | command | exit |
| --- | --- | --- |
| 1 | `cmake --build . --target TakeLaneCompTest -j4` -> `build-1.log` | 0 |
| 2 | `ctest -R TakeLaneCompTest --output-on-failure` -> `test-1.log` (first test draft) | 8 |
| 3 | `cmake --build . --target TakeLaneCompTest -j4` -> `build-2.log` | 0 |
| 4 | `ctest -R TakeLaneCompTest --output-on-failure` -> `test-2.log` | 0 |
| 5 | one-off edit of the single line to the finding's `groupId <= 0` form (Python heredoc, no other change), then `git diff -- src/core/ControlCommandsCompGroup.cpp > logs/reintroduce-bug.patch` | 0 |
| 6 | `cmake --build . --target TakeLaneCompTest -j4` (bug reintroduced) -> `build-3-red.log` | 0 |
| 7 | `ctest -R TakeLaneCompTest --output-on-failure` (RED) -> `test-3-red.log` | 8 |
| 8 | `git apply -R logs/reintroduce-bug.patch` | 0 |
| 9 | `cmake --build . --target TakeLaneCompTest -j4` -> `build-4-green.log` | 0 |
| 10 | `ctest -R TakeLaneCompTest --output-on-failure` (GREEN) -> `test-4-green.log` | 0 |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `gates-1.log` | 0 |
| 12 | `cmake --build . --target TakeLaneTest TakeLaneCompPlaybackTest -j4` -> `build-5-family.log` | 0 |
| 13 | `ctest -R "TakeLane" --output-on-failure` -> `test-5-family.log` | 8 (TakeLanesPanelTest not built, `Not Run`) |
| 14 | `cmake --build . --target TakeLanesPanelTest -j4` -> `build-6-panel.log` | 0 |
| 15 | `ctest -R "TakeLane" --output-on-failure` -> `test-6-family.log` (4/4 passed) | 0 |

Gate table (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item in my files), file-length PASS
(no new item in my files), RESULT: PASS, EXIT=0.

## Files changed

- `tests/src/core/TakeLaneCompTest.cpp` - the regression test.
- `tests/upstream-modifications.txt` - one ledger line for that test change
  (this file is in the ledger, not in `tests/fork-sources.txt`).
- `docs/qwen-fixes-2026-10/cluster-new-p16-3.md` - this report.

## Self-check

- **Regression test fails with the product change reverted, passes with it.**
  The product change is the historical fix already on the branch, so I re-made
  the defect: `reintroduce-bug.patch` applied -> `ctest` EXIT=8 with
  `(clip-62 is not in a recorded take group containing lane 0)` at
  `TakeLaneCompTest.cpp(598)` (step 7); reversed (`git apply -R`, EXIT=0), rebuilt
  (EXIT=0) -> `ctest` EXIT=0 (step 10). Both logs named above.
- **The test is deterministic.** No `qWait`, no `QElapsedTimer`, no sleeps, no
  wall clock. It builds three real WAVs in a `QTemporaryDir` (existing
  `taketest::makeTakeTrack`), sets lanes and group ids explicitly, records lanes
  0 and 1, and reads `TakeLaneModel` state directly; ids are the clips' own
  (`Clip::id()`), so the command resolves by construction.
- **The fix is at the cause and complete.** No product edit was needed; the cause
  line is `ControlCommandsCompGroup.cpp:345`, the sentinel contract is
  `include/Clip.h:201-202`, and every sibling gate is listed in the table above.
  The introduced `reintroduce-bug.patch` is not part of the change; the file is
  restored (the diff of the worktree contains no `src/` change).
- **No collateral damage.** Only a test file and the ledger change; old projects
  and saved data are untouched (no serialization change). The `TakeLane` ctest
  family (comp, lanes, panel, playback) is 4/4 green (step 15), and the
  no-upstream-regression gate passes.
- **ALREADY-FIXED code reference.** `src/core/ControlCommandsCompGroup.cpp:345`
  (`groupId < 0`, guarded by `hasTakeGroup()`), `include/Clip.h:202`
  (`hasTakeGroup()` is `m_takeGroupId >= 0`), `include/Clip.h:427` (default -1,
  "0 is a valid group id"), and the fixing commit
  `3ad4801347da74674885ee1115684078f3b83978`, an ancestor of HEAD
  (`ANCESTOR_EXIT=0`).
- **Sibling commands.** No command file is in this change, so the
  `submit_check.py` sibling-command ask does not apply; the command family audit
  is the table above, and `comp.take_select` stays the only take-group selector.

## Other findings

- The first `-R "TakeLane"` family run reported `TakeLanesPanelTest` as `Not Run`
  because that binary had not been built in this tree. Building it turned the run
  green (steps 14-15); nothing in the product was wrong.
- Not fixed here, out of scope: `ctest -R "TakeLane"` matching a GUI test whose
  executable is missing is a fixture/build-coverage question for the train, not a
  defect of the take-group code.

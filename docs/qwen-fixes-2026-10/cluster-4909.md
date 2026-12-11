FIXED

# Cluster 4909: undoing `vca.remove` lost nesting and link settings

## Verdict: REAL

- `GroupSnapshot` (`src/core/ControlCommandsVca.cpp:73`) held id, name, fader, mute, solo, phase lock, members and edit tracks only.
  `VcaGroup` also carries `parentId()`, `linksGain/Mute/Solo()` and `isSuspended()` (`include/VcaGroup.h:149-161`), which the nesting
  commands write (`src/core/ControlCommandsVcaNest.cpp:65-75`). `restoreGroup` never reapplied them, so a restored group had no parent,
  all links on and was not suspended.
- Sibling in the same restore: `restoreGroup` called `addMember(member)` without `alongsideOthers`. A channel shared with another group
  (`vca.assign also:true`, `include/VcaGroup.h:114-115`, refused at `src/core/VcaGroup.cpp:112`) was silently dropped on undo. The fix
  restores it with `addMember(member, true)`; a recorded membership was already valid, so this widens nothing.

## Fix (`src/core/ControlCommandsVca.cpp`)

`GroupSnapshot` gains parent, three links and suspended; `snapshotGroup` captures them; `restoreGroup` applies them before the members and
models, and calls `mixer->refreshGroups()` at the end (a value equal to the default emits no model change). The undo/redo lambdas,
the command set and the result shape are unchanged, so no control command was added. No audio-thread code was touched.

## Regression tests (`tests/src/core/ControlVcaNestTest.cpp`)

- `undoingRemoveRestoresNestingAndLinks`: parent, gain/mute links off, solo on, suspended; remove, undo, compare.
- `undoingRemoveRestoresASharedMember`: a channel in two groups; remove one, undo, the member is back.
- `initTestCase` now gives the mix four channels, as ControlVcaCommandsTest does.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4909.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene ControlVcaNestTest -j4 > build-2.log` | 0 |
| RED test (test-2.log) | `cd build/tests && ctest -R ControlVcaNest --output-on-failure` | 8 (both new slots FAIL: parentId -1 vs 0; members 0 vs 1) |
| GREEN family | `ctest -R Vca` (9 tests: VcaGroupTest, VcaRefreshAtomicityTest, ControlVcaCommandsTest, ControlVcaEditGroupsTest, ControlVcaNestTest, ControlVcaLockedEditsTest, VcaStripLifetimeTest, VcaStripViewTest, ControlVcaCommands) | 0 (test-4.log) |
| 4b revert | `git diff -- src/core/ControlCommandsVca.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b rebuild + test, fix absent | `cmake --build build --target zene ControlVcaNestTest -j4` (build-5.log) then `ctest -R ControlVcaNest` (test-5.log) | build 0, test **8 (FAIL)** |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b rebuild + test, fix present | build-6.log / test-6.log | build 0, test **0 (PASS)** |
| Gates | `python3 .../feature_check.py <worktree>` (gates-1.log) | 0, RESULT: PASS |

## Self-check

- The test is deterministic: no timers, sleeps or threads; it drives commands and reads group state.
- Undo stays one step: `vca.remove` still records one `addUndoStep`.
- Old projects/saved data: load path (`Mixer.cpp:3153-3156`) untouched.
- Unverified: TSan does not run on this box; the change is control-thread only, `refreshGroups()` is the same call the undo of vca.set_links makes.

- Fails without the fix, passes with it: test-5.log EXIT 8 (fix reverted), test-6.log EXIT 0 (fix reapplied), see the table.
- Seam: none needed; the test uses direct command calls and reads group state, no clocks or threads.
- Complete: callers of `snapshotGroup`/`restoreGroup` are only `removeGroup` (`ControlCommandsVca.cpp` undo/redo lambdas); `vca.create` undo makes a default group so needs no extra fields.
- Sibling commands: `vca.set_links` and `vca.set_parent` already restore through `apply()` (`ControlCommandsVcaNest.cpp:65`); `vca.assign` (also:true) is what produced the shared members `restoreGroup` now restores; `vca.create`, `vca.rename`, `vca.set_gain`, `vca.set_mute`, `vca.list`, `vca.get_state`, `vca.color_members` and the `vca.edit_*` commands do not use `GroupSnapshot` and are unchanged. All 9 `Vca` ctests pass (test-4.log).

## Other findings

- `restoreGroup` does not touch other groups whose `parentId` pointed at the removed group; they keep the id, which re-links on undo (so the fix covers it) but dangle while the group is gone. Not changed here.

Delegation: Haiku ran the RED build and ctest (build-1/test-1.log); I ran the later builds, 4b proof and gates myself.

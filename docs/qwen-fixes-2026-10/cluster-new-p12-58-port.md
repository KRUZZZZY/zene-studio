FIXED

# new-p12-58-port: Undoing a VCA solo change can leave stale mute restoration state

Decision: REAL, in the sibling `vca.remove` / undo-restore path. The literal
`vca.set_solo` journal path named by the finding is already fixed on this branch
(commit `7a3747f0f5`), but removing an actively soloed group still left its
solo mutes active and its owner pointer dangling, and undoing that removal
captured those stale solo mutes as the new pre-solo cache. The fix is ported
from `8207ee8b28` and adapted to this branch's newer `GroupSnapshot` fields
(parent, gain/mute/solo links, suspended).

## Evidence

Already-fixed part (the literal `vca.set_solo` A-then-B path):

- `src/core/ControlCommandsVcaMix.cpp:124-146` captures and restores the
  transient pre-solo cache by stable channel id; `:346-369` (`setSolo`)
  snapshots the before/after cache into the same undo step; `:210-229`
  (`restoreSoloChannels`) restores `mute_before_solo` on transaction replay.
- The new A/B slot `undoingSecondGroupSoloRestoresFirstGroupPreSoloCache`
  (`tests/src/core/ControlVcaCommandsTest.cpp:536`) PASSED even with the
  product patch reversed (`test-red.log`).

Remaining defect and fix:

- `Mixer::deleteVcaGroup` (`src/core/Mixer.cpp:1377`) now clears the solo flag
  of the group that owns the active solo before detaching/deleting it. Its
  direct `VcaGroup` hook runs `Mixer::applyGroupSolo(false)`, which restores
  every channel's pre-solo mute and clears `m_soloingGroup`; previously the
  solo mutes stayed live and `m_soloingGroup` dangled at the freed group.
  `Mixer::clearVcaGroups` (`src/core/Mixer.cpp:1390-1397`) now nulls
  `m_soloingGroup` before deleting the groups, so that path cannot leave a
  dangling owner either.
- `GroupSnapshot` (`src/core/ControlCommandsVca.cpp:76-104`) now captures every
  channel's mute model and `m_muteBeforeSolo` by stable channel id at removal
  time; `snapshotGroup` (`:116-142`) fills them and `restoreGroup` (`:162-228`)
  restores them explicitly after writing the group's own solo flag, mirroring
  `restoreSoloChannels` in `ControlCommandsVcaMix.cpp`. The helper
  `channelByStableId` (`:143-151`) resolves ids against the live mix.
- `src/core/ControlReversibilityTableVca.cpp:103` (`vca.remove` mechanism text)
  now documents the captured mutes/cache restore and delete-time solo
  deactivation. The `vca.set_solo` row already documents the cache inclusion.
- Regression slot `removingSoloedGroupRestoresPreSoloMutes`
  (`tests/src/core/ControlVcaCommandsTest.cpp:624`) failed before the fix with
  `Compared lists differ at index 1` at `:656` (actual mute 1, expected 0), and
  passed with it.

Callers/siblings checked:

- `Mixer::deleteVcaGroup` callers are `vca.create` undo, `vca.remove` forward,
  `vca.remove` redo (`src/core/ControlCommandsVca.cpp:206,257,281`), plus tests.
  The deactivation guard only fires when `m_soloingGroup == group`; a freshly
  created group is never the active solo owner (LIFO undo clears a later solo
  first), so `vca.create` undo is unchanged.
- `Mixer::clearVcaGroups` is called by the mixer clear/load path and tests
  (`src/core/Mixer.cpp:2728`); those paths reset/replace channels themselves,
  so nulling the owner is sufficient there.
- `restoreGroup`'s only caller is the `vca.remove` undo action
  (`src/core/ControlCommandsVca.cpp:318`).
- Sibling commands in the changed command files: `vca.assign` and
  `vca.unassign` change membership only; `vca.set_gain` and `vca.set_mute`
  write only the group's own models (mute is a published gain); `vca.set_parent`,
  `vca.set_links`, `vca.color_members` change flags/links/membership without
  applying a solo, and the delete-time deactivation runs before the link check;
  `vca.set_phase_lock`, `vca.track_add`, `vca.track_remove`, `vca.edit_fade`,
  `vca.edit_move`, `vca.edit_slip`, `vca.edit_split`, `vca.edit_trim` do not
  touch group existence, solo or channel mutes; `vca.rename` writes the name;
  `vca.list`/`vca.get_state` are reads; `vca.set_solo` is the already-fixed
  path above. No new control commands were added and command snapshots are
  unchanged (`ControlCommandsSnapshot` passed).

## Test matrix

- Normal path: solo group A, solo group B, undo/redo B, unsolo A (mutes and
  pre-solo cache checked at each stage); non-soloed `vca.remove` round trip
  (`removeIsExactlyReversible`).
- Failure path: remove of the actively soloed group, undo, redo, undo, unsolo
  (the new removal slot); without the product fix the remove step leaves
  solo mutes and fails.
- Exhaustion / id-collision paths: existing `undoingRemoveAfterInterveningCreateRestoresTheGroup`
  and `undoingRemoveWhenItsIdIsTakenRestoresUnderAFreshId` still pass; the
  restore-failure path reports action failure through the existing channel.
- Reconfiguration paths: existing `vca` family slots including
  `replayingSoloInverseRestoresPreviousExclusiveSolo`,
  `soloUndoRestoresPreSoloMuteCache`, `ControlVcaNestTest` (parent/links/
  suspended restore), `ControlVcaEditGroupsTest`, `ControlVcaLockedEditsTest`,
  `VcaGroupTest` save/reload and `VcaRefreshAtomicityTest` all pass.
- Audio-thread constraints: only control/undo-path code changed
  (`ControlCommandsVca.cpp`, `ControlReversibilityTableVca.cpp`,
  `Mixer::deleteVcaGroup`, `Mixer::clearVcaGroups`). No per-period/render
  function was changed; no new lock, logging, wait, or audio-thread allocation
  was added. `soloModel()->setValue(false)` runs the existing direct solo hook
  on the control thread. No header was changed.
- Platform/build requirements: only standard C++20, `std::vector`, `std::pair`,
  Qt `QString`/`QJson` APIs already used in the file; no Qt-6-only or
  platform-specific API. Verified on the configured Linux/Qt6 build
  (`Qt 6.12.0`).

## Commands and EXIT codes

All logs are new numbered files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-58-port.r2/logs`.
Builds ran at the worktree root; ctest ran from `build/tests`.

| Step | Command | EXIT |
|---|---|---|
| RED test build | `cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| RED run (test added, no product fix) | `ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | 8 (`removingSoloedGroupRestoresPreSoloMutes` FAIL at `ControlVcaCommandsTest.cpp:656`; A/B slot PASS) |
| GREEN build | `cmake --build build --target zene ControlVcaCommandsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` | 0 |
| VCA family build | `cmake --build build --target zene ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaNestTest ControlVcaLockedEditsTest VcaGroupTest VcaRefreshAtomicityTest VcaStripViewTest VcaStripLifetimeTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` | 0 |
| VCA family run | `ctest -R 'Vca\|ControlVca' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` | 0 (9/9 passed) |
| Mixer/snapshot support build | `cmake --build build --target MixerToolsTest ControlCommandsSnapshot ReversibilityContractTest ReversibilityUndoTest ControlArmReversibilityTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` | 2 (`No rule to make target 'ControlCommandsSnapshot'`; MixerToolsTest built; snapshot is a python test, not a target) |
| Mixer/snapshot run | `ctest -R '^(MixerToolsTest\|ControlCommandsSnapshot)$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | 0 |
| RED proof patch | `git diff -- src/core/Mixer.cpp src/core/ControlCommandsVca.cpp src/core/ControlReversibilityTableVca.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 |
| RED proof build | `cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-red.log 2>&1; echo EXIT=$?` | 0 |
| RED proof run | `ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-red.log 2>&1; echo EXIT=$?` | 8 (remove slot FAIL; A/B slot PASS) |
| GREEN proof reapply | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 |
| GREEN proof build | `cmake --build build --target zene ControlVcaCommandsTest -j4 > .../logs/build-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN proof run | `ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-green.log 2>&1; echo EXIT=$?` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-58-port > .../logs/feature-check.log 2>&1; echo EXIT=$?` | 0, all 8 gates PASS (`feature-check.log`) |

## Self-check

1. The regression test FAILS with the product change reverted and PASSES with
   it: `git apply -R` of `logs/fix.patch` (EXIT 0), rebuild (EXIT 0),
   `ctest -R ControlVcaCommandsTest` gave EXIT 8 with
   `removingSoloedGroupRestoresPreSoloMutes` failing at
   `ControlVcaCommandsTest.cpp:656` ("Compared lists differ at index 1", actual
   1, expected 0, `test-red.log`). Reapplying the patch (EXIT 0), rebuilding
   `zene` + the test (EXIT 0) and rerunning gave EXIT 0 (`test-green.log`).
2. The test is deterministic: no wall-clock timing, sleeps, timers or threads.
   Mutes are set explicitly by channel index, channel/group ids are stable
   `ch-<n>`/`vca-<n>` values, and undo/redo are driven synchronously through
   `control.undo`/`control.redo`; the only seam is the existing
   `REV_UNDO_OR_FAIL()` macro. Neither `vca.set_solo` nor `vca.remove` declares
   undo coalescing, so step boundaries are deterministic.
3. The fix is at the cause and complete: `deleteVcaGroup` ends an owned solo
   before deleting (restoring pre-solo mutes and clearing the owner),
   `clearVcaGroups` clears the owner to avoid a dangling pointer, and the
   `vca.remove` snapshot/restore explicitly restores channel mutes and the
   transient cache captured at removal. Callers and all 20 sibling `vca.*`
   commands in the changed files were checked above and are consistent;
   `vca.set_solo` already restores its cache through the fixed journal path.
4. No collateral damage: no saved-data, project-format, schema or limit
   changes; the new snapshot fields are runtime undo state only, and old
   projects load through the unchanged `Mixer::loadSettings` path. The new
   `deleteVcaGroup` guard fires only for the group that owns the active solo;
   deleting a non-soloed group takes the previous path, covered by
   `removeIsExactlyReversible`. `ControlCommandsSnapshot`, `MixerToolsTest`,
   the complete `Vca|ControlVca` family (9/9), and all 8 feature gates pass.
5. Verdict basis: the literal `vca.set_solo` sub-path is already fixed by
   commit `7a3747f0f5`, proving the A/B slot passes with the patch reversed;
   the overall verdict is FIXED because the remove/undo sibling was still
   broken on this branch, proven RED above.

## Other findings

- None observed in the tested area. (The `ControlCommandsSnapshot` target-name
  attempt above failed only because that test is a Python driver, not a CMake
  target; running it via ctest passed.)

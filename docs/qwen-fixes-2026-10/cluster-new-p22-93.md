FIXED

# Cluster new-p22-93 — removeDevicesRecorded removed devices when the journal refused the undo step

## Verdict: REAL

`src/core/ControlDeviceMoves.cpp` (`removeDevicesRecorded`, was line 146) ignored the bool that
`addStructuralUndoStep` returns (`src/core/ControlReversibility.cpp:170-177`: false when there is no journal, no undo
closure, or `!journal->isJournalling()`). It then did `chain->removeEffect(*it); (*it)->deleteLater();` anyway, so a
device was deleted with no inverse on the undo stack.

Correction to the finding: the byte budget cannot cause the refusal. `ProjectJournal::addJournalStructure`
(`src/core/ProjectJournalStructural.cpp:62-85`) never refuses for size; it clamps the payload and evicts the oldest steps
(`trimUndoStack`). The only refusal is a journal that is absent or not journalling. The bug is still real in that case.

Sibling already fixed the same way: `journalChainRemoval` returns the writer's answer (new-p14-81,
`ControlDeviceMoves.cpp` end of file).

## Fix

- `removeDevicesRecorded` (both overloads, `include/ControlDeviceMoves.h`, `src/core/ControlDeviceMoves.cpp`) now returns
  `int`, the number of devices removed. If `addStructuralUndoStep` returns false it stops before removing that device.
- Every caller uses the count instead of assuming success:
  - `chain.copy` with `replace` (`ControlCommandsDeviceCopy.cpp`): if not all old devices were removed, it does not copy
    over them and reports `stopped`.
  - `rack.wrap` (`ControlCommandsRackWrap.cpp`): if the devices could not be removed, the chain it just added is removed,
    the selection is restored and the command is refused (otherwise it would put copies beside the originals).
  - `removeConsoles` (`ControlCommandsDeviceTools.cpp`) and `mixer clean` (`ControlCommandsMixerTools.cpp`): report the
    real removed count.
- Unchanged: normal path (journal recording) behaves as before; no new commands; nothing on the audio thread.

## Tests (tests/src/core/DeviceMovesUndoTest.cpp)

- `removeDevicesRecordedKeepsDevicesWhenTheJournalRefusesTheStep`
- `chainCopyReplaceLeavesTheDestinationWhenTheRemovalCannotBeRecorded`
- `rackWrapLeavesTheChannelWhenTheRemovalCannotBeRecorded`

Each pauses the journal (`setJournalling(false)`, no timing involved) and checks the devices survive.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-93.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (fix absent, 2 new tests) | `cmake --build build -j4 --target DeviceMovesUndoTest` (build-red.log) | 0 |
| plugin fixtures were not built | `cmake --build build -j4 --target amplifier bassbooster` (build-plugins.log) | 0 |
| RED test | `ctest -R DeviceMovesUndoTest --output-on-failure` (test-red2.log) | 8: the two new tests FAIL (`device.isNull()` false at :198; names `amplifier` != `bassbooster` at :219) |
| GREEN build | `cmake --build build -j4 --target zene DeviceMovesUndoTest DeviceToolsTest DeviceToolsChainTest ConsoleStripTest MixerStripFeaturesTest RackDeferredLifetimeTest UndoHonestyTest UndoHonestyStateTest` (build-green.log) | 0 |
| GREEN test | `ctest -R DeviceMovesUndoTest --output-on-failure` (test-green.log) | 0 |
| family | `ctest -R "DeviceToolsTest\|DeviceToolsChainTest\|ConsoleStripTest\|MixerStripFeaturesTest\|RackDeferredLifetimeTest\|UndoHonestyTest\|UndoHonestyStateTest"` (test-family.log) | 0, 7/7 |
| 4b revert | `git diff -- <6 product files> > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b mutant build | `cmake --build build -j4 --target zene DeviceMovesUndoTest` (build-mutant.log) | 0 |
| 4b mutant test | `ctest -R DeviceMovesUndoTest --output-on-failure` (test-mutant.log) | 8: all 3 new tests FAIL (:198, :219, :237) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b green again | build (build-green2.log) EXIT=0; `ctest -R "DeviceMovesUndoTest\|DeviceToolsTest\|DeviceToolsChainTest\|ConsoleStripTest\|MixerStripFeaturesTest"` (test-green2.log) | 0, 5/5 |

The rack.wrap test was added after the first RED run, so it was only seen failing in the 4b mutant run, not in the first RED run.

## Gates (step 5)

BLOCKED, not run: `feature_check.py` exits 1 (gates-1.log). It tries `git -C .../gate-baselines/tree checkout -q --detach
23cd3568d9...`, which the session's git guard refuses ("bunny-guard ... not allowed in a Bunny lane", exit 97). I did not
work around it. No new file was added. `ControlDeviceMoves.h/.cpp` are listed in tests/fork-sources.txt (seen by search); I did not check the
other edited files' registration, and registration, complexity and file-length gate results are unverified. By hand,
`removeDevicesRecorded` has CCN about 6.

## Other findings

- `recreateDevices` -> `recordRecreation` (`ControlDeviceMoves.cpp:67`) and `rack.wrap`'s `addWrappingChain`
  (`addUndoStep`) also ignore a refused step; they create things, not delete them, so no data is lost. Not changed.
- `recordRecreation` is marked "review #9" as a structural step; same refusal path.

Delegation: Haiku ran every build and ctest run (RED, plugin fixtures, GREEN, family, mutant, GREEN again) and reported exit codes and failing test names; I checked the log folder and the diff myself.

## Self-check

- Test fails reverted, passes fixed: mutant run `ctest -R DeviceMovesUndoTest` EXIT=8 with all three new tests failing (test-mutant.log); fixed run EXIT=0 (test-green.log, test-green2.log). `git apply -R` / `git apply` of logs/fix.patch both EXIT=0.
- Deterministic: the tests drive `ProjectJournal::setJournalling(false)` as the refusal seam and flush deferred deletes with `sendPostedEvents(DeferredDelete)`. No timers, sleeps or threads. The journal flag is restored in the test.
- Complete: the full caller list of `removeDevicesRecorded` is `ControlCommandsDeviceCopy.cpp` (chain.copy replace), `ControlCommandsDeviceTools.cpp` (console removal), `ControlCommandsMixerTools.cpp` (chain.clean), `ControlCommandsRackWrap.cpp` (rack.wrap), found by search; all four now use the count. No other file calls it. I found no `removeEffect(` call in those four files, so they cannot delete a device any other way. Not changed: `recreateDevices` and `addWrappingChain` also ignore a refused step, but they only add things (see Other findings).
- Collateral damage: no saved-data or format code touched. When the journal records (the normal case, all existing tests) behaviour is identical. The only new behaviour is with a journal that is absent or not journalling. The only added check is "step refused", which no caller that legitimately exceeds a size limit can hit, since size never refuses a step. `chain.clean` still calls `setModified` unconditionally, as before.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE evidence applies.
- Sibling commands: chain.clean and chain.copy are changed above. chain.apply, chain.bypass_all, chain.get_state, chain.list, chain.receive, chain.rename, chain.save and the meter.* commands do not call `removeDevicesRecorded` (not in the caller list). chain.remove is registered in ControlCommandsChainEdit.cpp:290, a file I did not change and which is not in the caller list. I did not read those commands' bodies.
- Gates: BLOCKED (feature_check.py needs a `git checkout` in its baseline tree, refused by the session's git guard; see "Gates" above). submit_check's gate item will stay FAIL for that reason.

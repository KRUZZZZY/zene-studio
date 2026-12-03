FIXED

# gui-1203-session-add-the-first-device-to-an-empty-3b4bd1c257a9 - effect-load undo journalled the chain's own switch change

## Verdict: REAL

`control::journalEffectLoad()` (`src/core/ControlStructuralSupport.cpp:769`) records the step behind every effect
load (`plugin.load` at `ControlCommandsPlugin.cpp:176`, presets at `ControlCommandsTrackPresets.cpp:136`, script at
`ScriptDawEdit.cpp:239`). Its undo closure ran `removeRecordedEffect()` -> `EffectChain::removeEffect()`, which for
the last device does `m_enabledModel.setValue(false)` (`src/core/EffectChain.cpp:339-342`). With journalling on,
`setValue` calls `addJournalCheckPoint()` (`src/core/AutomatableModel.cpp:507`), so the undo pushed a checkpoint of its
own onto the undo stack. The redo closure has the same shape: re-appending the first device switches the chain on
(`EffectChain.cpp:293`). The sibling recorder `journalRemovalDocument()` (same file, :741 and :762) already wraps both
closures in `JournalPause quiet;` (class at :658); `journalEffectLoad()` was the one recorder that did not.

## Fix

`src/core/ControlStructuralSupport.cpp`, `journalEffectLoad()`: `JournalPause quiet;` at the top of the undo closure
and of the redo closure. Control/GUI thread only; nothing on the audio thread; no control command added; the
`JournalPause` class is the one already in the file.

## Regression test

`tests/src/core/DeviceMovesUndoTest.cpp`, slot `anEffectLoadUndoWritesNoCheckpointOfItsOwn()` (with a local
`LoadUndoEffect`): a local effect on an empty mixer chain, `journalEffectLoad()`, then `ProjectJournal::undo()`.
It asserts the chain is empty and switched off, `canRedo()`, and that `undoDepth()` is exactly one lower. It uses only
code that exists on the base. Deterministic: no clock, sleep or thread. It is in `DeviceMovesUndoTest.cpp` and not in
`UndoHonestyTest.cpp` because the gate counts that file as already at the 500-line limit (the first gate run,
`gate-1.log`, failed `file-length` on it); `DeviceMovesUndoTest` is already registered and fork-owned.

## Commands (logs in the run's logs folder)

| Step | Command | EXIT |
|---|---|---|
| GREEN build | `cmake --build build --target zene DeviceMovesUndoTest -j4` (build-p1.log) | 0 |
| GREEN test | `cd build/tests && ctest -R '^DeviceMovesUndoTest$' --output-on-failure` (test-p1.log) | 0 |
| fix.patch | `git diff -- src/core/ControlStructuralSupport.cpp > fix.patch` | 0 |
| revert fix | `git apply -R fix.patch` (then `touch` the source) | 0 |
| RED build | same build (build-p2.log) | 0 |
| RED test | same ctest (test-p2.log) | **8**: `Actual (journal->undoDepth()): 2`, `Expected (depth - 1): 1`, `DeviceMovesUndoTest.cpp(149)` |
| restore fix | `git apply fix.patch` (then `touch` the source) | 0 |
| GREEN build | same build (build-p3.log) | 0 |
| GREEN test | same ctest (test-p3.log) | 0 |
| family | `cmake --build build --target UndoHonestyTest UndoHonestyStateTest UndoHistoryPersistenceTest UndoHistoryOptionsTest ControlPluginBusesTest -j4` (build-n4.log) | 0 |
| family | `ctest -R 'UndoHonesty\|UndoHistoryPersistence\|UndoHistoryOptions\|DeviceMovesUndo\|ControlPluginBuses'` (test-n4.log) | 0, 6/6 passed |
| gate | `feature_check.py <worktree>` (gate-2.log) | 0, `RESULT: PASS` |

An earlier family listing (test-family.log, EXIT 8) is not a failure: four of its five tests had not been built yet
(Not Run). `test-fam2.log` and `test-n4.log` are the runs after building them.

## What I could not reproduce (unverified)

I did not reproduce the sweep's exact GUI symptom ("Amplifier still visible after Ctrl+Z"). I tried the real
command path: `rack.add_chain` + `plugin.load` amplifier into the parallel chain, then `ProjectJournal::undo()`
directly (the editor's Ctrl+Z). On the base code that run did NOT write an extra checkpoint (`undoDepth()` 2 -> 1,
redo available), so a test through `plugin.load` passes without the fix and was discarded as a regression test.
During that run `plugin.load` pushed a model checkpoint and then the action step but the depth rose by one; I did not
isolate why (a merge or coalescing inside the journal). What is demonstrated: `journalEffectLoad`'s own undo closure,
run through the journal, writes a checkpoint of its own on base and none with the fix. That is the defect Luna named
(EffectChain.cpp:341 / AutomatableModel.cpp:507). Whether it is the whole cause of the screenshot is unverified; no
GUI harness was run (no `src/gui` change, so no screenshot is required).

Not in scope: `src/gui`, Song/Record/Undo/Transport files. `ControlStructuralSupport.cpp` is fork-owned
(`tests/fork-sources.txt:2109`), as is `DeviceMovesUndoTest.cpp`, so no registration entry is needed.

## Delegation:

Haiku ran the first red/green build-and-test cycle, the family builds, and three further red/green attempts on
`plugin.load`-based tests (all of which passed without the fix and were discarded); its 5 starts are used up. I ran
the final red/green, family and gate commands myself and read the logs.

## Self-check

1. **Fails reverted, passes with the fix.** RED EXIT=8 (`test-p2.log`, `Actual (journal->undoDepth()): 2`,
   `Expected (depth - 1): 1`), GREEN EXIT=0 (`test-p1.log`, `test-p3.log`). The test builds and fails on its behaviour
   assertion with the product change reversed (RED build EXIT=0, `build-p2.log`); it calls only `journalEffectLoad`
   and `ProjectJournal`, both present on the base.
2. **Deterministic.** No clock, sleep, thread or timer. The seam is the journal itself: `ProjectJournal::undo()`
   called directly after `journalEffectLoad()`, with a local effect, and `undoDepth()` read before and after.
3. **Cause and siblings.** The cause is the missing `JournalPause` in `journalEffectLoad`'s closures. Checked: the
   redo closure (same line range, flips the chain on; paused too); `journalRemovalDocument` (:741, :762) already
   pauses both closures; `removeBuiltDevice` and `removeRecordedEffect` are called from those closures only
   (`removeRecordedEffect` is also the `plugin.unload`-family helper, which is a command, not a journal closure, and
   is unchanged). The callers of `journalEffectLoad` (`ControlCommandsPlugin.cpp:176`,
   `ControlCommandsTrackPresets.cpp:136`, `ScriptDawEdit.cpp:239`) all get the fix with no change.
4. **No collateral damage.** Only the journal recording during an effect-load undo/redo changes; saved data,
   project files, limits and checks are untouched. The paused flag is restored by the RAII destructor (a nested
   pause keeps the outer state: `m_was`). Family run `test-n4.log` 6/6 passed.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the defect was present on the base (RED run above).
6. **Realtime/undo/commands:** control/GUI thread only; no allocation on the audio thread; undo stays one step; no
   control command added.

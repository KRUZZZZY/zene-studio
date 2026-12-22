FIXED

# Cluster 5709 - Add-channel undo can leave the created channel behind

## Verdict: REAL (fixed)

The journal action step recorded by `mixer.add_channel` decided what to
delete by channel count and position, not by identity. Before the fix
(`src/core/ControlCommandsMixer.cpp`, the `mixer.add_channel` handler, then
lines 295-302):

```cpp
control::addUndoStep(
    [mixer, before]() {
        if (static_cast<int>(mixer->numChannels()) > before)
        {
            mixer->deleteChannel(static_cast<int>(mixer->numChannels()) - 1);
        }
    },
    [mixer]() { mixer->createChannel(); });
```

The transaction inverse in the same handler already named the created channel
by its persistent `ch-<n>` id, but the step the engine's undo stack actually
runs did not. Two failure shapes follow, both reproduced below:

1. Add a channel, remove an earlier channel (which records no journal step),
   then unwind the journal (GUI Ctrl+Z): the count is back at its pre-add
   value, the `>` comparison is false, and the created channel stays.
2. Add a channel, then add another channel without an undo step (direct
   `Mixer::createChannel`, the GUI path): the count grew, so the step deletes
   the LAST channel - the wrong one - and the created channel stays.

`control.undo` after the irreversible removal refuses by design
(`src/core/ControlCommandsControl.cpp:465-473`, typed refusal for an
irreversible newest record); the reachable undo path for the recorded step is
`ProjectJournal::undo()` (Ctrl+Z), which the regression test drives. That is
the path the finding describes ("removes an earlier channel (which has no
undo step), then undo the add").

## Fix

Create first, capture the new channel's persistent id, then record ONE action
step that resolves that id against the live mixer and deletes exactly that
channel (`src/core/ControlCommandsMixer.cpp:287-328`). The redo builds a
fresh channel under a NEW id (`Mixer::createChannel` allocates the id
internally, `src/core/Mixer.cpp:1145-1178`), so the tracked id lives in a
shared cell both halves update: a second undo after a redo removes the
recreated channel instead of looking for the long-gone first one. If the
created channel is already gone when the step runs, the step is a no-op and
deletes nothing else.

The identical count-based step in the sibling `bus.create`
(`src/core/ControlCommandsBus.cpp`, `handleBusCreate`) had the same defect
and is fixed the same way (`src/core/ControlCommandsBus.cpp:99-142`): create,
capture the persistent id, undo by resolving that id, redo re-tracks the
fresh bus's id. The precedent shape is `vca.create`
(`src/core/ControlCommandsVca.cpp:133-161`), which already created first and
undid by id.

Nothing else changes: the transaction payloads (before-state count, inverse
command naming the created channel by id, `reversible: true`, mechanism text)
are byte-identical, no command is added, the undo stays one step, and the
undo/redo lambdas run on the control thread exactly as before (undo is a
control-thread operation, `src/core/ControlReversibility.cpp:181-182`); no
audio-thread code is touched.

## Regression test

New registered suite `tests/src/core/MixerAddChannelUndoTest.cpp`
(registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
`tests/all-sources.txt`). It drives the real command surface
(`mixer.add_channel`, `bus.create`, `mixer.remove_channel`) and unwinds
through `ProjectJournal::undo()/redo()`; no sleeps, no wall-clock, no
timing. Slots:

- `addChannelUndoRemovesCreatedChannelAfterEarlierRemoval` - the reported
  case. RED before the fix, GREEN after.
- `addChannelUndoDoesNotDeleteLaterChannel` - a later direct-created channel
  must survive; the created one must go. RED before, GREEN after.
- `addChannelUndoRedoCycleTracksRecreatedChannel` - undo, redo, undo again
  removes the recreated (new-id) channel. Passes before and after; it guards
  the redo half against an immutable-id fix.
- `busCreateUndoRemovesCreatedBusAfterEarlierRemoval` - the sibling.
  RED before, GREEN after.

RED evidence (product fix reverse-applied, companion test rebuilt):
`test-companion-red.log` - Totals: 3 passed, 3 failed; the three failures are
exactly the slots above with "undo left the created channel behind" /
"undo did not remove the channel mixer.add_channel created".

Note on placement: the slots were first written into
`ReversibilityUndoTest.cpp`; the file-length gate then reported that file as a
new over-500-code-line item (564), so they were moved unchanged into the new
companion file and `ReversibilityUndoTest.cpp` was restored byte-identical.
The RED/GREEN proof below was re-run against the final companion file.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5709.r1/logs`
(ctest run from `build/tests`; builds with `-j4`).

- `cmake --build build --target ReversibilityUndoTest -j4` (first RED build,
  slots in ReversibilityUndoTest) -> `build-1.log` EXIT=2 (missing
  `Mixer.h` include in the test, fixed), `build-2.log` EXIT=0.
- RED: `ctest -R ReversibilityUndoTest --output-on-failure` ->
  `test-red-1.log` EXIT=8 (3 new slots failed as predicted).
- GREEN: rebuild `ReversibilityUndoTest` -> `build-3.log` EXIT=0; ctest ->
  `test-green-1.log` EXIT=0.
- 4b proof (first form): `git diff -- src/core/ControlCommandsMixer.cpp
  src/core/ControlCommandsBus.cpp > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild -> `build-4-reverted.log`
  EXIT=0; ctest -> `test-4b-red.log` EXIT=8 (FAIL without the fix);
  `git apply logs/fix.patch` EXIT=0; rebuild -> `build-5-restored.log`
  EXIT=0; ctest -> `test-4b-green.log` EXIT=0 (PASS with the fix).
- Family: `ctest -R Reversibility` -> `test-family.log` EXIT=8, then with the
  not-yet-built siblings built (`build-6-family.log` EXIT=0) ->
  `test-family2.log` EXIT=8: `ReversibilityUndoDeviceTest` and
  `ControlReversibilityTranscript` fail at loading the LADSPA host plugin
  ('ladspaeffect' is not in this build). Verified pre-existing and unrelated:
  with the fix reverse-applied, `ReversibilityUndoDeviceTest` fails
  identically (`build-7-device-reverted.log` EXIT=0,
  `test-device-unfixed.log` EXIT=8, same two LADSPA failures); fix
  re-applied (`APPLY_EXIT=0`).
- Companion file: `cmake --build build --target MixerAddChannelUndoTest -j4`
  first attempt -> `build-9-companion.log` EXIT=2 (target not yet generated;
  direct reconfigure is refused by the build guard,
  `build-10-reconfigure.log` EXIT=97, so an existing-target build triggered
  regeneration: `build-11-regen.log` EXIT=0); companion build ->
  `build-12-companion.log` EXIT=0; GREEN ctest -> `test-companion-green.log`
  EXIT=0.
- 4b proof (final form, companion test): `git apply -R logs/fix.patch`
  REVERSE_EXIT=0; rebuild -> `build-13-companion-reverted.log` EXIT=0;
  `ctest -R MixerAddChannelUndoTest` -> `test-companion-red.log` EXIT=8
  (3 failed, 3 passed - the FAILs are the three discriminating slots);
  `git apply logs/fix.patch` APPLY_EXIT=0; rebuild of
  `MixerAddChannelUndoTest ReversibilityUndoTest zene` ->
  `build-14-final.log` EXIT=0; `ctest -R
  "MixerAddChannelUndoTest|ReversibilityUndoTest"` ->
  `test-companion-green2.log` EXIT=0 (2/2 passed).
- Siblings with the rebuilt `zene`:
  `ctest -R "ControlBusCommands|ReversibilityContractTest|ControlArmReversibilityTest"`
  -> `test-siblings.log` EXIT=0 (3/3 passed); earlier
  `test-buscommands.log` EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5709`:
  first run (`feature-check-1.log` EXIT=1) reported the test slots' original
  home as a new over-500-code-line file (564) - the slots were moved to the
  companion file for exactly this; second run (`feature-check-2.log` EXIT=1)
  failed fork-sources/all-sources-reproduce because the new file was not yet
  tracked (`git ls-files` recipe); after `git add` of the seven changed paths
  (ADD_EXIT=0) the third run (`feature-check-3.log` EXIT=0) is PASS on all
  eight gates: fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length.

## Test matrix (procedure step 3)

- Normal path: plain add -> undo removes the created channel (existing
  `ReversibilityUndoTest::mixerWritesUndoToTheirPreCommandState`, still
  passing), plus the redo cycle slot here.
- Failure path: created channel already gone at undo time -> step resolves
  the id, finds nothing, deletes nothing (by construction at
  `ControlCommandsMixer.cpp:316-323`; the earlier-removal slot covers the
  adjacent case where a DIFFERENT channel is gone).
- Exhaustion: no limit is added or checked; an unbounded mixer vector gains
  no cap, so no legitimate caller is rejected.
- Reconfiguration: earlier channel removed / later channel added between the
  create and the undo - the two discriminating slots.
- Audio thread: untouched; the lambdas run on the control thread when the
  journal unwinds, as the previous step already did.
- Platforms: no platform-specific code; `<memory>` only.

## Other findings

- Pre-existing environment failures, not touched by this change:
  `ReversibilityUndoDeviceTest` (2 slots) and
  `ControlReversibilityTranscript` fail in this build tree with
  "the LADSPA host plugin 'ladspaeffect' is not in this build"
  (proven identical with the fix reverted, see above).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Yes. Final-form proof against
  `MixerAddChannelUndoTest`: `git apply -R logs/fix.patch` (REVERSE_EXIT=0),
  rebuild `MixerAddChannelUndoTest` (`build-13-companion-reverted.log`
  EXIT=0), `ctest -R MixerAddChannelUndoTest --output-on-failure` ->
  `test-companion-red.log` EXIT=8 (3 failed: the earlier-removal, the
  wrong-channel and the bus slots; the redo-cycle slot passes both ways by
  design). Then `git apply logs/fix.patch` (APPLY_EXIT=0), rebuild
  (`build-14-final.log` EXIT=0), same ctest plus `ReversibilityUndoTest` ->
  `test-companion-green2.log` EXIT=0 (2/2 passed). The same revert/reapply
  cycle was run once against the slots' first home in
  `ReversibilityUndoTest` with the same EXIT=8 / EXIT=0 pair
  (`test-4b-red.log` / `test-4b-green.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** Yes. The test
  drives synchronous calls only: registry commands (`mixer.add_channel`,
  `bus.create`, `mixer.remove_channel`), direct `Mixer::createChannel()` for
  the no-undo-step channel, and synchronous `ProjectJournal::undo()/redo()`
  (the seam - the journal's own unwind, which is what Ctrl+Z runs). No
  sleeps, no timers, no threads; channel identity is read back through
  `mixer.get_state`. Undo coalescing does not apply (no `mixer.add_channel`
  coalescing entry in `src/core/ControlReversibilityTableAction.cpp:141-152`),
  so nothing depends on elapsed time.
- **Fix at the cause and complete: every caller and sibling checked.** The
  cause was the recorded undo step's identification strategy (count +
  last-position). Fixed in `mixer.add_channel`
  (`src/core/ControlCommandsMixer.cpp:287-328`) and in its identical sibling
  `bus.create` (`src/core/ControlCommandsBus.cpp:99-142`), found by searching
  for the `numChannels() - 1` / count-comparison pattern across `src/core`:
  those two were the only occurrences. `vca.create`
  (`src/core/ControlCommandsVca.cpp:133-161`) was checked and already undoes
  by captured id. The transaction inverses for both commands already named
  the created channel by persistent id and are unchanged; the redo half now
  re-tracks the fresh channel's id in a shared cell so undo-after-redo stays
  consistent. `Mixer::deleteChannel` is called with the resolved channel's
  own index, the same path `mixer.remove_channel` uses.
- **No collateral damage.** No saved-data format, schema or limit changes:
  the transaction payloads are byte-identical, no cap is added (the mixer
  channel vector stays unbounded), and no other caller is newly refused - an
  undo whose channel is already gone is a no-op deleting nothing. Existing
  suites with the fix: `ReversibilityUndoTest` PASS, `ReversibilityContractTest`
  PASS, `ControlArmReversibilityTest` PASS, `ControlBusCommands` PASS
  (`test-companion-green2.log`, `test-siblings.log`, both EXIT=0). The two
  failing family members (`ReversibilityUndoDeviceTest`,
  `ControlReversibilityTranscript`) fail identically with the fix reverted
  on the missing LADSPA host plugin - pre-existing, unrelated.
- **Sibling commands in the changed files (`bus.create`, `bus.list`,
  `bus.remove`).** `bus.create` had the identical count-based undo step and
  is fixed the same way (`src/core/ControlCommandsBus.cpp:99-142`), covered
  by `busCreateUndoRemovesCreatedBusAfterEarlierRemoval` and by the passing
  `ControlBusCommands` transcript. `bus.list`
  (`src/core/ControlCommandsBus.cpp:80-97`, unchanged) is read-only: it
  records no undo step and mutates nothing, so the fix cannot affect it.
  `bus.remove`
  (`src/core/ControlCommandsBus.cpp:165` onward, unchanged handler) resolves
  the named channel by persistent id, deletes it
  by that channel's own index, and records NO journal step
  (`reversible: false`, snapshot only) - there is no created-channel undo
  step to misidentify, so it is unaffected; the regression test relies on
  exactly that semantics (the removal leaves the add's journal step on top).
  In the mixer file, `mixer.remove_channel` is likewise unchanged and is the
  path the fixed undo step mirrors.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  REAL/FIXED. Pre-fix evidence: `ControlCommandsMixer.cpp` lines 295-302
  (count comparison + delete last) versus the id-based transaction inverse
  at then-lines 316-318 in the same handler; reproduced by the RED slots
  above.


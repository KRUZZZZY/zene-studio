FIXED

# cluster new-p9-47: Clearing a trigger can leave a per-voice modulator without a track

new-p9-47: FIXED

## Finding
`src/core/ControlCommandsModulatorTools.cpp:150` (historical): `trigger_set` set `triggerTrack` to -1 for an empty
`track` (or `"none"`) but left `perVoice` untouched. A per-voice modulator runs one cycle per note of its trigger
track, so the pair `perVoice == true, triggerTrack == -1` is a state the rest of the feature says cannot exist:

- `include/ModulationLayer.h:166-169` - the field's own contract: "one cycle PER NOTE of the trigger track ... Needs a
  trigger track."
- `src/core/ControlCommandsModulatorVoices.cpp:106-111` - `voice_set` refuses to create that pair
  (`a per-voice modulator runs a cycle per note of a track: give 'trigger' (trk-<n>)`).
- `src/core/ModulationLayerPublisher.cpp:86` - the publisher only counts a modulator as per-voice when
  `track >= 0 && perVoice`, and `:295` (`perNoteEntry`) requires `triggerTrack >= 0`, so the audio block silently ran
  such a modulator as a free-running one.
- `src/core/ControlModulationSupport.cpp:208` - meanwhile `get_state` still reported `per_voice: true` (and the saved
  file carried `pervoice="1"` with no `trigger`), so the reply and the persisted project disagreed with the audio path.

## Decision
REAL. `trigger_set` was the only command that could produce the pair: `voice_set` refuses it, `voice_set` with
`trigger: null` refuses it (`ControlCommandsModulatorVoices.cpp:92-111`), `modulator.create`'s schema has no
`per_voice`/`trigger` field (`src/core/ControlCommandsModulator.cpp:128-139`), and `rate_set`/`formula_set` edit a copy
of the source (`modulationSourceFromArgs(args, previous, ...)`, `ControlCommandsModulator.cpp:359`), so they keep both
fields. The finding's own RED run below shows the pair being produced by `modulator.trigger_set`.

## Fix
`src/core/ControlCommandsModulatorTools.cpp:150-159` - clearing the trigger now clears the per-voice flag in the same
edit, so the two fields can never disagree:

```cpp
if (id.isEmpty() || id == QLatin1String("none"))
{
    // A per-voice modulator runs one cycle per note of the trigger track, so it cannot outlive
    // that track: voice_set refuses to enable the flag without one (ControlCommandsModulatorVoices.cpp).
    // Clearing the trigger clears it too, in the same edit and the same undo step, so the two
    // fields never disagree.
    modulator->source.triggerTrack = -1;
    modulator->source.perVoice = false;
    return true;
}
```

Chosen over refusing the clear because a refusal would reject a call that has a meaning ("let it run free"), and
because it would break callers that legitimately clear every modulator's trigger. The audible behaviour is unchanged
(the block already ran the pair as free-running); only the flag, the `get_state` reply and the saved file become
honest. The command's description (`:184-189`) now says so. One undo step: `editModulator` still captures the whole
modulator before/after and `sameSource` compares `perVoice` (`ControlCommandsModulatorTools.cpp:92`), so the step
restores the follower and the flag together, and a repeated clear of an already-clear modulator records no step.

## Regression test
`tests/src/core/ModulatorToolsTest.cpp:270` - `clearingTheTriggerTurnsPerVoiceOff` (the regression):
per-voice on a real instrument track (`modulator.voice_set`), then `modulator.trigger_set` with `"none"`. It requires
the command to succeed, `triggerTrack == -1`, `perVoice == false`, no `trigger`/`per_voice` in the reply, the
republished runtime (`runtime().sources[0].perVoice == false`) and ONE `control.undo` that restores both fields.

`tests/src/core/ModulatorToolsTest.cpp:299` - `aRepeatedClearKeepsUndoAndTheWayBack`: the first clear is one undo
step, a second identical clear records none (`undoDepth` unchanged), and per-voice mode can be enabled again with a
track afterwards.

Test matrix:

| Path | Case | Test |
|---|---|---|
| normal | per-voice follower -> clear -> free-running, reply and runtime agree | `clearingTheTriggerTurnsPerVoiceOff` |
| failure | `voice_set` per-voice without a trigger is still refused (unchanged) | existing `InstrumentLayersCommandsTest::perVoiceModulatorReportsItsMode` |
| exhaustion / no-op | repeating the clear records no second undo step | `aRepeatedClearKeepsUndoAndTheWayBack` |
| reconfiguration | per-voice re-enabled with a track after the clear | `aRepeatedClearKeepsUndoAndTheWayBack` |
| undo | one step restores trigger track AND per-voice flag | `clearingTheTriggerTurnsPerVoiceOff` |
| audio thread | no audio-path code touched; the publisher's own `publishTriggers` recomputes the flag and drops the voices (atomics only) | `tests/src/core/ModulatorToolsTest.cpp:289` asserts the republished runtime |
| platform | only `QJsonObject`/`QString`/`QtTest` used; no Qt-6-only API, no POSIX path | builds and runs here (Qt 6.12, GCC 16.2.1) |

## Commands run this session
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-47.r1/logs`. All commands run in the worktree (ctest from
`build/tests`); exit codes are the shell's own, unpiped.

RED (test first, product code untouched):
- `cmake --build build --target ModulatorToolsTest -j4 > .../logs/build-1-test-red.log 2>&1; echo EXIT=$?` -> `EXIT=0`
- `cd build/tests && ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` -> `EXIT=8`
  - `FAIL!  : ModulatorToolsTest::clearingTheTriggerTurnsPerVoiceOff '!first().source.perVoice' returned FALSE. (a modulator that follows no track stayed per-voice)` at `ModulatorToolsTest.cpp(284)`

GREEN:
- `cmake --build build --target zene ModulatorToolsTest ControlModulatorCommandsTest InstrumentLayersCommandsTest ModulationLayerTest ModulatorPanelTest -j4 > .../logs/build-2-fix.log 2>&1; echo EXIT=$?` -> `EXIT=0`
  (`Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsModulatorTools.cpp.o`, `Linking CXX executable ../zene`)
- `cd build/tests && ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` -> `EXIT=0` (`100% tests passed out of 1`)
- `cmake --build build --target ModulationLayerValueTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > .../logs/build-3-family-tests.log 2>&1; echo EXIT=$?` -> `EXIT=0` (those three binaries were not built in this tree; a first family run, `test-3-family.log`, reported them "Not Run")
- `cd build/tests && ctest -R 'ModulatorToolsTest|ControlModulatorCommandsTest|ModulationLayerTest|ModulationLayerValueTest|ModulationLayerProjectRoundTripTest|ModulationRateTest|InstrumentLayersCommandsTest|ModulatorPanelTest|ControlCommandsSnapshot' --output-on-failure > .../logs/test-4-family-green.log 2>&1; echo EXIT=$?` -> `EXIT=0` (9/9 passed, including `ControlCommandsSnapshot`)

4b - the test catches the bug (reverse the product hunk, rebuild, run; reapply, rebuild, run):
- `git diff -- src/core/ControlCommandsModulatorTools.cpp > .../logs/fix.patch; echo EXIT=$?` -> `EXIT=0` (32 lines)
- `git apply -R .../logs/fix.patch; echo EXIT=$?` -> `EXIT=0` (`git status --short` then showed only `M tests/src/core/ModulatorToolsTest.cpp`)
- `cmake --build build --target zene ModulatorToolsTest -j4 > .../logs/build-4-reversed.log 2>&1; echo EXIT=$?` -> `EXIT=0` (it rebuilt `ControlCommandsModulatorTools.cpp.o` and relinked `zene`)
- `cd build/tests && ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-5-red-after-reverse.log 2>&1; echo EXIT=$?` -> `EXIT=8` (`FAIL!` at `ModulatorToolsTest.cpp(284)`, same assertion)
- `git apply .../logs/fix.patch; echo EXIT=$?` -> `EXIT=0`
- `cmake --build build --target zene ModulatorToolsTest -j4 > .../logs/build-5-reapplied.log 2>&1; echo EXIT=$?` -> `EXIT=0` (rebuilt `ControlCommandsModulatorTools.cpp.o`, relinked `zene`)
- `cd build/tests && ctest -R ModulatorToolsTest --output-on-failure > .../logs/test-6-green-after-reapply.log 2>&1; echo EXIT=$?` -> `EXIT=0` (`100% tests passed out of 1`)

Gates:
- `FEATURE_CHECK_LOG_DIR=.../logs/gate python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-47 > .../logs/gate-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`

```
feature-check kads-new-p9-47 (base 34b5e30a2, 2 changed files; logs in .../logs/gate)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverse: `git apply -R` `EXIT=0`, rebuild `EXIT=0`, `ctest -R ModulatorToolsTest` `EXIT=8` with `FAIL! ... clearingTheTriggerTurnsPerVoiceOff ... at ModulatorToolsTest.cpp(284)`
  (`logs/test-5-red-after-reverse.log`). Restored: `git apply` `EXIT=0`, rebuild `EXIT=0`, `ctest` `EXIT=0`
  (`logs/test-6-green-after-reapply.log`). The first RED run before the fix had the same `EXIT=8` and assertion
  (`logs/test-1-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  It calls the registered commands synchronously on the QtTest thread and reads the just-published
  `ModulationLayerPublisher` state (`publisher().runtime()`, `first().source`) with no timer, no sleep and no audio
  device. All inputs are explicit JSON values and a track created in the test; the undo depth is compared
  arithmetically (`Engine::projectJournal()->undoDepth()`), not by waiting. No `QSKIP`/`QEXPECT_FAIL` added.
- **The fix is at the cause and complete: every caller and sibling was checked and stays consistent.**
  Callers of `triggerTrack`: `voice_set` (`ControlCommandsModulatorVoices.cpp:92-111`, refuses the pair, unchanged);
  `trigger_set` (fixed); `loadModulator` (`ModulationLayer.cpp:173`, untouched - saved data loads as before);
  `triggerSource` readers (`sinceTrigger`, `publishTriggers`, `applyVoiceEntry`) only compare the id, so both values
  agree after the fix. `editModulator`'s no-op comparison includes `perVoice` (`ControlCommandsModulatorTools.cpp:92`),
  so the undo step is still one honest step. Siblings listed below.
- **No collateral damage: old projects and saved data still load as before, and no limit/check was added.**
  The change adds no refusal and no limit: every call `trigger_set` accepted before is still accepted, and
  `trigger_set` with a real track is byte-for-byte the old path. `ModulationLayer::loadSettings` is untouched, and a
  project saved while the bug was live (`pervoice="1"`, no `trigger`) still loads with exactly the state it had
  (`ModulationLayer.cpp:160,173`); the next `trigger_set`/`voice_set` normalizes it. Save only writes the attributes it
  did before (`ModulationLayer.cpp:81-82`). `ModulationLayerProjectRoundTripTest`, `ModulationLayerValueTest`,
  `ControlModulatorCommandsTest`, `InstrumentLayersCommandsTest` and `ModulationLayerTest` all still pass
  (`logs/test-4-family-green.log`, `EXIT=0`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED runs above show the
  pair being produced by the command before the change.
- **Sibling commands in the changed command file** (`modulator.*`, from the committed snapshot): `modulator.create`
  (schema has no per-voice/trigger fields, so it creates the default pair `false/-1`; unchanged), `modulator.remove`
  (drops the whole modulator), `modulator.rate_set` (starts from the previous source -
  `modulationSourceFromArgs(args, previous, ...)` - so it keeps both fields; unchanged), `modulator.formula_set` (edits
  a copy of the modulator and writes the whole one back, keeping both fields), `modulator.depth_set`,
  `modulator.per_sample_set`, `modulator.target_set`, `modulator.target_remove` (routes only, they never write the
  source), `modulator.get_state` and `modulator.instrument_target_set` (read-only / routes), `modulator.voice_set` (the
  other side of the same invariant: it refuses `per_voice: true` with no trigger and is the supported way to turn the
  flag on or off), `modulator.trigger_set` (fixed). No other command can write `perVoice` or `triggerTrack`.

## Other findings
- Deleting the trigger track does not clear `triggerTrack`/`perVoice`; the modulator then keeps the dead id and waits
  at the start of its cycle. That is a different path (track removal, not trigger clearing) and is unchanged here.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` still carries the previous `modulator.trigger_set`
  description text. Its id set is unchanged and `ControlCommandsSnapshot` passes (`logs/test-4-family-green.log`).
- The committed `ModulationLayer` fixture data was not touched; no saved-data fixture needs the pair to disagree.

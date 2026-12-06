FIXED

# Cluster 5642: Console creation failures are ignored

5642: FIXED

## Decision: REAL

- `src/core/ControlCommandsDeviceTools.cpp:294-310` (before the fix): `placeConsoles` declared `ControlResult error`
  (:297), handed it to `recreateDevices` (:307) and never read it. The only thing it did with the rebuild was
  `!....isEmpty()`: an empty result was counted as "this channel needed no console", so the channel was dropped from
  `added` in silence.
- `src/core/ControlCommandsDeviceTools.cpp:325-329` (before the fix): `consoleApply` turned that short count into
  `ControlResult::success({added, changed, channels})`. A rebuild that failed on a later channel therefore answered
  SUCCESS with a lower `added` and no explanation - the reported behaviour.
- The contract says the opposite: `include/ControlDeviceMoves.h:48-50` documents `recreateDevices` as stopping "at the
  first device that cannot be recreated (@a error says why)".
- The failure is a real production path, not an artificial one: `recreateDevices` fails when
  `recreateEffectFromState` returns nullptr (`src/core/ControlDeviceMoves.cpp:108-113`), and a REBUILT device is
  attached by `attachRecordedDevice` (`src/core/ControlStructuralSupport.cpp:496-534`), which refuses the device when
  its automation models cannot be registered with the audio engine. The engine's own seam
  (`AudioEngine::setAutomatableModelRegistrationFailureForTest`, `include/AudioEngine.h:631-632`,
  `src/core/AudioEngine.cpp:659-666`) provokes exactly that refusal.
- The earlier REAL-UNTESTED note (docs/bunny-fixes-2026-10-05/cmds1/batch-10.md) said the failure "cannot be
  provoked headlessly". That was true of the state `consoleTemplate` builds (a document the same catalogue entry just
  produced), but the attach half fails for a reason the document cannot express: model registration. `consoleTemplate`
  builds its scratch console OUTSIDE `DeferredModelRegistrationScope`
  (`src/core/ControlStructuralSupport.cpp:473-474` defers only in `instantiateRecordedDevice`), so arming the refusal
  after the first console is appended fails every later channel's rebuild and leaves the earlier ones in place - the
  partial apply the finding describes. RED reproduces it exactly: `reported as SUCCESS with added=1 of 4 channels`.

## Fix (one product file)

`src/core/ControlCommandsDeviceTools.cpp`:

- `placeConsoles` now returns `bool` and fills `int* added` / `ControlResult* error`
  (`src/core/ControlCommandsDeviceTools.cpp:292-322`). It stops at the first channel whose console could not be built,
  and returns a `Refused` (or the recorded `errorKind`) failure that NAMES the channel:
  `"the console could not be built on <ch-id>: <why>"`. An empty result with no recorded reason (the chain finder
  found no chain - `recreateDevices` leaves `*error` untouched on that path, `src/core/ControlDeviceMoves.cpp:101-102`)
  still fails, with "the engine did not build it"; it is never counted as a channel that needed no console.
- `consoleApply` returns that failure (`:333-338`) instead of a success with a short `added`.
- Rollback is not re-implemented here: `ControlRegistry::runHandler` already merges a mutating call's steps and takes
  them back when the call failed (`src/core/ControlRegistry.cpp:398-408`, `settledStepSerial`), and
  `ProjectJournal::rollBackTopStep()` runs the recorded actions in reverse (`src/core/ProjectJournalStructural.cpp:102-118`).
  So the consoles the same call already placed are removed, and the failed call leaves no undo step (cluster 4039).
- Callers and siblings checked: `placeConsoles` has exactly one caller (`consoleApply`, :338). `recreateDevices` has
  exactly one product caller (`placeConsoles`); the other two functions of the file - `rackSplit` (:150-157) and
  `impulseLoad` (:381-382) - already test their `ControlResult*` out-params, and `consoleTemplate`/`removeConsoles`
  are untouched. No other `&error` in the file is left unread.
- No limit was added. The new predicate is "an empty recreation result is a failure", which is true by definition:
  no device was made. A channel that already carries a console never reaches it (unchanged), and `remove` is untouched.
- Realtime: nothing here runs on the audio thread; the whole path is the agent/GUI command handler. No new control
  command, no snapshot change, no command metadata change. Undo stays one honest step: a success records exactly what
  it did before, a failure records nothing.
- Saved data: no file-format, project-load or device-document change.

## Regression test

`tests/src/core/DeviceDspTestParts2.h` - `DeviceDspTest::aFailedConsoleFailsTheApplyAndPlacesNothing`
(declared in `tests/src/core/DeviceDspTest.cpp`, with the `consoleAvailable()` helper beside `loadByName`): no new
target, no new file, no skip.

- It sets up four or more channels with empty chains, then connects to channel 0's chain `Model::dataChanged` and arms
  the engine's registration refusal on the first emission - the append of the FIRST console
  (`EffectChain::appendEffect` emits it, `src/core/EffectChain.cpp:279-297`, the emission at :296). Channel 0 is built; every later channel's
  rebuild is refused.
- It asserts: the command FAILS (`!applied.ok`), the kind is `Refused`, the message contains the failed channel's id,
  no channel carries a console afterwards (the partial add was taken back), and `ProjectJournal::undoDepth()` is
  unchanged.
- Determinism: the trigger is the signal inside the same call, not a timer, thread or sleep; the seam is a documented
  engine test hook and is disarmed by a scope guard on every exit.
- Test matrix: normal path - the existing `theConsoleGoesOnEveryChannel`, `oneConsoleApplyIsOneUndoStep`,
  `applyingTheValueAlreadyThereReportsNoChange` (family run, 6/6 passed). Failure - the new case. Exhaustion - a
  channel with no chain (empty result), covered by the same failure branch. Reconfiguration - `remove` path untouched,
  covered by `removingNoConsoleLeavesTheProjectClean`. Audio thread - not involved. Platform - plain Qt/C++20, no
  platform API (the only Qt call added in the test is `QObject::connect`/`disconnect` and `qScopeGuard`).

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5642.r1/logs`, summarised in `commands.log`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (product unchanged, test present) | `cmake --build build --target DeviceDspTest -j4` | build-1-warm.log (compiles `DeviceDspTest.cpp.o`), no-op rerun build-2-red.log | 0 |
| RED run | `cd build/tests && ctest -R '^DeviceDspTest$' --output-on-failure` | test-1-red.log: `FAIL! ... '!applied.ok' returned FALSE. (a console that could not be built on ch-9 was reported as SUCCESS with added=1 of 4 channels)` | 8 |
| GREEN build | `cmake --build build --target zene DeviceDspTest -j4` | build-3-green.log | 0 |
| GREEN run (whole binary) | `cd build/tests && ctest -R '^DeviceDspTest$' --output-on-failure` | test-2-green.log: 1/1 passed | 0 |
| GREEN run (the case) | `cd build/tests && ./DeviceDspTest aFailedConsoleFailsTheApplyAndPlacesNothing` | test-2b-green-single.log: `PASS`, `Totals: 3 passed, 0 failed` | 0 |
| 4b reverse | `git diff -- src/core/ControlCommandsDeviceTools.cpp > logs/fix.patch` | fix.patch, 56 lines | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | | 0 |
| 4b RED build | `cmake --build build --target zene DeviceDspTest -j4` | build-4-red-reversed.log | 0 |
| 4b RED run | `cd build/tests && ./DeviceDspTest aFailedConsoleFailsTheApplyAndPlacesNothing` | test-3-red-reversed.log: `FAIL! ... '!applied.ok' returned FALSE. (added=1 of 4 channels)`, `Totals: 2 passed, 1 failed` | 1 |
| 4b restore | `git apply logs/fix.patch` | | 0 |
| 4b GREEN build | `cmake --build build --target zene DeviceDspTest -j4` | build-5-green-restored.log | 0 |
| 4b GREEN run | `cd build/tests && ./DeviceDspTest aFailedConsoleFailsTheApplyAndPlacesNothing` | test-4-green-restored.log: `PASS`, `Totals: 3 passed, 0 failed` | 0 |
| family build | `cmake --build build --target DeviceToolsTest DeviceToolsChainTest ConsoleStripTest DeviceMovesUndoTest ReversibilityUndoDeviceTest -j4` | build-6-family.log (`BUILD_EXIT=0`) | 0 |
| family run | `cd build/tests && ctest -R '^(DeviceDspTest\|DeviceToolsTest\|DeviceToolsChainTest\|ConsoleStripTest\|DeviceMovesUndoTest\|ReversibilityUndoDeviceTest)$' --output-on-failure` | test-5-family.log: 6/6 passed | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log: every row PASS, `RESULT: PASS` | 0 |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5642` | submit-2.log: every row PASS, `RESULT: PASS - submit`, all ASKs answered in `## Self-check` | 0 |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
   `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0 (build-4-red-reversed.log), run EXIT=1 with
   `FAIL! : DeviceDspTest::aFailedConsoleFailsTheApplyAndPlacesNothing() '!applied.ok' returned FALSE. (a console that
   could not be built on ch-9 was reported as SUCCESS with added=1 of 4 channels)` (test-3-red-reversed.log).
   Restored: `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0 (build-5-green-restored.log), run EXIT=0 with `PASS`
   and `Totals: 3 passed, 0 failed` (test-4-green-restored.log). The first RED run, before the fix was ever written,
   was ctest EXIT=8 with the same assertion (test-1-red.log).
2. **The test is deterministic.** No wall-clock wait, sleep, thread or race: the case arms the engine's documented
   seam (`setAutomatableModelRegistrationFailureForTest`) from the `Model::dataChanged` emission that
   `EffectChain::appendEffect` performs when the first console is placed, i.e. inside the command under test, and a
   `qScopeGuard` disconnects and disarms it on every exit. The assertion about the seam (`refusalArmed`) fails the
   case if the trigger ever stops firing, so it cannot silently become a no-op.
3. **The fix is at the cause and complete.** `placeConsoles` now returns its failure instead of discarding it, and
   `consoleApply` propagates it. Every caller/sibling was listed above (one caller, one product caller of
   `recreateDevices`, the other two handlers of the file already check their out-params). The rollback is the existing
   failed-edit rollback, not a second mechanism, so a failed apply and a failed device write behave alike.
4. **No collateral damage.** No file format or load path changed; the console document, the `remove` path and the
   `changed` path are untouched; a channel that already has a console is still skipped and still takes the new values.
   The only new refusal is "a channel's console could not be built", which cannot be true for a successful placement.
   Nothing in the diff is on the audio thread.
5. **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
6. **Sibling commands.** The diff touches `src/core/ControlCommandsDeviceTools.cpp`, whose other commands are
   `plugin.impulse_load` and `rack.split`: both already return their typed errors (`impulseLoad` refuses a missing file,
   an undecodable file, an oversized/unloadable impulse; `rackSplit`, `:147-166`, refuses a split on a one-chain rack),
   and neither places a device that could silently fail. `mixer.console_apply`'s `remove` branch (`removeConsoles`)
   counts only removals that were recorded, unchanged. The `rack.*` commands the check lists (`rack.add_chain`,
   `rack.get_state`, `rack.layer_*`, `rack.layers`, `rack.macro_*`, `rack.macro_target_*`) are registered in
   `src/core/ControlCommandsRack.cpp` (`registerRackCommands`, :404), `ControlCommandsRackLayers.cpp`,
   `ControlCommandsRackMacros.cpp`, `ControlCommandsRackMacroPair.cpp` and `ControlCommandsRackZones.cpp` - files this
   diff does not touch (`git status` clean for all of them). None of them can call the changed functions: `placeConsoles`
   is TU-local to `ControlCommandsDeviceTools.cpp` (no declaration in any header; its only two references in the tree
   are the definition and `consoleApply`'s call), and none of them places a console or reads `added`. `rack.split` is the
   only rack handler in the changed file and is unchanged.

## Other findings

- `control::recreateDevices` does not set its `ControlResult* error` on the "chain not found" path
  (`src/core/ControlDeviceMoves.cpp:101-102`), although `include/ControlDeviceMoves.h:48-50` says `error` says why. The
  fixed caller no longer depends on it (it supplies its own reason), so no behaviour is wrong today; a follow-up could
  make the helper set a typed `NotFound`/`Refused` there so a future caller cannot read an empty `ControlResult` (whose
  default is `ok == true`) as "no error". Not changed here to keep this unit to the reported defect.
- `DeviceDspTest` still skips its de-esser, transient-shaper, vocoder, dynamic-EQ and convolution-reverb cases in a
  targeted build (`QSKIP`, existing lines, visible in test-1-red.log). Not touched: the new case requires the console
  module instead of skipping, and `tests/CMakeLists.txt` already makes the target depend on it.

FIXED

Cluster `new-p23-6`, BUG 9: "session.bind records an undo step for an identical binding".

## Verdict: REAL, measured

`storeBindings()` (`src/core/ControlCommandsLaunchBindings.cpp:316`) read the store into `before`, then
called `LaunchBindings::setBindings(next)` and `control::addUndoStep(...)` unconditionally. `bind()`
(`:340`) rebuilds `next` as "the stored bindings without this note/channel, plus the new binding"
(`without()` at `:329`), so binding the same note to the same action a second time produced an array
equal to the stored one - and a second, empty undo step on top of the real one.

Why the two calls are two steps in the shipped configuration: `session.bind`'s contract row
(`src/core/ControlReversibilityTableDevices.cpp:89`) declares no coalescing target (the `R(...)` row
passes a null `coalesceTarget`), and `UndoCoalescer::continues()` returns false for a command without
one (`src/core/ControlUndoCoalescing.cpp:47-56`, `coalescingKey` returns an empty key). So one
`control.undo` put back exactly what was already there (the binding stayed), and the binding needed a
second undo - the reported symptom.

The same shape existed twice more in the file, checked as required:

| Site | Status |
| --- | --- |
| `storeCommandBindings()` `:158` (command store twin) | left as is - its only caller `unbindCommand()` `:244` refuses a removal that changes nothing (`:250`) before calling it (`:255`), so the guard would be unreachable |
| `bindCommand()` `:216` (writes BOTH stores, its own step) | fixed: reachable no-op (bind the same note to the same command twice) |

## The fix

- `storeBindings()` `:316`: when `next == before` (`:322`) return the stored array without writing and
  without recording a step.
- `bindCommand()` `:216` now ends with `storeBothBindings(launcher, next)` (`:241`, helper at `:201`),
  which keeps the same two writes and the same ONE undo step and gains the same guard when both stores
  already hold exactly those lists.

Registry behaviour stays honest without further work: a call that leaves no journal step and no
`__transaction` payload is already "changed nothing" (`ControlRegistry::changedNothing()`,
`src/core/ControlRegistry.cpp:322`) so it records no transaction either (the documented W3-batchA #8
rule). Undo is still one step per binding edit; no control command was added, nothing changed on the
audio thread or in any process/render path.

## Evidence - commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-6.r1/logs`)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target MidiCommandBindingsTest -j4` (RED build: test added, fix not yet written) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | 8 | `test-1.log` - `FAIL! aRepeatedIdenticalLauncherBindRecordsOneStep` and `FAIL! aRepeatedIdenticalCommandBindRecordsOneStep`: `Actual (undoDepth()): 2 / Expected (before + 1): 1` |
| 3 | `cmake --build build --target MidiCommandBindingsTest zene -j4` (GREEN) | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' -V` | 0 | `test-3.log` - `PASS` on both new cases, `Totals: 14 passed, 0 failed, 0 skipped` |
| 5 | `git diff -- src/core/ControlCommandsLaunchBindings.cpp > .../logs/fix.patch` | 0 | `fix.patch` (55 lines) |
| 6 | `git apply -R .../logs/fix.patch` (4b: product fix reverted, test kept) | 0 | `git status` showed only `M tests/src/core/MidiCommandBindingsTest.cpp` |
| 7 | `cmake --build build --target MidiCommandBindingsTest -j4` | 0 | `build-5-reverted.log` (`BUILD_EXIT=0`) |
| 8 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' -V` | 8 | `test-8-reverted-red.log` (`TEST_EXIT=8`), both new cases `FAIL!`, `Totals: 12 passed, 2 failed` |
| 9 | `git apply .../logs/fix.patch` (4b: fix restored) | 0 | `git status` showed both files modified again |
| 10 | `cmake --build build --target MidiCommandBindingsTest zene -j4` | 0 | `build-6-reapplied.log` (`BUILD_EXIT=0`, `Built target zene`) |
| 11 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' -V` | 0 | `test-9-reapplied-green.log` (`TEST_EXIT=0`), both new cases `PASS`, `Totals: 14 passed` |
| 12 | `cd build/tests && ctest -R 'MidiCommandBindings\|MidiWorkflowBindings\|RecordingPass\|ControlSessionLaunch\|CollabPolicy\|UndoBounds\|ReversibilityUndoTest\|ReversibilityContractTest\|ControlArmReversibilityTest' --output-on-failure` | 0 | `test-10-family-final.log` - `100% tests passed out of 11` |
| 13 | `python3 .../qwen/feature_check.py <worktree>` | 0 | `gates-1.log` - `RESULT: PASS`, all eight rows PASS |

Steps 7/8 and 10/11 are the requirement of step 4b: with the product change reverted the regression
test fails (exit 8); restored, it passes (exit 0).

The wider first family run (`test-6-family.log`, 16 tests) had three reds, none caused by this change:
`ReversibilityUndoDeviceTest` and `ControlReversibilityTranscript` fail on
`the LADSPA host plugin 'ladspaeffect' is not in this build` (this build tree has no
`build/plugins/LadspaEffect/*.so`; `cmake --build build --target LadspaEffect` answers
`No rule to make target`, `build-4-ladspa.log`, EXIT=2), and `CollabTransportTest` failed its
wall-clock throttle check (`snapshotsSent 3 vs 2`, `tests/src/core/CollabTransportTestParts2.h:294`)
and passed on rerun (`test-7-collab-rerun.log`, EXIT=0). None of them drives `session.bind`.

## Callers and siblings checked

- `bind()` `:340` → `storeBindings` (`:351`): the reported path, fixed by the guard.
- `unbind()` `:354` → `storeBindings` (`:363`): already refuses a removal that changes nothing
  (`:359`, size guard, `NotFound`), so it never reached the new guard with an equal array.
- `bindCommand()` `:216` → `storeBothBindings` (`:201`): the other path into the same two stores,
  guarded identically.
- `storeCommandBindings()` `:158` → only caller `unbindCommand()` `:244`, which refuses a no-op
  (`:250`) before calling it (`:255`); unchanged, and a guard there would be dead code.
- `LaunchBindings::setBindings` / `setCommandBindings` have exactly these product callers plus
  `learnNote()` (`src/core/LaunchBindings.cpp:184`, the `session.bind_learn` gesture). It has the same
  shape, but it is a different command with its own gesture contract and is listed under Other
  findings instead of being changed here.

## No collateral damage

- The stored format is untouched: `launcher/bindings` and `midi/commandbindings` keep their shape, and
  an existing config is only not rewritten when it already holds exactly the requested list.
- Nothing new rejects a caller: the guard only skips a write whose result equals what is stored.
- Old projects and configs load as before (only these two command handlers changed, and no save/load
  code was touched). Behaviour outside an identical re-bind is unchanged: a different action, a
  different channel, a different target or a launcher rewrite still writes and still records one step
  (proved by the untouched cases in `MidiCommandBindingsTest`, `MidiWorkflowBindingsTest`,
  `RecordingPassTest`, `MidiCommandBindingsGuiTest`, `MidiWorkflowBindingsGuiTest`, `ControlSessionLaunch`,
  all passing in `test-10-family-final.log`).

## Other findings (not fixed here)

- `learnNote()` (`src/core/LaunchBindings.cpp:184`, `session.bind_learn`) records its undo step
  unconditionally too (`:214`). Re-learning the binding a note already has therefore leaves the same
  empty step. Same class of defect, different command/gesture; out of this finding's scope.
- This build tree cannot run the LADSPA-dependent tests: `build/plugins/LadspaEffect/` holds no
  `libladspaeffect.so`, and no `LadspaEffect` target exists in the configuration. Pre-existing, not
  caused by this change.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `test-8-reverted-red.log`
  `TEST_EXIT=8` (both new cases `FAIL!`, depth 2 where 1 is expected); `test-9-reapplied-green.log`
  `TEST_EXIT=0` (both `PASS`, 14 passed, 0 failed). The revert/reapply commands are steps 5-9 above,
  each with its exit code.
- **The test is deterministic - no wall-clock timing, sleeps or races.** It reads the engine's own undo
  depth through the product (`control.undo_depth`; `boundsReport()`, `src/core/ControlCommandsUndo.cpp`)
  before and after each bind and then undoes once. There is no timer, no `qWait`, no thread and no
  injected clock; the two MIDI cases drive the binding store through the registry on the test thread,
  and the undo is a synchronous journal pop.
- **The fix is at the cause and complete; every caller and sibling was checked.** See "Callers and
  siblings checked": `storeBindings` (the reported store) and `storeBothBindings` (the two-store edit
  `bindCommand` makes) both guard "nothing changes"; `storeCommandBindings` cannot receive an unchanged
  array because `unbindCommand` refuses that first, and `unbind` likewise. The one remaining path with
  the same shape (`learnNote`, a different command) is named under Other findings rather than silently
  changed.
- **No collateral damage; no limit or check hits another caller.** The guard compares the array it is
  about to write with the array that is already stored, so it can only skip an identical write; it
  rejects no caller that legitimately changes anything. No limit was added, no format changed, and the
  whole binding test family passes (`test-10-family-final.log`, 11/11).
- **Sibling commands in the changed file.** `session.bind` and `session.bind_command` are both fixed;
  `session.unbind` and `session.unbind_command` already answer `not_found` for a removal that changes
  nothing, so they cannot leave an empty step, and `session.bindings_connect`, `session.bind_learn`,
  `session.bindings` and `session.command_bindings` write nothing themselves (the learned note writes,
  see Other findings). The `workflow.*` ids the submit check lists are the group the file
  *names*, not verbs it implements: only `workflow.list` appears in this file, as a read
  (`:84`, `:109`, `:287`, `:294-295`), and `workflow.run` only inside `session.bind_command`'s description
  text. Checked one by one: `workflow.list` (read for the readback and for resolving a name - unchanged),
  `workflow.run` (dispatched by `LaunchBindings::runWorkflow`, `src/core/LaunchBindings.cpp:145` - unchanged),
  and `workflow.record_start`, `workflow.record_stop`, `workflow.resume`, `workflow.save`,
  `workflow.set_scope`, `workflow.remove`, `workflow.status` and `midi.clients_list` are implemented in
  their own files and are not referenced by anything this change touches. A *binding* that targets a
  workflow is stored by the same `storeBothBindings` call as one that targets a command, so it gains the
  same guard; the workflow commands themselves do not go through it.
- **Realtime.** No audio-path function was touched (`src/core/ControlCommandsLaunchBindings.cpp` is a
  registry command handler on the UI thread); no allocation, lock, wait, I/O or logging was added on the
  audio thread, and the MIDI-thread `decode()` path is untouched.
- **Undo and commands.** One binding edit is still exactly one step, with the existing
  `TrueInverse` class (`src/core/ControlReversibilityTableDevices.cpp:89` for `session.bind`, `:97` for
  `session.bind_command`); no command was added, so `commands_snapshot.json` and its canary are
  unchanged.
- **Portability.** The change uses `QJsonArray::operator==`, available since Qt 5.10 and in Qt 6, and
  no platform API; the complexity and file-length gates stay PASS (`gates-1.log`).

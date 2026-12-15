FIXED

Cluster `new-p23-6`, BUG 9: "session.bind records an undo step for an identical binding". Round 2; the
QA commit `08a41256ec` on this branch is superseded by a cause-level fix, not by a special case.

## Verdict: REAL, measured (round 1) and corrected (round 2)

`storeBindings()` (`src/core/ControlCommandsLaunchBindings.cpp:351`) read the store into `before`, then
called `LaunchBindings::setBindings(next)` and `control::addUndoStep(...)` unconditionally. `bind()`
(`:375`) rebuilt `next` as "the stored bindings without this note/channel, plus the new binding", so
binding the same note to the same action again wrote a list equal to the stored one - and recorded a
second, empty undo step. `session.bind` declares no coalescing target
(`src/core/ControlReversibilityTableDevices.cpp:89` passes a null `coalesceTarget`), so the two calls
were two journal steps: one `control.undo` put back exactly what was already there.

Round 1 fixed the exact-equality case (`next == before`) but built `next` by REMOVE + APPEND, so a repeat
of a binding that was NOT last produced a reordered array: unequal, therefore a real step and a needless
reorder. The reviewer's blocking entry. The QA commit patched around that with a membership test
(`before.size() == command.size() && before.contains(command.last())` in `storeBothBindings`, and the
same shape in `bind()`), which skips the step but leaves the store order to the remove+append path for
every other edit, and answers with `before` rather than the list the handler built.

## The fix (cause level)

- `withBindingInPlace()` (`:129`): the FIRST entry the slot predicate names is replaced WHERE IT STANDS,
  later duplicates of that slot are dropped, and a list with no such entry gets the binding appended. One
  helper serves both stores; `sameCommandTrigger()` (`:152`) is the trigger predicate, factored out of
  `commandBindingsWithout()` (`:163`, still used by `session.unbind_command`).
- `bind()` `:375` writes through it, then `storeBindings()`'s exact `next == before` guard (`:357`) is the
  whole no-op rule: an unchanged repeat writes nothing and records no step, and a changed re-bind keeps
  the binding's place.
- `bindCommand()` `:251` writes the command store through it (`:274`) and `storeBothBindings()` (`:236`)
  compares the arrays exactly again (`:240`): the QA membership test and its `before` reply are gone.

So "the same binding again" is not a special case any more: the store is written in place, which is what
makes the identity check exact, order truly preserved, and duplicate triggers still collapsed.

## Evidence - commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-6.r2/logs`)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target MidiCommandBindingsTest -j4` (RED: new cases added, product still HEAD) | 0 | `build-2.log` |
| 2 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' -V` | 8 | `test-2-red.log` - the four new cases `FAIL!`, `Totals: 16 passed, 4 failed` |
| 3 | `cmake --build build --target MidiCommandBindingsTest zene -j4` (GREEN, before the split) | 0 | `build-4-green.log` |
| 4 | `cd build/tests && ctest -R '^MidiCommandBindingsTest$' -V` | 0 | `test-4-green.log` - `Totals: 20 passed, 0 failed` |
| 5 | `git diff -- src/core/ControlCommandsLaunchBindings.cpp > .../logs/fix.patch` | 0 | `fix.patch` (110 lines) |
| 6 | `git apply -R .../logs/fix.patch` (4b: product fix reverted, tests kept) | 0 | `git status`: only the test files modified |
| 7 | `cmake --build build --target MidiBindingUndoTest MidiCommandBindingsTest -j4` | 0 | `build-12-reverted.log` (`BUILD_EXIT=0`) |
| 8 | `cd build/tests && ctest -R '^Midi(BindingUndo|CommandBindings)Test$' -V` | 8 | `test-13-reverted-red.log` (`TEST_EXIT=8`): the four cases in `MidiBindingUndoTest` `FAIL!`, `Totals: 2 passed, 4 failed` |
| 9 | `git apply .../logs/fix.patch` (4b: fix restored) | 0 | `git status`: product file modified again |
| 10 | `cmake --build build --target MidiBindingUndoTest MidiCommandBindingsTest zene -j4` | 0 | `build-13-reapplied.log` (`BUILD_EXIT=0`) |
| 11 | `cd build/tests && ctest -R '^Midi(BindingUndo|CommandBindings)Test$' -V` | 0 | `test-14-reapplied-green.log` (`TEST_EXIT=0`): all four `PASS`, `Totals: 6 passed` + `16 passed` |
| 12 | `cd build/tests && ctest -R 'MidiBindingUndo\|MidiCommandBindings\|MidiWorkflowBindings\|RecordingPass\|ControlSessionLaunch\|CollabPolicy\|UndoBounds\|ReversibilityUndoTest\|ReversibilityContractTest\|ControlArmReversibilityTest\|PerformView' --output-on-failure` | 0 | `test-15-family.log` - `100% tests passed out of 13` |
| 13 | `python3 .../qwen/feature_check.py <worktree>` | 0 | `gates-2.log` - `RESULT: PASS`, all eight rows PASS |

Steps 7/8 and 10/11 are step 4b: with the product change reverted the regression tests fail (exit 8);
restored, they pass (exit 0). Both builds ran to completion this time (the round-1 review noted a
negative-control build that was killed at the shared build guard; `build-12-reverted.log` and
`build-13-reapplied.log` each end in `BUILD_EXIT=0`).

The split (below) happened between the first green (4) and the 4b proof, so 8 and 11 are the runs the
manifest names: they were made on the final tree.

## The split: one companion test file, registered

The QA commit pushed `tests/src/core/MidiCommandBindingsTest.cpp` to 529 CODE lines (the file-length gate
counts code, not comments) - over the 500 ratchet, which failed the gate (`FAIL file-length NEW: new file
over 500 lines ... (529)` in `gates-1.log`). The repo's documented remedy is a registered companion file,
so the four store cases now live in `tests/src/core/MidiBindingUndoTest.cpp` (177 lines, own `QTEST_MAIN`),
and the dispatch cases stay where they were. An earlier attempt put the cases in the main file and had
`cleanup()` empty the stores before undoing its steps, which let a failed case's `before` list reappear
after the reset and made `theLaunchersBindingsStillWork` start dirty (`test-3-red.log`:
`bindings().size() 4, expected 1`); `cleanup()` now undoes FIRST and empties after (`MidiCommandBindingsTest.cpp`),
which is what makes one case's state unable to leak into the next.

Registration, same commit: `tests/CMakeLists.txt` (the `LMMS_TESTS` entry, ctest number 304),
`tests/fork-sources.txt`, and `tests/all-sources.txt` at the position the manifest's own recipe derives
(`bash tests/all-sources-reproduce.sh` printed `REPRODUCES`, EXIT=0, `all-sources-2.log`; the
same manifest is re-checked as the gate's `all-sources-reproduce PASS` row in `gates-2.log`).

## Callers and siblings checked

- `bind()` `:375` -> `storeBindings` `:349`: the reported path; the in-place write plus the exact guard is
  the fix.
- `unbind()` `:391` -> `storeBindings`: already refuses a removal that changes nothing
  (`remaining.size() == bindings().size()`, `:396`) before calling, so it never reaches the guard with an
  equal list; `without()` is still what it uses.
- `bindCommand()` `:251` -> `storeBothBindings` `:236`: the other path into the same two stores (a note
  binding also rewrites the launcher's list); in place, exact guard.
- `unbindCommand()` `:279` -> `storeCommandBindings` `:193`: refuses a no-op (`:285`) before calling, so a
  guard inside `storeCommandBindings` would be unreachable - it is left as it is.
- `LaunchBindings::setBindings` / `setCommandBindings`: those four command paths plus `learnNote()`
  (`src/core/LaunchBindings.cpp:184`, the `session.bind_learn` gesture), which is a different command and
  is listed under Other findings instead of being changed here.
- The list *shape* is unchanged (same keys, same config sections); only the position of a replaced entry
  is now stable, which is what the review asked for.

## No collateral damage

- An unchanged repeat writes nothing and records nothing; a changed re-bind writes one entry in place and
  records exactly one step (`test-14-reapplied-green.log`).
- Removal of a conflicting launcher binding by `session.bind_command` is untouched (same filter loop,
  `:267-272`), and duplicate triggers still collapse (`aDuplicateCommandTriggerCollapsesOnAReBind`,
  `aDuplicateLauncherBindingCollapsesOnAReBind`).
- The stored format is untouched, so an existing config is read exactly as before; the whole binding family
  passes: `MidiCommandBindingsTest` (16), `MidiBindingUndoTest` (6), `MidiWorkflowBindingsTest`,
  `RecordingPassTest`, `MidiCommandBindingsGuiTest`, `MidiWorkflowBindingsGuiTest`, `PerformViewTest`,
  `CollabPolicyTest`, `Reversibility*`, `UndoBoundsTest`, `ControlSessionLaunch` - 13/13 in
  `test-15-family.log`.
- Nothing new on the audio thread: the change is inside two UI-thread command handlers and a list helper;
  no allocation, lock, wait, I/O or log was added to a process/render path, and the MIDI-thread `decode()`
  is untouched.
- Undo stays one honest step per edit; no control command was added (the `ControlCommandsSnapshot` canary
  is unchanged).

## Other findings (not fixed here)

- `learnNote()` (`src/core/LaunchBindings.cpp:184`, `session.bind_learn`) still records its undo step
  unconditionally (`:214`) and still writes its list by remove + append, so re-learning the binding a note
  already has leaves the same empty step. Same class of defect, different command and gesture.
- This build tree cannot run the LADSPA-dependent tests: `build/plugins/LadspaEffect/` holds no
  `libladspaeffect.so` and the configuration has no `LadspaEffect` target, so
  `ReversibilityUndoDeviceTest` and `ControlReversibilityTranscript` fail on
  `the LADSPA host plugin 'ladspaeffect' is not in this build` (pre-existing, unrelated to this change).
- `build/tests/Testing/` was ctest's own output directory inside the git-ignored build tree, left over
  from earlier runs; it has been deleted in this session, and the repository has no untracked files
  (`git status --porcelain --untracked-files=all` is empty).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-13-reverted-red.log` `TEST_EXIT=8`, `MidiBindingUndoTest` `Totals: 2 passed, 4 failed` (the four
  cases FAIL on the order/duplicate assertions). Restored: `test-14-reapplied-green.log` `TEST_EXIT=0`,
  all four `PASS`. Revert/reapply commands and their exit codes are steps 5-9 above.
- **The test is deterministic - no wall-clock timing, sleeps or races.** Every case reads the engine's own
  undo depth through the product (`control.undo_depth`) and the stores, before and after a command; there
  is no timer, `qWait`, thread or injected clock, and the commands run synchronously through
  `ControlRegistry::invoke` on the test thread. State isolation is explicit: `cleanup()` undoes the steps
  first and empties the stores after.
- **The fix is at the cause and complete; every caller and sibling was checked.** The cause was the
  remove+append shape of `bind()`/`bindCommand()`; both now write in place through one helper, so the exact
  array comparison is the whole no-op rule for `session.bind` (`storeBindings`) and `session.bind_command`
  (`storeBothBindings`). `unbind` and `unbind_command` already refuse a no-op before their store helpers,
  which is why those helpers have no guard (a guard there would be unreachable). The remaining path with
  the same shape (`learnNote`, a different command) is named under Other findings rather than changed.
- **No collateral damage; no limit or check hits another caller.** The guard compares the list it is about
  to write with the stored one, so it can only skip an identical write; the in-place write changes only the
  POSITION a replaced entry keeps, never which entries exist. No format, key or config section changed, old
  configs load as before, and the family run is 13/13 green (`test-15-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The behaviour was reproduced on the branch's own code
  (`test-2-red.log`, and before it round 1's `undoDepth 2 / expected 1`), so the verdict is FIXED.
- **Sibling commands in the changed file.** `session.bind` and `session.bind_command` are the two writers of
  the store and both are fixed; `session.unbind` and `session.unbind_command` already answer `not_found` for
  a removal that changes nothing; `session.bindings_connect`, `session.bindings`, `session.command_bindings`
  and `session.bind_learn` do not write the store from this file (`session.bind_learn` is the Other
  finding). The `workflow.*` ids the submit check lists are the group this file *names*, not verbs it
  implements: only `workflow.list` appears here, as a read (`:84`, `:109`, `:322`, `:329-330`), and
  `workflow.run` only inside `session.bind_command`'s description text. `workflow.record_start`,
  `workflow.record_stop`, `workflow.resume`, `workflow.save`, `workflow.set_scope`, `workflow.remove`,
  `workflow.status` and `midi.clients_list` live in their own files and go through no code this change
  touches; a binding that TARGETS a workflow is stored by the same `storeBothBindings` call as one that
  targets a command, so it gains the same in-place rule.
- **Portability and gates.** `QJsonArray::operator==` (Qt 5.10+ and Qt 6) and a plain template helper, no
  platform API, no Qt-6-only call; the complexity gate reports no new item in these files and both test files are under 500 code lines -
  `gates-2.log` is `RESULT: PASS` on all eight rows.

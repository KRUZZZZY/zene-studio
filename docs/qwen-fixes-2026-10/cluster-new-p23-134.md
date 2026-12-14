FIXED

# Cluster new-p23-134: `LaunchBindings` learnNote treats a missing key as key 0

`learnNote()` pruned the launcher store with `old.value("key").toInt() == note.key`. `QJsonValue::toInt()` defaults to
`0` (Qt 6 docs, <https://doc.qt.io/qt-6/qjsonvalue.html#toInt>: `int QJsonValue::toInt(int defaultValue = 0) const`,
"if type() is not Double or the value is not a whole number, the defaultValue will be returned"), so a stored binding
with no `"key"` compared equal to MIDI note 0 and was deleted when the user learned note 0. The same function prunes the
command store (`midi/commandbindings`) the same way, and two sibling functions in `session.bind*` read a stored key the
same way. The verdict is REAL: at the base (`8e48d6bd35`) the code is

- `src/core/LaunchBindings.cpp:193` - launcher store: `old.value(QStringLiteral("key")).toInt() == note.key`
- `src/core/LaunchBindings.cpp:206` - command store: `old.value(QStringLiteral("key")).toInt() == note.key`
- `src/core/ControlCommandsLaunchBindings.cpp:217` - `bindCommand`'s launcher prune: `old.value(...).toInt() == trigger.value(...).toInt()`
- `src/core/ControlCommandsLaunchBindings.cpp:319` - `without()` (used by `session.bind` and `session.unbind`): `binding.value(...).toInt() != key`

The intended contract is already written in the same file: the three readers on the dispatch side refuse a binding that
has no key by reading it as `-1`, which no note key (0..127) equals - `bindingFor` (`LaunchBindings.cpp:71`),
`commandMatch` (`:105`) and `commandBindingsWithout` (`ControlCommandsLaunchBindings.cpp:132`). A keyless entry binds
nothing, so it can never fire and must not be treated as note 0 when something else is removed.

The finding's suggested spelling, `toInt(&ok)`, does not exist: `QJsonValue` has no `toInt(bool*)` overload in Qt 5 or
Qt 6 (the doc signature above). The codebase's existing spelling for "no key" is the `-1` default, which is what the fix
uses, so the rule is identical everywhere and stays portable to the Qt 5.15 hosted builds (no `toInteger`, which is
Qt 6-only and is covered by `tests/Qt5QJsonValueIntegerCheck.py`).

## The fix

Same value, one rule: a stored binding's key is read with `toInt(-1)`.

- `src/core/LaunchBindings.cpp:195` (launcher store prune in `learnNote`) and `:208` (command store prune) - the two
  sites the finding names.
- `src/core/ControlCommandsLaunchBindings.cpp:219` (`bind_command`'s launcher prune) and `:322` (`without()`, the prune
  `session.bind` and `session.unbind` share). These are the same defect on the sibling path into the two stores; leaving
  them would mean `session.unbind {key:0}` still deleted an unrelated keyless entry while learn no longer did.
- Read sites that already used `-1` are unchanged: `LaunchBindings.cpp:71`, `:105`, `ControlCommandsLaunchBindings.cpp:132`.
- Command *arguments* are untouched: `triggerOf` (`ControlCommandsLaunchBindings.cpp:152`) and `bind`/`unbind`
  (`:332`, `:343`) read `args`, whose `key` the registered schema makes required (`ControlCommandsLaunchBindings.cpp:404`),
  so a missing key cannot reach them.
- No header changed; no new function, no new command, no new file. Only the four comparisons above changed semantics.

### Test matrix

| Path | What it drives | Where |
|---|---|---|
| normal | learning note 0 still takes over the bindings that really are on key 0, channel 0, in **both** stores; one undo restores both | `learningNoteZeroStillReplacesItsOwnBinding` |
| failure (the bug) | a stored binding without `"key"` in both stores survives learning note 0; one undo restores both stores byte-for-byte | `learningNoteZeroLeavesABindingWithoutKeyAlone` |
| empty / exhaustion | `session.unbind` on key 0 with no matching entry answers the typed `NotFound` instead of deleting, and adds no undo step | first half of `keyZeroCommandsLeaveABindingWithoutKeyAlone` |
| reconfiguration | `session.bind` on key 0 keeps the keyless entry; `session.bind_command` on note 0 still removes the real key-0 launcher binding and only it | second half of `keyZeroCommandsLeaveABindingWithoutKeyAlone` |
| audio thread | `learnNote`/`applyNote`/`applyTrigger` are UI-thread (the 15 ms drain); `decode()` on the MIDI thread is not touched. The diff adds no allocation, lock, wait, log or signal - only `-1` instead of `0` in a value already read there | diff below |
| supported platforms | `QJsonValue::toInt(int)` exists in Qt 5.15 and Qt 6 with the same contract; nothing Qt 6-only was added; the test uses `QCOMPARE`/`QVERIFY` only and no `QSKIP` | diff below |

## Regression test

`tests/src/core/MidiCommandBindingsTest.cpp` (existing file for the area, registered as ctest `MidiCommandBindingsTest`),
three new slots after `theContractClassifiesTheNewCommands`:

- `learningNoteZeroLeavesABindingWithoutKeyAlone` (`:542-572`): stores `{channel:0, action:"scene", scene:1}` in
  `launcher/bindings` and `{trigger:"note", channel:0, command:"miditest.count"}` in `midi/commandbindings`, arms
  `session.bind_learn` for stop-all, plays `LaunchNote{0, 0, true}` (MIDI note 0) through
  `LaunchBindings::applyNote()`, then requires both stores to still hold the keyless entry (`:561-566`) and one
  `control.undo` to restore both stores exactly (`:569-571`).
- `learningNoteZeroStillReplacesItsOwnBinding` (`:574-596`): the same edit on real key-0 bindings must still replace them
  in both stores, and one undo puts them back. This is the guard against over-fixing.
- `keyZeroCommandsLeaveABindingWithoutKeyAlone` (`:598-619`): `session.unbind {key:0, channel:0}` answers `NotFound` and
  leaves the keyless entry; `session.bind {key:0}` adds its binding beside it; `session.bind_command` on note 0 takes
  over the key-0 launcher binding and leaves the keyless one.

The test is deterministic. It injects the stores through `LaunchBindings::setBindings()` / `setCommandBindings()`,
applies the callback synchronously with `LaunchBindings::applyNote()` (the UI-thread half the header documents for
tests), and uses the synchronous `control.undo` - no `qWait`, no sleep, no timer, no thread. The file is at 460 code
lines after the change (`file-length-gate.sh` counts 401 before), under the 500-line ratchet.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-134.r1/logs/`. The test runs are from `build/tests`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| baseline build of the test target before any edit | `cmake --build build --target MidiCommandBindingsTest -j4` | `build-1-baseline.log` | 0 |
| baseline run | `ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | `test-0-baseline.log` | 0 (1/1 passed) |
| RED build (test added, product code unmodified) | `cmake --build build --target MidiCommandBindingsTest -j4` | `build-2-red.log` | 0 |
| RED run | `ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | `test-1-red.log` | **8** |
| GREEN build | `cmake --build build --target zene MidiCommandBindingsTest MidiCommandBindingsGuiTest MidiWorkflowBindingsTest RecordingPassTest PerformViewTest -j4` | `build-3-green.log` | 0 |
| GREEN run | `ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | `test-2-green.log` | 0 (1/1 passed) |
| family build (the missing GUI target) | `cmake --build build --target MidiWorkflowBindingsGuiTest -j4` | `build-4-family.log` | 0 |
| family run before that build (5 passed, 1 "Not Run": binary absent) | `ctest -R '^(MidiCommandBindingsTest\|MidiCommandBindingsGuiTest\|MidiWorkflowBindingsTest\|MidiWorkflowBindingsGuiTest\|RecordingPassTest\|PerformViewTest)$' --output-on-failure` | `test-3-family.log` | 8 - see the note below |
| family run | `ctest -R '^(MidiCommandBindingsTest\|MidiCommandBindingsGuiTest\|MidiWorkflowBindingsTest\|MidiWorkflowBindingsGuiTest\|RecordingPassTest\|PerformViewTest)$' --output-on-failure` | `test-4-family.log` | 0 (6/6 passed) |
| 4b patch | `git diff -- src/core/LaunchBindings.cpp src/core/ControlCommandsLaunchBindings.cpp > .../logs/fix.patch` | `fix.patch` (49 lines) | 0 |
| 4b reverse | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-134.r1/logs/fix.patch` | `4b-revert.log` | 0 |
| 4b RED build | `cmake --build build --target zene MidiCommandBindingsTest -j4` | `build-5-reverted.log` | 0 |
| 4b RED run | `ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | `test-5-red-reverted.log` | **8** |
| 4b restore | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-134.r1/logs/fix.patch` | `4b-restore.log` | 0 |
| 4b GREEN build | `cmake --build build --target zene MidiCommandBindingsTest MidiCommandBindingsGuiTest MidiWorkflowBindingsTest MidiWorkflowBindingsGuiTest RecordingPassTest PerformViewTest -j4` | `build-6-restored.log` | 0 |
| 4b GREEN run | `ctest -R '^MidiCommandBindingsTest$' --output-on-failure` | `test-6-green-restored.log` | 0 (1/1 passed) |
| 4b GREEN family | same `ctest -R` family as above | `test-7-family-restored.log` | 0 (6/6 passed) |
| slot-by-slot GREEN run of the binary | `cd build/tests && ./MidiCommandBindingsTest` | `test-8-slots-green.log` | 0 (15 passed, 0 failed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log`, `gates-2-precommit.log` | 0 (8/8 PASS, both runs) |
| completion check before the commit (expected FAILs: nothing committed, no report) | `python3 .../submit_check.py <worktree> new-p23-134` | `submit-check-0-prewrite.log` | 1 |
| completion check at the fix commit `e18f794d1b6f9c14234de7569c9b124601ea0cbb` | `python3 .../submit_check.py <worktree> new-p23-134` | `submit-check-1.log` | 0 (`RESULT: PASS - submit`) |
| completion check at the report commit `ef75d59942a251e63a126d9a5a04a77457e54c65`; the commits after it are report-only and change no product code | `python3 .../submit_check.py <worktree> new-p23-134` | `submit-check-2.log` | 0 (`RESULT: PASS - submit`) |

Failing assertions, RED run without the product change (`test-1-red.log` and `test-5-red-reverted.log` are identical):

```
FAIL!  : MidiCommandBindingsTest::learningNoteZeroLeavesABindingWithoutKeyAlone() Compared values are not the same
   Actual   (LaunchBindings::bindings().size()): 1
   Expected (2)                                : 2
   Loc: [../../tests/src/core/MidiCommandBindingsTest.cpp(561)]
PASS   : MidiCommandBindingsTest::learningNoteZeroStillReplacesItsOwnBinding()
FAIL!  : MidiCommandBindingsTest::keyZeroCommandsLeaveABindingWithoutKeyAlone() '!unbound.ok' returned FALSE. (session.unbind deleted a stored binding that has no key)
   Loc: [../../tests/src/core/MidiCommandBindingsTest.cpp(606)]
Totals: 13 passed, 2 failed, 0 skipped, 0 blacklisted, 1152ms
```

The reverted tree held only `M tests/src/core/MidiCommandBindingsTest.cpp`, so the failing run has no product change in
it (`4b-revert.log`). With the patch restored the binary reports `Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted`
(`test-8-slots-green.log`, run directly from `build/tests`, exit 0), including the three new slots.

One intermediate family run is in the logs and failed for a build reason, not a product one: `test-3-family.log`
(exit 8) ran six tests before `MidiWorkflowBindingsGuiTest` was built in this tree, so ctest reported that target as
"Not Run - Could not find executable". After `build-4-family.log` (exit 0) built it, the same six tests passed
(`test-4-family.log`, exit 0, 6/6).

Gates (`gates-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files") - `RESULT: PASS`,
exit 0. The three changed files (`src/core/LaunchBindings.cpp`, `src/core/ControlCommandsLaunchBindings.cpp`,
`tests/src/core/MidiCommandBindingsTest.cpp`) were already registered in `tests/fork-sources.txt` and
`tests/all-sources.txt`; no list file needed an edit.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** RED:
  `git apply -R .../logs/fix.patch` (exit 0), rebuild `build-5-reverted.log` (exit 0),
  `ctest -R '^MidiCommandBindingsTest$'` -> exit **8** (`test-5-red-reverted.log`, 2 failed: `:561` size 1 vs 2,
  `:606` `!unbound.ok` false). GREEN: `git apply .../logs/fix.patch` (exit 0), rebuild
  `build-6-restored.log` (exit 0), same ctest -> exit **0** (`test-6-green-restored.log`). The earlier uncommitted
  RED/GREEN pair (`test-1-red.log` exit 8, `test-2-green.log` exit 0) shows the same.
- **The test is deterministic.** No wall clock, sleeps or threads: the stores are injected with
  `LaunchBindings::setBindings`/`setCommandBindings`, the edit is applied synchronously by `LaunchBindings::applyNote()`
  (header: "the tests drive it directly"), and undo is the synchronous `control.undo`. No MIDI queue, timer or engine
  render participates.
- **The fix is at the cause and complete.** Every stored-key read was walked (table above): the two sites in
  `learnNote` (`LaunchBindings.cpp:195`, `:208`), `bind_command`'s launcher prune
  (`ControlCommandsLaunchBindings.cpp:219`) and `without()` for `session.bind`/`session.unbind` (`:322`) now use the same
  `toInt(-1)` rule as the three readers that were already right (`LaunchBindings.cpp:71`, `:105`,
  `ControlCommandsLaunchBindings.cpp:132`). The command argument reads (`:152`, `:332`, `:343`) are schema-validated and
  unchanged. `session.bind`, `session.unbind`, `session.bind_learn` and `session.bind_command` are covered by the three
  slots; `session.unbind_command` goes through `commandBindingsWithout`, which already used `-1`.
- **No collateral damage.** The binding stores live in the config file (`launcher/bindings`, `midi/commandbindings`), not
  in a project, so no project or save format is touched. Every binding the product writes carries a whole-number key, and
  `toInt(-1)` returns exactly what `toInt()` returned for those; only an entry **without** a key changes behaviour (it is
  kept instead of deleted), which is the bug. The normal-path slot proves a real key-0 binding is still replaced, and
  that one undo restores both stores. No limit or check was added.
- **Realtime, undo, commands.** `learnNote` runs on the UI thread (the 15 ms drain in `applyTrigger`); `decode()` on the
  MIDI thread is untouched, and the diff adds no allocation, lock, wait, log or signal. `learnNote` still records ONE
  `control::addUndoStep` for both stores, and the test proves one undo puts both back. No control command was added or
  renamed, so the `ControlCommandsSnapshot` canary does not move.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED, and the base code with the `0` defaults is
  quoted above with file:line.
- **Sibling commands in the command file I changed (`workflow.list`, `workflow.record_start`, `workflow.record_stop`,
  `workflow.remove`, `workflow.resume`, `workflow.run`, `workflow.save`, `workflow.set_scope`, `workflow.status`).** None
  of them reads the binding stores: they are registered and handled in `src/gui/ControlCommandsMacros.cpp` (for example
  `workflow.save` at `:140` and `:153`) and work on the workflow library, and a `LaunchBindings` search across `src/`,
  `include/` and `tests/` matches only `src/core/LaunchBindings.cpp`, `src/core/ControlCommandsLaunchBindings.cpp`,
  `include/LaunchBindings.h` and the binding tests. Their only contact with this patch is a binding whose target is
  `workflow`: it is stored in `midi/commandbindings`, pruned by `commandBindingsWithout` (`toInt(-1)` already) and fired by
  `runWorkflow` (`LaunchBindings.cpp:146-150`), all unchanged. `bindCommand`'s launcher prune - one of the four lines this
  patch fixes - runs for a note binding whatever its target, so it now leaves a keyless launcher entry alone for a
  workflow target exactly as it does for a command target. The three new test slots cover this path with a command
  target; no workflow-specific behaviour changed, so no workflow test needed a new expectation.

## Other findings

- Not fixed here, outside the finding: `LaunchBindings::bindings()` and `commandBindings()` re-parse the config JSON on
  every activation (`bindingFor`, `bindingForTrigger`), which allocates on the UI-thread drain. Pre-existing, not touched
  by this fix, and not on the audio thread.
- The finding's suggested `toInt(&ok)` does not exist on `QJsonValue`; this report records the portable spelling
  (`toInt(-1)`) the file already uses, so a future patrol should not re-suggest it.

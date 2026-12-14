FIXED

# Cluster new-p16-27: macro write records labelled with a literal target index 0

## What the finding said, and what the code actually does

The finding reads `macroTargetJson(write.target, 0)` at
`src/core/ControlCommandsRackMacroPair.cpp:68` and guesses that the second
argument is "the writing macro", so both axes' records would be attributed to
macro 0.

That guess is wrong about the field. `macroTargetJson`'s second argument is the
**target's position in its macro's target list**, and the record carries no macro
at all:

- `include/ControlRackSupport.h:64-65` - `//! One macro target as the same
  reports it.` / `QJsonObject macroTargetJson(const RackMacroTarget& target, int index);`
- `src/core/ControlRackSupport.cpp:109-120` - the function inserts `index`,
  `chain`, `effect`, `parameter`, `low`, `high`, `curve`. There is no `macro` key.
- `src/core/ControlRackSupport.cpp:132` - `macroJson` calls it with the loop
  position, `macroTargetJson(macro.targets[i], static_cast<int>(i))`, which is the
  index `rack.macro_target_remove` takes.
- `src/core/ControlCommandsRackMacroPair.cpp:133-138` - each axis of the pair
  reply names its macro (`{"macro": macroId(macro)}`) and appends that macro's
  `writes` under it, so a record is never attributed to another macro. The
  reporter's symptom (a pair record saying "macro 0") cannot occur.

The literal `0` on that line was still wrong, and that is what this lane fixes:
every write record claimed to be the macro's **first** target. A macro with two
bound parameters reported `writes = [{index: 0, Gain}, {index: 0, Panning}]`, so
the second record could not be traced back to the bind that produced it. The
cause is upstream of the record: `RackMacros::apply` knew the loop position but
`RackMacroWrite` did not carry it.

## The fix

- `include/RackMacros.h:96` - `RackMacroWrite` gains
  `int index = 0;` (the target's position in its macro's target list; a skipped
  target leaves a gap, so it is not the write's position in the vector), and
  `apply`'s doc at `:186-187` says so.
- `src/core/RackMacros.cpp:331, 353` - `apply` iterates by position and
  records `write.index = static_cast<int>(i)`. Skip logic (non-finite window,
  unresolvable target) is unchanged.
- `src/core/ControlCommandsRackMacroPair.cpp:68` - `macroTargetJson(write.target,
  write.index)`.

Every construction site of `RackMacroWrite` and every reader were checked.
`RackMacros::apply` is the only place that builds one, and `applyMacroValue`
(`ControlCommandsRackMacroPair.cpp:52-76`) is the only place that reads one, so
`rack.macro_set` (`ControlCommandsRackMacros.cpp:485-502`) and
`rack.macro_set_pair` (`ControlCommandsRackMacroPair.cpp:179-180`) - the two callers
of that one writer - now agree. No persistence changed: `RackMacroWrite` is a
return value, never saved; `RackMacros::saveSettings`/`loadSettings` are
untouched, so old projects load exactly as before.

Realtime: `apply` is control-thread only (`include/RackMacros.h:190-200` and
`docs/RACK-MACROS.md` §2); the change adds one int to a stack object in that
function and nothing to any render path - no allocation, lock, wait or log.
Undo: one step, unchanged; the test drives it.

## Regression test

`tests/src/core/RackMacrosTest.cpp:194-199` declares
`writeRecordsNameTheirOwnTarget`, defined in
`tests/src/core/RackMacrosTestParts2.h:430-517`. It builds filler macro 0, macro 1
with targets `[Gain, Panning]` and macro 2 with target `[Panning]`, drives
`rack.macro_set_pair`, and asserts:

- the `x`/`y` axes name macro-1/macro-2 and their records are grouped there;
- `x.writes[1]` carries `index: 1` (the macro's second target) and
  `x.writes[0]` `index: 0`, with `previous`/`written` still exact;
- `y.writes[0]` carries `index: 0` and wrote after X (`previous -50`, `written 50`);
- one `control.undo` puts both models back (the pair is still one honest step);
- the sibling path `rack.macro_set` on macro 1 also reports `index: 1` for its
  second target;
- the exhaustion path: a macro whose first target cannot resolve (`effect 7`)
  writes one record that names `index: 1` while sitting at vector position 0, and
  `skipped == 1`.

No sleeps, timestamps or platform APIs; the values are exact binary fractions.

## Commands and exits (this session)

Build commands ran from the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-27`
at base `4a2f1a27cf`; ctest commands ran from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-27.r1/logs`.

| Purpose | Exact command (output redirected to the named log) | Exit |
|---|---|---:|
| Build the test before the product change | `cmake --build build --target RackMacrosTest --parallel 4` -> `build-1.log` | 0 |
| RED: new test without the fix | `ctest -R '^RackMacrosTest$' --output-on-failure` -> `test-1-red.log` | 8 |
| Build the fixed product and every target that includes `RackMacros.h` | `cmake --build build --target zene RackMacrosTest RackZonesTest RackZoneRoutingTest RackZoneFeedRunTest RackTest DeviceCopyTest DeviceMovesUndoTest DeviceToolsChainTest DeviceToolsTest UndoHonestyTest UndoHonestyStateTest XyPadPairTest CanvasKeyboardTest EffectDeviceMenuTest ItemListButtonsTest --parallel 4` -> `build-2.log` | 0 |
| GREEN | `ctest -R '^RackMacrosTest$' --output-on-failure` -> `test-2-green.log` | 0 |
| Build after adding the exhaustion case | `cmake --build build --target RackMacrosTest --parallel 4` -> `build-3.log` | 0 |
| GREEN, case counts | `ctest -R '^RackMacrosTest$' --output-on-failure -V` -> `test-3-green-verbose.log` (23 passed, 0 failed, 0 skipped) | 0 |
| Save product-only patch | `git diff -- include/RackMacros.h src/core/RackMacros.cpp src/core/ControlCommandsRackMacroPair.cpp > .../logs/fix.patch` -> `patch-reverse.log` (`DIFF_EXIT=0`) | 0 |
| Reverse the product patch | `git apply -R .../logs/fix.patch` -> `patch-reverse.log` (`REVERSE_EXIT=0`) | 0 |
| Build the reversed product | `cmake --build build --target zene RackMacrosTest --parallel 4` -> `build-4.log` | 0 |
| RED with the product change reversed | `ctest -R '^RackMacrosTest$' --output-on-failure` -> `test-4-red-reversed.log` (same binary source as GREEN; `Actual 0`, `Expected 1`, `RackMacrosTestParts2.h(471)`) | 8 |
| Restore the product patch | `git apply .../logs/fix.patch` -> `patch-restore.log` (`RESTORE_EXIT=0`) | 0 |
| Rebuild the restored product | `cmake --build build --target zene RackMacrosTest --parallel 4` -> `build-5.log` | 0 |
| GREEN after restore | `ctest -R '^RackMacrosTest$' --output-on-failure` -> `test-5-green-restored.log` | 0 |
| The `ctest -R` family (15 tests, every rebuilt target) | `ctest -R '^(RackMacrosTest\|RackZonesTest\|RackZoneRoutingTest\|RackZoneFeedRunTest\|RackTest\|UndoHonestyTest\|UndoHonestyStateTest\|XyPadPairTest\|CanvasKeyboardTest\|EffectDeviceMenuTest\|ItemListButtonsTest\|DeviceCopyTest\|DeviceMovesUndoTest\|DeviceToolsChainTest\|DeviceToolsTest)$' --output-on-failure` -> `test-6-family.log` (15/15 passed) | 0 |
| Command and reversibility canaries | `ctest -R '^(ControlCommandsSnapshot\|ControlReversibilityTranscript)$' --output-on-failure` -> `test-7-canaries.log` (2/2 passed) | 0 |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `gate-1-feature-check.log` | 0 |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-27` -> `gate-2-submit-check.log`, re-run on the final tree as `gate-4-submit-check-final.log` (`RESULT: PASS - submit`) | 0 |

One wrong turn recorded for honesty: `cmake --build build --target
ControlCommandsSnapshot --parallel 4` exited 2 (`build-6.log`, `No rule to make
target 'ControlCommandsSnapshot'`). That test is a python script registered by
ctest, not a CMake target, so it was run through ctest above.

Gate table (`gate-1-feature-check.log`):

```
feature-check kads-new-p16-27 (base 4a2f1a27c, 5 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Test matrix

| Path | Test | What it proves |
|---|---|---|
| normal: pair | `writeRecordsNameTheirOwnTarget` | macro-1's second target is reported as `index: 1`, the first as 0; macro-2's record sits under `y` with index 0; `previous`/`written` unchanged |
| normal: sibling | same test (second half) | `rack.macro_set`, the other caller of `applyMacroValue`, reports the same index |
| failure / refusal | existing `theSurfaceRefusesWhatCannotExist`, `UndoHonestyTest` (both in the family run) | a pair naming one macro twice or a non-finite value is still refused whole before anything is written; untouched |
| exhaustion / skip | same test (third part) | a dead target leaves a gap: the one record names `index: 1`, not its vector position 0, and `skipped == 1` |
| reconfiguration | existing `removingAChainReindexesTheMacroTargets`, `aNoOpMacroPairDoesNotConsumeUndo`, `aNoOpSharedParameterMacroPairDoesNotConsumeUndo` (family run) | macro-list renumbering and pair coalescing/undo are unchanged; the field is a per-macro target position, so a macro renumber cannot affect it |
| undo | same test | one `control.undo` restores both macros' scalars and both models |
| audio thread | `configuringMacrosAndZonesLeavesTheAudioPathAllocatingNothing` (family run) | the change is in a control-thread function; no allocation reaches the render path |
| supported platforms | whole test | no Qt-6-only API, no POSIX API, no wall-clock timing; plain `std::size_t` loop and `QJsonObject` reads |

## Self-check

Answers to the six ASK items `submit_check.py` printed (`gate-2-submit-check.log`,
`RESULT: PASS - submit`, `EXIT=0`):

- **The regression test fails with the product change reverted and passes with it
  (exit codes).** Product-only patch `logs/fix.patch` (three files, tests excluded)
  reversed with `git apply -R` (`REVERSE_EXIT=0`), rebuilt (`build-4.log`,
  `EXIT=0`), ran `ctest -R '^RackMacrosTest$'` -> `test-4-red-reversed.log`,
  `EXIT=8`: `FAIL! RackMacrosTest::writeRecordsNameTheirOwnTarget ... Actual
  (secondX...index): 0, Expected: 1, Loc: RackMacrosTestParts2.h(471)`. Restored
  with `git apply` (`RESTORE_EXIT=0`), rebuilt (`build-5.log`, `EXIT=0`), same
  command -> `test-5-green-restored.log`, `EXIT=0`. The unchanged suite also shows
  it: the pre-fix run had `22 passed, 1 failed` (`test-1-red.log`), the post-fix
  run `23 passed, 0 failed, 0 skipped` (`test-3-green-verbose.log`).
- **The test is deterministic.** It uses injected values only: fixed macro values
  `0.25/0.5/0.75`, the fixture's exact `0..100` and `-100..100` models, and exact
  binary fractions (`25`, `-50`, `50`). No `QTest::qWait`, no `QElapsedTimer`, no
  timestamps, no threads; the only seam is `control.undo` through
  `REV_UNDO_OR_FAIL()` after each command (a synchronous registry call), and the
  dead target is a fixed `effect = 7` that the fixture never creates. `0 skipped`
  in the verbose run confirms no case silently declined to run.
- **The fix is at the cause and complete.** `RackMacros::apply`
  (`src/core/RackMacros.cpp:331-353`) is the only constructor of `RackMacroWrite`;
  `applyMacroValue` (`src/core/ControlCommandsRackMacroPair.cpp:52-76`) is its only
  reader, and both of its callers - `rack.macro_set`
  (`ControlCommandsRackMacros.cpp:485`) and `rack.macro_set_pair`
  (`ControlCommandsRackMacroPair.cpp:179-180`) - now report the true index; the test
  drives both. Every other `macroTargetJson` caller already passed a target index:
  `macroJson` (`src/core/ControlRackSupport.cpp:132`), `rack.macro_target_add` and
  `rack.macro_target_remove` (`ControlCommandsRackMacros.cpp:337, 417, 421`).
- **No collateral damage.** Nothing persisted changed: `RackMacroWrite` is a
  return value, never saved, and `RackMacros::saveSettings`/`loadSettings` are
  untouched, so old projects load exactly as before (the loader's own tests
  `aProjectLoadedMacroIsValidated` and `removingAChainReindexesTheMacroTargets`
  pass in the family run). No limit or check was added, so no caller can be
  rejected by one. The reply grows no key and loses none: `index` existed and was
  simply always 0.
- **ALREADY-FIXED / FALSE-POSITIVE citation.** Not applicable: the verdict is
  FIXED. The part of the finding that was wrong (that the second argument is the
  writing macro) is cited in the first section: `include/ControlRackSupport.h:64-65`,
  `src/core/ControlRackSupport.cpp:109-120, 132`,
  `src/core/ControlCommandsRackMacroPair.cpp:133-138`.
- **Sibling commands in the changed command files.** The sibling list is the
  `rack.*` group. `rack.macro_set` and `rack.macro_set_pair` are the two callers of
  the changed writer and both are fixed and tested. `rack.get_state`
  (`macroJson`) and `rack.macro_target_add` / `rack.macro_target_remove` already
  reported each target's own list index, which is exactly the field now filled
  in; `rack.macro_add` and `rack.macro_remove` report a whole macro through
  `macroJson` and never build a write record. `rack.add_chain`, `rack.remove_chain`
  (which calls `RackMacros::reindexChains` and only drops or shifts targets) and
  the layer family in `src/core/ControlCommandsRackLayers.cpp` (`rack.layer_add`,
  `rack.layer_remove`, `rack.layer_set`, `rack.layers`, `rack.layer_zone_add`,
  `rack.layer_zone_remove`, `rack.layer_zone_set`) never call `macroTargetJson` or
  `applyMacroValue` - the only callers of either are the four sites named above -
  so none of them is affected; `ControlCommandsSnapshot` passes unchanged
  (`test-7-canaries.log`), which shows no id, schema or description moved.

## Other findings

- The reporter's premise ("the second argument is the writing macro") is the one
  wrong statement in the finding; the pair reply never named a macro inside a
  write record. The `index` field was the part that was actually wrong.

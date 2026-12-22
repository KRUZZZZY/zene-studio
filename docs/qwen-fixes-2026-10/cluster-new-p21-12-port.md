FIXED

# cluster new-p21-12-port: comp.select_group bypasses range validation

## Verdict: REAL

`comp.select` (`src/core/ControlCommandsCompEdits.cpp:148-158`, base) validates its
`[begin, end)` with its file-local `checkRange()` (base `ControlCommandsCompEdits.cpp:85-99`:
`begin < 0` or `end <= begin` -> `InvalidArgs`, I4 "rejected rather than guessed at") before
touching any track. `comp.select_group` (`src/core/ControlCommandsCompGroup.cpp:219-239`, base)
had no such validation: it read `begin`/`end` and went straight to the per-track loop, where
`TakeLaneModel::canSelect()` (`src/core/TakeLane.cpp:378`: `beginTick < 0 || endTick <= beginTick`
-> false) folded the invalid range into a `Refused` error blaming the lane's span budget
("a lane supports at most %5 spans", `ControlCommandsCompGroup.cpp:235`). The registry schema
cannot catch it: `validateArgs` (`src/core/ControlRegistry.cpp:255-259`) checks each tick
independently (`tickProperty()` = 0..0x7fffffff, `ControlVocabulary.cpp:117-120`; `checkRange`
in `ControlSchema.cpp:84-100` is per-value min/max only), so `end <= begin` with both ticks in
range reaches the handler.

Observed (new test, RED `test-1.log` EXIT=8): `comp.select_group {begin:192, end:192}` on two
two-take tracks answered errorKind 5 (`Refused`) where `comp.select` answers 3 (`InvalidArgs`).
Nothing was written in either version (`canSelect` also gates the write), so the defect is the
typed contract and the misleading reason, not data loss: a caller checking for `invalid_args`
sees a refusal, and the message points at the span budget instead of the range.

## Fix

The range rule is shared so the two handlers cannot drift again (this is the cause: the rule
lived file-locally in one sibling and the other sibling never called it):

- `include/ControlCompSupport.h:75-79` + `src/core/ControlCompSupport.cpp:86-99`: new shared
  `checkCompRange(begin, end, reason)` with the exact former `checkRange` semantics and messages.
- `src/core/ControlCommandsCompEdits.cpp`: file-local `checkRange` removed; `comp.select` and
  `comp.rebuild` call `checkCompRange` (messages byte-identical: they used the same
  `'begin'/'end'` literals).
- `src/core/ControlCommandsCompGroup.cpp:228-234` (`selectGroup`): `checkCompRange` after
  resolving tracks, before the per-track loop; failure -> `InvalidArgs`. No composite moves, no
  checkpoint, no undo step for an invalid range (the loop's `canSelect` gate is unchanged for
  valid ranges). `include/ControlCompSupport.h` is already in `tests/fork-sources.txt`;
  no new product file, no command added, no schema change.

Siblings checked: `comp.move_edge` validates its own `to` range (`ControlCommandsCompGroup.cpp:162-165`,
`InvalidArgs`), `comp.rebuild` already used `checkRange` (now the shared one, same behaviour),
`comp.split_passes` derives its range from the loop (no caller range). GUI caller
(`ShellCommandMenus.cpp:280`) passes no begin/end of its own beyond the command form's, so it
gains the typed refusal unchanged.

Sibling commands (`submit_check.py` ASK row, each read this session): `comp.assign` takes a clip
+ lane, no range (`ControlCommandsComp.cpp:283-351`, its own `lane < 0` check at :316) - unaffected.
`comp.audition` takes track + optional lane, no range (`ControlCommandsCompEdits.cpp`) - unaffected.
`comp.cycle` derives its range from the segment at a tick and gate-checks it with `canSelect`
(`ControlCommandsRecordingPass.cpp:113-140`); a segment's own range is well-formed by
construction - unaffected. `comp.get_state` is read-only - unaffected. The lane-admin trio
`comp.lane_add` / `comp.lane_list` / `comp.lane_remove` (`ControlCommandsComp.cpp`) take no tick
range - unaffected. `comp.move_edge` (own `InvalidArgs` range check, above), `comp.play_all_takes`
(boolean only) and `comp.take_select` (group + lane via `canSelectTake`, no caller range,
`ControlCommandsCompGroup.cpp:346-359`) - unaffected. `comp.rebuild` shares the range rule and now
calls the same shared `checkCompRange` with identical messages - consistent by construction.
`comp.select` likewise migrated to the shared helper, messages byte-identical - consistent.
`comp.select_group` is the fixed handler. `comp.split_passes` derives its range from the loop -
unaffected.

## Regression test

`RecordToolsTest::aGroupedChoiceRefusesAnInvalidRange`
(`tests/src/core/RecordToolsTestParts1.h:160-185`, declared `tests/src/core/RecordToolsTest.cpp:143-147`):
two `twoTakeTrack()`s; `[192,192)`, `[384,192)`, `[192,0)` must each answer `InvalidArgs` with
both composites at 2 segments and the undo depth unchanged; then the valid `[0,384)` lane-1
choice still composites both tracks and undoes in one step. Deterministic: commands only, no
timing/sleeps/races. Realtime: none involved (validation runs on the control thread before any
track write; no audio-thread code touched). Undo: an invalid range records nothing; a valid one
keeps the existing one-step journal merge.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-12-port.r2/logs`

| Step | Command | EXIT | Log / result |
|---|---|---|---|
| Build test (RED) | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-1.log` |
| Test RED | `cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure` | 8 | `test-1.log`: `aGroupedChoiceRefusesAnInvalidRange` FAIL, Actual 5 vs Expected 3 |
| Build GREEN | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-2.log` |
| Test GREEN | `cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure` | 0 | `test-2.log`: passed |
| 4b: save patch | `git diff -- <4 product files> > logs/fix.patch` | 0 | 112 lines |
| 4b: reverse | `git apply -R logs/fix.patch` | 0 | |
| 4b: rebuild | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-3.log` |
| 4b: test must FAIL | `cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure` | 8 | `test-3.log` |
| 4b: re-apply | `git apply logs/fix.patch` | 0 | |
| 4b: rebuild family | `cmake --build build --target zene RecordToolsTest TakeLaneCompTest TakeLaneTest -j4` | 0 | `build-4.log` |
| 4b: test must PASS | `cd build/tests && ctest -R '^(RecordToolsTest\|TakeLaneCompTest\|TakeLaneTest)$' --output-on-failure` | 0 | `test-4.log`: 3 passed |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | `gates-1.log`: PASS all 8 rows |

## Self-check

- Regression fails without the fix, passes with it: EXIT 8 (`test-1.log`, `test-3.log`) vs 0
  (`test-2.log`, `test-4.log`); procedure 4b done with the patch above.
- Deterministic: injected integer args through the real registry; no clock, sleep or thread.
  No skip added anywhere.
- Fix at the cause, siblings checked: shared `checkCompRange` in `ControlCompSupport.{h,cpp}`;
  both `CompEdits` callers migrated, `selectGroup` now validates; `move_edge`/`rebuild`/
  `split_passes` inspected (above). Header rebuilt in every including target (`zene` +
  all three test binaries built).
- No collateral damage: valid ranges take the identical path (the new test's valid-range half
  and the whole `TakeLaneCompTest`/`TakeLaneTest`/`RecordToolsTest` families pass untouched);
  no limit added, no command/schema/save-format change, old projects unaffected (validation is
  on the command path only, nothing persisted changes shape).
- Undo/realtime/commands: invalid range records no step; valid range unchanged (one merged
  step); no new control command (snapshot canary untouched); nothing on the audio thread.
- Verdict REAL, on base code cited above; not ALREADY-FIXED (RED run on this branch) and not
  FALSE-POSITIVE (contract is `comp.select`'s own `checkRange` + I4, stated at
  `ControlCommandsCompEdits.cpp:81-84` base).
- Gates: `feature_check.py` EXIT=0, all rows PASS (`gates-1.log`). `submit_check.py`
  (`submit-1.log`) EXIT=0: every row PASS, RESULT: PASS; its six ASK items are answered here:
  (1) regression fails reverted / passes restored - EXIT 8 vs 0 above (`test-1.log`, `test-3.log`
  vs `test-2.log`, `test-4.log`); (2) deterministic - injected integer args through the real
  registry, no clock/sleep/thread, no skip; (3) fix at cause, callers/siblings checked - shared
  helper + per-sibling audit above; (4) no collateral damage - valid ranges identical path, no
  new limit on any legitimate caller, nothing persisted changes shape, three comp test families
  green; (5) ALREADY-FIXED/FALSE-POSITIVE - not the verdict, REAL on base code cited above;
  (6) sibling commands - audited one by one above.
- TSan: not run on this box (per brief); the change is a pure function of two ints on the
  control thread, no shared state, so no race is introduced.

## Other findings

- None.

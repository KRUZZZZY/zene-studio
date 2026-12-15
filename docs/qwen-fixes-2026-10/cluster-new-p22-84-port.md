FIXED

# new-p22-84-port: project.undo_history omits previous_setting even though its result schema declares it

## Finding

`src/core/ControlCommandsUndoHistory.cpp` shared one `stateSchema()` between the
read command `project.undo_history` and the setter `project.set_undo_history`.
That schema declared `previous_setting`, but only the setter's handler ever
inserted it (`handleSet` captured the old `UndoHistory::settingName` before
calling `setProjectSetting`); the getter's `historyState()` never did. An
agent reading the declared result schema of the read command was promised a
field the reply never carries.

## Evidence

- Before: `stateSchema()` listed `previous_setting` (historical line 96) and
  was assigned to both commands (`cmd.resultSchema = stateSchema()` for the
  getter at :112 and the setter at :167). `historyState()` (:51-69) built
  only the ten state keys; the history has no "previous" value to report.
  `handleSet` (:126, :136 historical) was the sole inserter.
- Sibling pattern (why `previous_*` belongs to the setter): `device.mpe_set`
  declares `previous_enabled` in its own result schema
  (`src/core/ControlCommandsDevice.cpp:240`, inserted at :147) while
  `device.mpe_get_state` declares no such field (:200-212);
  `export.preset_apply` likewise (`src/core/ControlCommandsExportPresets.cpp:366`,
  :425). `clip.select`/`comp.assign` have no getter sibling, so their
  `previous_*` fields are unproblematic.
- No caller of `project.undo_history` reads `previous_setting`: fff grep for
  `project.undo_history` — `src/gui/UndoHistoryPanel.cpp:326` and
  `tests/src/core/UndoHistoryOptionsTest.cpp:184`,
  `UndoHistoryTestSupport.h:117`, `tests/src/gui/UndoHistoryPanelTest.cpp:348`
  read only `setting`/`default_enabled`/`max_steps`/`cap_bytes`.
- After: `src/core/ControlCommandsUndoHistory.cpp:83-97` `stateSchema()` no
  longer declares `previous_setting`; `:99-105` new `setSchema()` = state
  properties + `previous_setting`; `:119` getter uses `stateSchema()`,
  `:174` setter uses `setSchema()`. `handleSet` still inserts
  `previous_setting` (:143) and still records one honest `__transaction`
  (before/inverse/reversible/mechanism, :144-157).
- Committed snapshot: `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  — `previous_setting` removed from `project.undo_history` only; kept on
  `project.set_undo_history` (verified by parsing the file: getter False,
  setter True). Live dump confirms the same split (logs/dump-1.log,
  logs/commands.json): `project.undo_history` 10 properties without
  `previous_setting`, `project.set_undo_history` 11 with it.

## Fix

Smallest change at the cause: split the shared schema. `stateSchema()` is now
the readable state; `setSchema()` adds `previous_setting` for the setter
only. No handler behaviour changes, no new command, no audio-thread code.

The snapshot was corrected by rewriting only the one property block (the
regenerated full file also carried unrelated drift from other lanes'
unmerged work on this base, so the minimal edit was kept; the
`ControlCommandsSnapshot` test, which compares ids only, passes).

## Regression test

`tests/src/core/UndoHistoryOptionsTest.cpp::previousSettingBelongsOnlyToTheSetter`
(:189-220): builds the standard baseline, asserts the getter's declared
`resultSchema.properties` does NOT contain `previous_setting`, the setter's
does, a live `project.undo_history` reply omits it and reports
`setting="default"`, and a live `project.set_undo_history {setting:on}`
reply carries `previous_setting="default"` with `setting="on"`. Deterministic:
no sleeps, no wall-clock, no races — the baseline clears the journal and the
setting is the known initial `default`.

## Commands and EXIT codes

All build/test logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-84-port.r2/logs/`.

| step | command | EXIT | log |
|---|---|---|---|
| RED build | `cmake --build build --target UndoHistoryOptionsTest -j4` | 0 | build-1-red.log |
| RED run | `ctest -R UndoHistoryOptionsTest --output-on-failure` (from build/tests) | 8 | test-1-red.log — FAIL `previousSettingBelongsOnlyToTheSetter` at UndoHistoryOptionsTest.cpp:201, other 5 cases pass |
| GREEN build | `cmake --build build --target UndoHistoryOptionsTest zene -j4` | 0 | build-2-green.log |
| GREEN run | `ctest -R UndoHistoryOptionsTest --output-on-failure` | 0 | test-2-green.log |
| family build | `cmake --build build --target UndoHistoryPersistenceTest UndoHistoryPanelTest ControlResultSchemaTest -j4` | 0 | build-3-family.log |
| family run | `ctest -R "UndoHistory\|ControlResultSchema" --output-on-failure` | 0 | test-3-family.log — 4/4 passed |
| revert product | `git diff -- src/core/ControlCommandsUndoHistory.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 / 0 | fix.patch |
| reverted build | `cmake --build build --target UndoHistoryOptionsTest -j4` | 0 | build-4-reverted.log |
| reverted run | `ctest -R UndoHistoryOptionsTest --output-on-failure` | 8 | test-4-reverted.log — FAIL again |
| restore product | `git apply .../logs/fix.patch` | 0 | |
| restored build | `cmake --build build --target UndoHistoryOptionsTest zene -j4` | 0 | build-5-restored.log |
| restored run | `ctest -R UndoHistoryOptionsTest --output-on-failure` | 0 | test-5-restored.log |
| live dump | `QT_QPA_PLATFORM=offscreen python3 .../logs/dump_commands.py` (control_socket_harness, `control.commands_list`) | 0 | dump-1.log (941 commands) |
| snapshot regen (probe) | `python3 tools/mcp-zene-control/snapshot_commands.py --from-file .../logs/commands.json --lane <worktree>` | 0 | snapshot-1.log (reverted to minimal edit, see above) |
| snapshot test | `ctest -R ControlCommandsSnapshot --output-on-failure` | 0 | test-6-snapshot.log |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log — RESULT: PASS (8/8) |

Note on ctest invocation: running `ctest --test-dir build/tests` from the
worktree root is refused by the lane guard (exit 97, "run ctest from
<lane>/build/tests"); all runs above were from `build/tests` as required.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with
  it (exit codes): RED run exit 8 (test-1-red.log, failure at
  UndoHistoryOptionsTest.cpp:201); after restoring via `git apply`, exit 0
  (test-5-restored.log). The revert/restore cycle used the procedure's
  `fix.patch` (product file only): `git apply -R` exit 0 → rebuild exit 0 →
  test exit 8 (test-4-reverted.log); `git apply` exit 0 → rebuild exit 0 →
  test exit 0 (test-5-restored.log).
- The test is deterministic: no wall-clock timing, sleeps or races. It uses
  the existing `UndoHistoryOptionsTest` fixture (`buildBaseline()` clears the
  journal; the project setting starts at `default`), drives the real
  registry (`ControlRegistry::instance()->command(...)` for the declared
  schemas, `run(...)`/`invoke` for live replies), and injects no timestamps.
- The fix is at the cause and complete: every caller and sibling was checked.
  Callers of `project.undo_history` (panel, two tests, test support) never
  read `previous_setting`. Siblings in the changed file: `project.save`'s
  `undo_history` object comes from `UndoHistory::SaveReport::toJson()`
  (`src/core/UndoHistory.cpp:518-533`), a different object that never carried
  `previous_setting` — unaffected. The setter's schema alone declares the
  field it inserts, matching `device.mpe_set`/`export.preset_apply`.
- No collateral damage: old projects and saved data load exactly as before —
  the change touches only a command result schema; `UndoHistory`'s file
  format (`src/core/UndoHistory.cpp`), the setter's reply contents and its
  transaction are unchanged. No limit or check was added.
- Realtime/undo/commands: nothing added runs on the audio thread (schema
  construction at registration only); undo stays one honest step — the
  setter's `__transaction` (before/inverse/reversible) is untouched and the
  existing `aSettingThatDropsSnapshotsIsNotReversible` case still passes in
  the family run (test-3-family.log, 4/4). No control command was added, so
  the ControlCommandsSnapshot canary is unmoved (test-6-snapshot.log exit 0).
- Sibling commands in the changed file — `project.save` (its `undo_history`
  report object is built by `SaveReport::toJson()`, no `previous_setting`
  declared or sent; unaffected), `window.undo_history` (`src/gui/ControlCommandsShell.cpp:245`
  declares only `shown`/`rows` and always sends both; unaffected). The
  command file's group is `project`; the other `project.*` commands live in
  other files and are not affected.
- Gates pass (gates-1.log exit 0, 8/8 PASS). The pre-submit check
  (`submit_check.py`) was run after committing; its ASK items are answered
  above with evidence.

## Other findings

None. (The full snapshot regeneration surfaced unrelated description/schema
drift from other lanes' unmerged work on this base; that is outside this
finding and was deliberately not committed — see the snapshot note above.
The `ControlCommandsSnapshot` id-set test passes with the minimal edit.)

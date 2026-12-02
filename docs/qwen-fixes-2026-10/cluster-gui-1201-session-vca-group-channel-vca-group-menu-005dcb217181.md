FIXED

# cluster gui-1201-session-vca-group-channel-vca-group-menu-005dcb217181 - "Groups list omits VCA member names"

## Verdict

**REAL, fixed at the cause.** The finding is exact: the Groups list
(`Project tools > Groups...`) declared `member_count` but no member field, and the reply it draws
from carried no display name for a member either - `vca.list`'s `members[]` held only the channel id
and the gain published into it. So the row could say how many channels a group scales, never which.

Two additive reply fields and one list column fix it:

- `groupState()` now puts the channel's own name (`MixerChannel::m_name`, the field `mixer.get_state`
  already reports as `name`) into each member record, and repeats the names as `member_names` - one
  plain string list, because the shared list surface draws a list of strings as `Lead, Pad` and a
  list of records as raw JSON (`src/gui/CommandMetadata.cpp:482-489`).
- Every result schema that publishes `groupState()` declares the new field
  (`groupStateSchema()`, plus `vca.create`'s and `vca.get_state`'s inline schemas), so a reply still
  matches what it advertises when `ZENE_CONTROL_CHECK_RESULTS` is on.
- The Groups list adds the `member_names` column: the row now reads
  `vca-0 | VCA Lead Vox | 1 | no | no | 1 | Lead Vox`.

## Evidence (file:line, this tree)

| Claim | Where |
| --- | --- |
| The defect: the Groups list's columns ended at the count - no member field at all. | `src/gui/CommandLists.cpp:66-70` before the fix: `spec("Groups", "vca.list", "groups", {id, name, gain, muted, soloed, member_count})` |
| The reply the row is drawn from: `members[]` had `channel` and `gain_for_member` only, so no name existed to show. | `src/core/ControlCommandsVcaShared.h:138-176` (`groupState`), pre-fix member inserts at `:157-158` |
| The list draws one field per column, and a string list as "a, b". | `src/gui/CommandListDialog.cpp:223-240` (`fill`, `:236` `columnReading`), `src/gui/CommandMetadata.cpp:477-489` (`valueText`) |
| The entry point the sweep used is this spec. | `src/gui/shell/ShellCommandMenus.cpp:523` `list(menu, "Groups...", [] { return CommandLists::vcaGroups(); });` |
| The fix (reply): each member record carries the channel's name, and the group carries `member_names`, both built in the one pass that already skips a stale position. | `src/core/ControlCommandsVcaShared.h:163-176` (`:168` per-member `name`, `:172/:175` `member_names`) |
| The fix (schemas): the shared schema every mutating vca verb publishes. | `src/core/ControlCommandsVcaShared.h:404-421` (`:420` `member_names`) |
| The fix (schemas): `vca.create` and `vca.get_state`, the two inline ones. | `src/core/ControlCommandsVca.cpp:353`, `src/core/ControlCommandsVca.cpp:434` |
| The fix (interface): the Groups list's new column. | `src/gui/CommandLists.cpp:64-70` (`:70` `member_names`) |
| The channel name is the one the strip shows. | `include/Mixer.h:180` `QString m_name;` and `src/core/Mixer.cpp:2644` (default "Channel %1"), `src/core/ControlCommandsMixer.cpp:100` (`mixer.get_state` reports it as `name`) |
| The regression test drives the real `Project tools > Groups...` action and reads the cell. | `tests/src/gui/VcaStripViewTest.cpp:269-283` (names each member), `:287-303` (a member that leaves) |

## Test matrix

| path | what is exercised | where / result |
| --- | --- | --- |
| normal | a mixer channel renamed "Lead Vox" is put in a group from its own **VCA group** submenu ("New VCA group" = `vca.create` + `vca.assign`); `Project tools > Groups...` is triggered; row 0's Member names cell must read `Lead Vox` | new `VcaStripViewTest::theGroupsListNamesEachMember` (`tests/src/gui/VcaStripViewTest.cpp:269`) |
| the reply behind the cell | the same state driven over the control socket: `vca.list` carries `member_names == ["Lead Vox"]` and the member record's `name` | `gui-groups-members.py` checks 5 and 6 (`test-8-gui-harness.log`, EXIT 0) |
| empty / reconfiguration | ticking the group off again in the channel's VCA submenu (`vca.unassign`) empties the cell after the list's own **Refresh** is clicked, while the group's row stays | new `theGroupsListDropsTheNameOfAChannelThatLeaves` (`:287`) |
| failure (stale member) | a member position with no live channel is skipped by the same loop for `members` and `member_names` (`ControlCommandsVcaShared.h:151-172`), so the two stay aligned and the count matches the names; the existing stale-member slot still passes | `ControlVcaCommandsTest` (green, `test-4-family.log`) |
| exhaustion | nothing added to exhaust: no count, size or length limit; the loop runs over the group's own member list, and the mixer's channel vector is unbounded by design | code path above; no new check exists to reject a caller |
| audio thread | `groupState` runs in command handlers on the control thread only; the diff touches no `process`/`play`/render/play-handle code, adds no allocation, lock, wait, log or signal on the audio path, and records no undo step | diff is `src/core/ControlCommandsVca*`, `src/gui/CommandLists.cpp`, one test file |
| platforms | `QString`, `QJsonArray`, `QtTest`/`QTableWidget` only; `qEnvironmentVariable` (Qt 5.10+) only in the test's optional proof path; no Qt-6-only API; builds and passes on this tree's Qt 6.12 | `build-12-restored.log` EXIT 0 |

## Commands and exit codes (logs in the run's log folder)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-vca-group-channel-vca-group-menu-005dcb217181.r1/logs`

| step | command | log | EXIT |
| --- | --- | --- | --- |
| baseline (before any change) | `cmake --build build --target VcaStripViewTest -j4` and `ctest -R '^VcaStripViewTest$' --output-on-failure` from `build/tests` | `build-0-baseline.log`, `test-0-baseline.log` | 0, 0 |
| RED build (test only, no product change) | `cmake --build build --target VcaStripViewTest -j4` | `build-1-red.log` | 0 |
| RED test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-1-red.log` | **8** (`'column >= 0' returned FALSE. (the Groups list has no column naming its members)`, both new cases) |
| GREEN build (product fix) | `cmake --build build --target zene VcaStripViewTest VcaGroupTest ControlVcaCommandsTest -j4` | `build-2-green.log` | 0 (`build-2-green.exit`) |
| GREEN test, first attempt | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-2-green.log` | **8** - one new case asserted the submenu's own action count (`Actual 3`, a separator included); the test was corrected, not the product |
| GREEN build | `cmake --build build --target VcaStripViewTest -j4` | `build-3-green.log` | 0 (`build-3-green.exit`) |
| GREEN test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-3-green.log` | 0 (`test-3-green.exit`) |
| family build | `cmake --build build --target VcaStripLifetimeTest VcaRefreshAtomicityTest ControlVcaEditGroupsTest ControlVcaNestTest ControlVcaLockedEditsTest CommandFormTest -j4` | `build-4-family.log` | 0 (`build-4-family.exit`) |
| family test | `ctest -R '^(VcaGroupTest\|VcaRefreshAtomicityTest\|ControlVcaCommandsTest\|ControlVcaEditGroupsTest\|ControlVcaNestTest\|ControlVcaLockedEditsTest\|VcaStripLifetimeTest\|VcaStripViewTest\|CommandFormTest\|ControlVcaCommands)$' --output-on-failure` | `test-4-family.log` | 0 (10/10, `test-4-family.exit`) |
| 4b patch | `git diff -- src/core/ControlCommandsVcaShared.h src/core/ControlCommandsVca.cpp src/gui/CommandLists.cpp > logs/fix.patch` | `fix.patch` | 0 (`PATCH_EXIT`) |
| 4b revert | `git apply -R logs/fix.patch` | - | 0 (`APPLY_R_EXIT`) |
| 4b RED build | `cmake --build build --target zene VcaStripViewTest -j4` | `build-11-reverted.log` | 0 (`BUILD_R_EXIT`) |
| 4b RED test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-11-reverted.log` | **8** (`TEST_R_EXIT`; `'columns.contains("member_names")' returned FALSE. (the Groups list has no column naming its members)`) |
| 4b restore | `git apply logs/fix.patch` | - | 0 (`APPLY_G_EXIT`) |
| 4b GREEN build | `cmake --build build --target zene VcaStripViewTest -j4` | `build-12-restored.log` | 0 (`BUILD_G_EXIT`) |
| 4b GREEN test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-12-restored.log` | 0 (`TEST_G_EXIT`) |
| final build + test + proof PNG | build, `ctest -R '^VcaStripViewTest$'`, `GROUPS_LIST_PROOF_DIR=logs/gui ./VcaStripViewTest theGroupsListNamesEachMember` | `build-9-final.log`, `test-9-final.log`, `test-10-proof-png.log` | 0, 0, 0 (`final-run.exit`) |
| canaries | `ctest -R '^(agent_surface\|ControlCommandsSnapshot\|ControlSurfaceHardening)$' --output-on-failure` | `test-13-canaries.log` | 0 (`test-13-canaries.exit`) |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 logs/gui-groups-members.py ../build/zene logs/gui` | `test-8-gui-harness.log` | 0 (`test-8-gui-harness.exit`, `PASS: VCA groups control-surface driver (every check held)`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped) | `gates-1.log` | 0 (`gates-1.exit`, 8/8 PASS, `RESULT: PASS`) |

Screenshots (both in `logs/gui/`):

- `groups-list-members.png` (20970 bytes, sha256 `2df1e6b1c455a6bb1805b5e9bfa7b8fd743fe36d465fda8bc88df7142906058e`):
  the Groups dialog as the test leaves it after triggering the real `Project tools > Groups...`
  action - header `ID | Name | Gain | Muted | Soloed | Member count | Member names`, row
  `vca-0 | VCA Lead Vox | 1 | no | no | 1 | Lead Vox`. Driver:
  `GROUPS_LIST_PROOF_DIR=<logs>/gui ./VcaStripViewTest theGroupsListNamesEachMember` (EXIT 0).
- `mixer-vca-strip.png` (148082 bytes, sha256 `ab368fbaa1289edf5bc6362bf63f56ecc525dd0aec0a3742e715d049c38d894c`):
  the mixer view the socket harness rendered with `window.screenshot` - the "Lead Vox" channel and
  its VCA strip "Strings" (1 ch). Driver: the GUI harness row above (EXIT 0).

## Re-verification (second session, same branch, fresh logs)

The committed tree was verified again end to end. Every row below is a command this session ran,
unpiped, with the exit code read from the shell's `$?` (the `.exit` files hold the same values).

| step | command | log | EXIT |
| --- | --- | --- | --- |
| baseline build of the committed fix | `cmake --build build --target zene VcaStripViewTest -j4` | `build-20-verify.log` | 0 (`build-20-verify.exit`) |
| baseline test | `ctest -R '^VcaStripViewTest$' --output-on-failure` from `build/tests` | `test-20-green.log` | 0 |
| 4b patch (the committed fix, product files only) | `git diff 5f4574179b^ 5f4574179b -- src/core/ControlCommandsVcaShared.h src/core/ControlCommandsVca.cpp src/gui/CommandLists.cpp > logs/fix.patch` | `fix.patch` (103 lines) | 0 (`PATCH_EXIT=0`), then `git apply -R --check` 0 |
| 4b revert | `git apply -R logs/fix.patch` | - | 0 (`REVERSE_APPLY_EXIT`) |
| 4b RED build | `cmake --build build --target zene VcaStripViewTest -j4` | `build-21-red.log` | 0 (`build-21-red.exit`) |
| 4b RED test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-21-red.log` | **8** (`TEST_RED_EXIT`; 3 failed: `theGroupsListNamesEachMember` - `'columns.contains("member_names")' returned FALSE`, `theGroupsListDropsTheNameOfAChannelThatLeaves` - cell `"<no members column>"` vs `"Pad"`, `theGroupsListOffersCreateEditSetAndPhaseLock` - column list has one fewer entry) |
| 4b restore | `git apply logs/fix.patch` | - | 0 (`FORWARD_APPLY_EXIT`) |
| 4b GREEN build | `cmake --build build --target zene VcaStripViewTest VcaGroupTest ControlVcaCommandsTest VcaStripLifetimeTest -j4` | `build-22-green.log` | 0 (`build-22-green.exit`) |
| 4b GREEN test | `ctest -R '^VcaStripViewTest$' --output-on-failure` | `test-22-green.log` | 0 (`TEST_GREEN2_EXIT`) |
| family | `ctest -R 'Vca\|VcaStrip\|ControlVcaCommands' --output-on-failure` | `test-23-family.log` | 0 (`TEST_FAMILY_EXIT`, 9/9 passed) |
| GUI harness (control socket) | `cd tests && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=$PWD python3 logs/gui-groups-members.py ../build/zene logs/gui` | `test-24-gui-harness.log` | 0 (`GUI_HARNESS_EXIT`, `PASS: VCA groups control-surface driver (every check held)`) |
| proof PNG of the changed entry point | `cd build/tests && GROUPS_LIST_PROOF_DIR=logs/gui ./VcaStripViewTest theGroupsListNamesEachMember` | `test-25-proof-png.log` | 0 (`PROOF_PNG_EXIT`, 3 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped) | `gates-24.log` | 0 (`GATES_EXIT`, 8/8 PASS, `RESULT: PASS`) |
| canaries | `ctest -R '^(agent_surface\|ControlCommandsSnapshot\|ControlSurfaceHardening)$' --output-on-failure` | `test-26-canaries.log` | 0 (`CANARIES_EXIT`, 3/3 passed) |

Both screenshots were regenerated by this session's runs and are byte-identical to the earlier
capture (`groups-list-members.png` sha256 `2df1e6b1...`, `mixer-vca-strip.png` sha256 `ab368fba...`),
so the images named above are the ones this session's driving produced. The dialog image was opened
and read: header `ID | Name | Gain | Muted | Soloed | Member count | Member names`, row
`vca-0 | VCA Lead Vox | 1 | no | no | 1 | Lead Vox`.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Proven again
  this session on the committed fix: `fix.patch` (the three product files only) reverse-applied
  cleanly (`REVERSE_APPLY_EXIT=0`), the rebuild was green (`build-21-red.exit` EXIT 0), and the test
  run was red - `TEST_RED_EXIT=8` with `theGroupsListNamesEachMember` failing on
  `'columns.contains("member_names")' returned FALSE`. Restored (`FORWARD_APPLY_EXIT=0`), rebuilt
  (`build-22-green.exit` EXIT 0), rerun: `TEST_GREEN2_EXIT=0`. Earlier session's logs
  (`test-11-reverted.log`, `test-12-restored.log`) show the same pair. The reverted run is the
  product change alone: the patch holds only `src/core/ControlCommandsVcaShared.h`,
  `src/core/ControlCommandsVca.cpp` and `src/gui/CommandLists.cpp`.
- **The test is deterministic.** No wall clock, sleep, timer or race is part of any assertion. The
  whole reading is synchronous: `Project tools > Groups...`'s `QAction::trigger()` constructs
  `CommandListDialog`, whose constructor runs `vca.list` and fills the table before returning, so the
  cell is read immediately after the trigger (the Refresh button is clicked the same way). The names
  are set through `mixer.rename_channel` / `vca.create` / `vca.assign` - values injected, and the
  member set is fixed by `clearVcaGroups()`. `QCoreApplication::processEvents()` appears only inside
  the optional proof-PNG path (it feeds the screenshot, not an assertion); with
  `GROUPS_LIST_PROOF_DIR` unset the test writes nothing.
- **The fix is at the cause and complete.** `groupState()` is the single builder every vca reply
  uses; its callers are `vca.create` (`ControlCommandsVca.cpp:163`), `vca.list` (`:249`),
  `vca.get_state` (`:265`), `vca.rename` (`:307`), `vca.set_phase_lock`/`track_add`/`track_remove`
  (`ControlCommandsVcaEditSet.cpp:95/:153/:215`), `vca.set_gain`/`set_mute`/`set_solo`/`assign`/
  `unassign` (`ControlCommandsVcaMix.cpp:260/:293/:437/:502`) and `vca.set_parent`
  (`ControlCommandsVcaNest.cpp:110`) - all of them now report the names, and all of their schemas
  come from `groupStateSchema()` (`ControlCommandsVcaShared.h:408`). The two commands that publish
  their own reply shape were updated in place (`vca.create`, `vca.get_state`). `vca.remove` publishes
  no member list (only `member_count`), which is unchanged and consistent. On the interface side the
  Groups list is the only surface over `vca.list` (`ShellCommandMenus.cpp:523` is its only caller);
  the sibling list specs are untouched.
- **No collateral damage.** Every change to a reply is additive: `members[]` keeps `channel` and
  `gain_for_member`, and `member_names` is new, so an agent or test that reads the old fields sees
  the same values (`tests/control-vca-commands.py` reads `channel`/`gain_for_member` and passes;
  `ControlVcaCommandsTest` reads them too). No save format, project file, limit or check changed, so
  old projects load exactly as before - `VcaGroupTest`, the stale-member slot, the socket transcript
  `ControlVcaCommands` (which drives the real binary) and `ControlCommandsSnapshot` all pass.
  Behaviour outside the finding is unchanged: the list's actions, extras, find field and summary are
  the same, only the columns gained one.
- **Undo and realtime.** A read-only list query (`vca.list`) records nothing, and the added fields
  are computed per call; no `addUndoStep`, no extra command, no journal entry. Nothing was added to
  any per-period path: `groupState` is called from command handlers on the control thread, and it
  allocates `QJsonObject`/`QJsonArray` exactly as it already did.
- **Sibling commands in the command files I changed, one by one.** `vca.assign`, `vca.unassign`,
  `vca.create`, `vca.get_state`, `vca.list`, `vca.rename`, `vca.set_gain`, `vca.set_mute`,
  `vca.set_solo`, `vca.set_phase_lock`, `vca.track_add`, `vca.track_remove`, `vca.set_parent` and
  `vca.set_links` all reply through `groupState()` (`ControlCommandsVca.cpp:163/:249/:265/:307`,
  `ControlCommandsVcaMix.cpp:260/:293/:437/:502`, `ControlCommandsVcaEditSet.cpp:95/:153/:215`,
  `ControlCommandsVcaNest.cpp:110` for both nesting verbs), so each now carries `name` and
  `member_names`; every one whose schema is built by hand declares them
  (`groupStateSchema`, `ControlCommandsVcaShared.h:420`, plus the two inline schemas), and the two
  nesting verbs register `control::objectProperty()` as their result schema
  (`ControlCommandDef.cpp:43`), which admits any field. `vca.list`'s schema names only
  `groups`/`count` (the rows are unconstrained arrays), so it needs nothing. The commands that do
  NOT reply with a group state are unaffected and were checked as such: `vca.remove` (its own
  name/count snapshot, `ControlCommandsVca.cpp:211-216`), `vca.color_members` (`{colored, color}`,
  `ControlCommandsMixerTools.cpp:431`) and the phase-locked edits `vca.edit_move` / `_split` /
  `_trim` / `_slip` / `_fade`, which answer through `editReply()` (`ControlCommandsVcaEditMore.cpp:194`,
  `:344`) - `VcaStripViewTest` asserts `vca.edit_move`'s `moved_count`/`delta` reply unchanged. No
  command id, argument list or reversibility class changed.

  The fifteen ids the submit check asks about, one at a time:

  | command | reply path (this tree) | after the fix |
  | --- | --- | --- |
  | `vca.assign` | `ControlCommandsVcaMix.cpp:437` `groupState()` + `assigned` | carries `member_names` and each member's `name`; schema is `groupStateSchema()` |
  | `vca.color_members` | `ControlCommandsMixerTools.cpp:431` `{colored, color}` | no group state in its reply; unchanged |
  | `vca.create` | `ControlCommandsVca.cpp:163` `groupState()` + `group` | carries both; its inline schema declares `member_names` at `:353` |
  | `vca.edit_fade` | `ControlCommandsVcaEditMore.cpp:344` `editReply()` | no group state; unchanged |
  | `vca.edit_move` | `ControlCommandsVcaEditMore.cpp` `editReply()` | no group state; unchanged (its reply is asserted unchanged by `VcaStripViewTest`) |
  | `vca.edit_slip` | `editReply()` | no group state; unchanged |
  | `vca.edit_split` | `ControlCommandsVcaEditMore.cpp:194` `editReply()` | no group state; unchanged |
  | `vca.edit_trim` | `editReply()` | no group state; unchanged |
  | `vca.get_state` | `ControlCommandsVca.cpp:265` `groupState()` | carries both; inline schema declares `member_names` at `:434` |
  | `vca.list` | `ControlCommandsVca.cpp:249`, rows are `groupState()` | carries both; its schema names only `groups`/`count`, so nothing to add |
  | `vca.remove` | `ControlCommandsVca.cpp:211-216` name/count snapshot | the group is gone, so no member list exists to name; unchanged |
  | `vca.rename` | `ControlCommandsVca.cpp:307` `groupState()` | carries both |
  | `vca.set_gain` | `ControlCommandsVcaMix.cpp:260` `groupState()` | carries both |
  | `vca.set_links` | `ControlCommandsVcaNest.cpp:110` `groupState()` + `parent`/`links` | carries both |
  | `vca.set_mute` | `ControlCommandsVcaMix.cpp:293` `groupState()` | carries both |

  `vca.set_solo`, `vca.set_phase_lock`, `vca.track_add`, `vca.track_remove` and `vca.set_parent` are
  the remaining `vca.*` verbs; all of them also reply through `groupState()`.
- **Agent path checked, not assumed.** The offline MCP snapshot
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json`) is derived data whose ratchet
  compares *ids* both ways (`tests/control-commands-snapshot.py`); no id changed, and
  `ControlCommandsSnapshot` passes. It was not regenerated, so its copy of these two result schemas
  predates the new field - see Other findings.
- **Verdict evidence** (asked for ALREADY-FIXED/FALSE-POSITIVE, not claimed here): the code citations
  above are the pre-fix shapes (`CommandLists.cpp:66-70`, `ControlCommandsVcaShared.h:156-159`), and
  the RED runs show the behaviour was missing on this branch before the change.

## Other findings

- `tools/mcp-zene-control/zene_control/commands_snapshot.json` stores a full copy of every command's
  schemas from the instance it was captured on. Its id ratchet passes, but its `vca.create`,
  `vca.get_state` and the nine mutating `vca.*` entries no longer list `member_names`. Regenerating
  it needs a live instance (`snapshot_commands.py --socket`), which is outside this bug fix; other
  lanes' captures keep the file current.

FIXED

## Verdict
REAL bug (cluster 4922): `vca.list` and `vca.get_state` hid a group's parent, link choices and suspended state, even though `vca.set_parent`/`vca.set_links` mutate them. Fixed by adding those fields to the shared `groupState()` and to its shared result schema (plus the two inline copies of that schema).

## Evidence (this session)
- `src/core/ControlCommandsVcaShared.h:139-196` (before the fix): `groupState()` reported id, name, gain, volume, muted, soloed, phase_locked, members, member_names, member_count, tracks, track_count, missing_tracks, missing_count — no `parent`, no `links`, no `suspended`.
- `include/VcaGroup.h:151-161`: the omitted state exists and is mutable — `parentId()`/`setParentId()`, `linksGain()/linksMute()/linksSolo()`/`setLinks()`, `isSuspended()`/`setSuspended()`.
- `src/core/ControlCommandsVcaNest.cpp:124-157` (before the fix): `vca.set_parent` and `vca.set_links` mutate that state, and their replies re-inserted `parent`/`links` by hand (`change()`, lines 110-112 before) — the only place those fields appeared. The reads (`vca.list` at `src/core/ControlCommandsVca.cpp:260-271`, `vca.get_state` at `:273-282`) call plain `groupState()`, so they never showed it.
- `src/core/ControlCommandsVcaShared.h:418-439` (before the fix): `groupStateSchema()` declared the same fifteen fields and omitted parent/links/suspended, so even the published contract hid them.

## Fix (smallest change at the cause)
1. `src/core/ControlCommandsVcaShared.h` — `groupState()` now also inserts `parent` (the `vca-<n>` id, empty string when `NoParent`), `links` (one object: `gain`, `mute`, `solo`, `suspended`, matching the shape `vca.set_links` already used) and top-level `suspended`. `groupStateSchema()` declares the same three (`parent` string, `links` object, `suspended` boolean) so every command replying with `groupState()` stays inside its published schema.
2. `src/core/ControlCommandsVca.cpp` — the two inline result schemas that duplicate `groupStateSchema()` (`vca.create` at :359-375, `vca.get_state` at :441-456 before) get the same three fields. This is the complete set of `groupState` schema copies; the other seven commands (`vca.rename`, `vca.set_gain/mute/solo`, `vca.assign/unassign`, `vca.set_phase_lock`, `vca.track_add/track_remove`) already use `groupStateSchema()`. (`vca.list`'s schema is `{count, groups[]}` with bare array items, so the field shows in list entries without a schema change.)
3. `src/core/ControlCommandsVcaNest.cpp` — `change()` no longer re-inserts `parent`/`links` after `groupState()`; the shared builder now owns them, so the writers' replies and the reads cannot drift apart. No behaviour change there (same values, same transaction payload).

No new control command, no audio-thread code, no undo change, no persistence change: the fields are read accessors on control-thread state already saved in `<vcagroup>` by the mixer. `tests/fork-sources.txt:2012` already lists `src/core/ControlCommandsVcaShared.h` (and the other two product files at :2006/:2011), so no registration edit was needed; `feature_check.py` confirms.

## Regression test
`tests/src/core/ControlVcaNestTest.cpp` — new case `readsReportParentLinksAndSuspendedState` (+ `#include "ControlResultCheck.h"`): creates a parent and a child group, nests the child (`vca.set_parent`) and sets links (`gain:false, mute:false, solo:true, suspended:true`), then asserts `vca.get_state` and the `vca.list` entry both report `parent`, the four `links` values and `suspended`, and that the reply passes the command's own declared `resultSchema` via `control::resultSchemaViolation`.

Deterministic: drives the in-process registry with fixed ids and values; no timing, sleeps or races.

## Commands and EXIT codes (logs in the run log folder)
| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only) | `cmake --build build --target ControlVcaNestTest -j4` | 0 | `build-1-red.log` |
| RED test | `ctest -R ControlVcaNestTest --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log` — new case fails: `parent` is `""`, expected `"vca-0"`; other 8 slots pass |
| GREEN build | `cmake --build build --target ControlVcaNestTest zene -j4` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R ControlVcaNestTest --output-on-failure` | 0 | `test-2-green.log` |
| Sibling build | `cmake --build build --target ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaLockedEditsTest VcaGroupTest -j4` | 0 | `build-3-siblings.log` |
| Sibling tests | `ctest -R 'ControlVca|VcaGroup' --output-on-failure` | 0 | `test-3-siblings.log` — 6/6 passed |
| Snapshot gate | `ctest -R ControlCommandsSnapshot --output-on-failure` | 0 | `test-4-snapshot.log` |
| 4b revert | `git diff -- <3 product files> > fix.patch && git apply -R fix.patch` | 0 / 0 | — |
| 4b unfixed build | `cmake --build build --target ControlVcaNestTest -j4` | 0 | `build-4-unfixed.log` |
| 4b unfixed test | `ctest -R ControlVcaNestTest --output-on-failure` | 8 | `test-5-unfixed.log` — `Totals: 8 passed, 1 failed` |
| 4b re-apply | `git apply fix.patch` | 0 | — |
| 4b refixed build | `cmake --build build --target ControlVcaNestTest -j4` | 0 | `build-5-refixed.log` |
| 4b refixed test | `ctest -R ControlVcaNestTest --output-on-failure` | 0 | `test-6-refixed.log` |
| Final build | `cmake --build build --target zene -j4` | 0 | `build-6-zene.log` |
| Family tests | `ctest -R 'ControlVca|VcaGroup|ControlCommandsSnapshot|ControlMixingRouting' --output-on-failure` | 0 | `test-7-family.log` — 8/8 passed |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | `feature-check-1.log` — RESULT: PASS (8/8) |

## Self-check
- **Test fails without the fix, passes with it**: RED `ctest` EXIT=8 (`parent` `""` vs `vca-0`); after 4b revert of only the three product files, EXIT=8 again (`test-5-unfixed.log`); re-applied, EXIT=0 (`test-6-refixed.log`). The test asserts the values the writers set, so it cannot pass on the old builder.
- **Deterministic**: pure in-process command calls with fixed arguments; no wall clock, no sleep, no concurrency. The only fixture is the existing engine/registry setup in `ControlVcaNestTest::initTestCase`.
- **Fix at the cause, complete**: the omission was in the shared `groupState()`/`groupStateSchema()` pair. Every caller was checked: `vca.create`, `vca.list`, `vca.get_state`, `vca.rename` (`ControlCommandsVca.cpp:179,265,281,323`), the mix half (`ControlCommandsVcaMix.cpp:260,293,371,437,502`), the edit-set half (`ControlCommandsVcaEditSet.cpp:95,153,215`) and the nest half (`ControlCommandsVcaNest.cpp:110`) — all now report the fields. Every schema twin was updated: `groupStateSchema()` plus the two inline schemas in `ControlCommandsVca.cpp` (`vca.create`, `vca.get_state`); the remaining commands use the shared schema. `vca.list`'s outer schema needs none (bare array). The `ControlCommandsSnapshot` ratchet passes unchanged, so no snapshot regeneration was needed (its `vca.*` entries match the live binary).
- **No collateral damage**: read-only addition of three fields to replies; no argument, validation, persistence or undo change. Old projects load exactly as before (nothing in the load path changed). The one behavioural nuance is that the two nest writers' replies now carry a top-level `suspended` in addition to the `parent`/`links` they already carried — additive, inside the schema, and the socket suites (`ControlVcaCommands`, `ControlMixingRouting`) pass.
- **ALREADY-FIXED / FALSE-POSITIVE**: not applicable — verdict is FIXED; the bug was reproduced before the fix (RED above).
- **Sibling commands** (listed by submit_check for the files changed): `vca.create`, `vca.get_state`, `vca.list`, `vca.rename` (ControlCommandsVca.cpp) — updated inline schemas / now report the fields via `groupState()`; `vca.assign`, `vca.set_gain`, `vca.set_mute` (ControlCommandsVcaMix.cpp) and `vca.set_links` (ControlCommandsVcaNest.cpp) reply with `groupState()` + the shared `groupStateSchema()`, so they report the fields consistently with no further edit; `vca.set_parent` same (its own reply previously re-inserted them by hand, now removed). `vca.remove` reports a snapshot of counts/name only (`ControlCommandsVca.cpp:226-231` before) — not a group-state reply, unaffected. `vca.color_members` is registered from `ControlCommandsMixerTools.cpp:546`, not from any file changed here, and does not use `groupState()` — unaffected. The locked-edit verbs (`vca.edit_move/split/trim/slip/fade`) reply with their own move/edit shapes (`ControlCommandsVcaEditMore.cpp`, which never calls `groupState()`) — unaffected. All of these were covered by the family run (test-7-family.log: ControlVcaCommandsTest, ControlVcaEditGroupsTest, ControlVcaNestTest, ControlVcaLockedEditsTest, the ControlVcaCommands socket suite, ControlMixingRouting, ControlCommandsSnapshot — 8/8 passed).

## Other findings
- `vca.create`'s inline schema also omitted `member_names` before this fix (it declared it only in `vca.get_state`'s copy and in `groupStateSchema()`); the snapshot shows `vca.create`'s published schema lacks `member_names` while `vca.get_state`'s has it. Left as is — pre-existing published contract, outside this bug; noted here per the brief.

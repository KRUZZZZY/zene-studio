FIXED

# new-p14-46 — Recovery-place transaction names no replayable inverse

## Verdict
REAL. `record.recovery_place` (and its two same-family journal-inverse siblings) recorded
`reversible=true` with a prose sentence in `inverse.op`. A client reading
`control.transactions` got no command identifier to invoke, so the advertised inverse
was not replayable even though the single recorded undo step behind it works.

## Evidence (before the fix, this session)
- `src/core/ControlCommandsRecordingPlace.cpp:151` (pre-fix):
  `transactionPayload(before, QStringLiteral("remove the placed track and put the offer back"), QJsonObject(), true, ...)`
  — inverse-op slot carries prose while `reversible=true`.
- `src/core/ControlEditSupport.cpp:519-530` — `transactionPayload(...)` writes
  `inverse.op = inverseOp` verbatim, so prose becomes the recorded op.
- `src/core/ControlRegistry.cpp:658-663` — registry stores `tx.inverse` / `tx.reversible`
  from the payload; `:674-681` downgrades a journal inverse with no step, but a step
  exists here, so the prose record survives as `reversible=true`.
- `src/core/ControlCommandsControl.cpp:387-392` — `undoByCommand` only dispatches when
  `applies == "command"`; a journal inverse is unwound, never dispatched by name, so
  the op must still be an invokable identifier for a client replaying it by hand.
- Correct pattern already in-tree: `src/gui/ControlCommandsViewMemory.cpp:164`,
  `src/core/ControlTransactions.cpp:292` — `transactionPayload(..., "control.undo", {}, true, ...)`.
- Contract rows already promise this: `ControlReversibilityTableLive.cpp:98-103`
  (`record.recovery_place`, TrueInverse, "recorded action step ... redo places it again")
  and `ControlReversibilityTableSnapshot.cpp:326-334` (`record.recovery_restore`).

## Scope decision (siblings checked by a full `transactionPayload` audit)
Fixed three inverses that are ONE recorded action step (`addUndoStep`) with no
`applies:"command"`:
1. `record.recovery_place` — `ControlCommandsRecordingPlace.cpp:154`
2. `record.recovery_restore` — `ControlCommandsRecordingRecovery.cpp:149` (identical defect)
3. `record.journal_begin` overwrite path — `ControlCommandsRecording.cpp:111-114`
   (`journalBeginOverwriteTransaction`, only reached when overwriting a `restored`
   tombstone; the normal no-journal path keeps the paired `record.recovery_discard`
   command inverse at `ControlCommandsRecording.cpp:216-217` — untouched)

Deliberately NOT changed (different contract, would be wrong):
- `record.recovery_discard` / `record.arm_track` (`reversible=false`, empty op) — honest
  no-inverse records.
- `project.collect_media`, `bounce.land`, `stem.split`, `track.set_role` prose ops —
  searched and left alone: the finding names the recovery-place transaction; widening
  to unrelated command families risks collateral behaviour change. Listed under
  Other findings for follow-up.
- No `applies:"command"` added anywhere: that would make `control.undo` dispatch the
  inverse as a paired command (invoking `control.undo` itself) instead of unwinding
  the recorded journal step.

## Fix
- `src/core/ControlCommandsRecordingPlace.cpp:150-157`: inverse op `"control.undo"`,
  empty args, `reversible=true`; explanatory prose retained/expanded in the mechanism.
  `addUndoStep` ordering (record only once the take has landed) untouched.
- `src/core/ControlCommandsRecordingRecovery.cpp:146-154`: same.
- `src/core/ControlCommandsRecording.cpp:111-120`: same; prose moved into mechanism
  as `action checkpoint (rewrite the recording journal's previous contents): ...`.
No new commands, no header changes, no schema/wire changes, no allocation on the
audio thread (control-thread track creation + side-file journal rewrite only).
Saved projects unaffected: only the in-memory transaction record string for newly
recorded transactions changes; track placement and `.rec-journal` contents unchanged.

## Regression test
`tests/src/gui/RecordingRecoveryMenuTest.cpp` — three new cases
(`placementNamesAReplayableControlUndoInverse`,
`restoreNamesAReplayableControlUndoInverse`,
`journalBeginOverATombstoneNamesAReplayableControlUndoInverse`): after each successful
verb, read `ControlRegistry::lastTransaction()`, assert `inverse.op == "control.undo"`,
`inverse.args` empty, `reversible=true`, `applies != "command"`, then invoke the
RECORDED inverse (`run(op, args)`, not a hard-coded id) and assert the undo/redo
state (track count and journal `in_progress`/`restored`). Deterministic: no sleeps,
no wall-clock; takes are real WAVs in `QTemporaryDir` recovery dir.

## Commands and EXIT codes (logs in .../new-p14-46.r1/logs/)
| Step | Command | EXIT | Log |
|---|---|---|---|
| Baseline build (test target) | `cmake --build build --target RecordingRecoveryMenuTest -j4` | 0 | build-1.log |
| RED build (test only) | same | 0 | build-2-red.log |
| RED run | `cd build/tests && ctest -R RecordingRecoveryMenuTest --output-on-failure` | 8 | test-1-red.log (3 new cases FAIL; `Actual (op): "remove the placed track and put the offer back"`) |
| GREEN build | same | 0 | build-3-green.log |
| GREEN run | same | 0 | test-2-green.log |
| Revert proof build | `git apply -R .../fix.patch` then build | 0 | build-4-revert.log |
| Revert proof run | same ctest | 8 | test-3-reverted-red.log (3 FAIL) |
| Reapply proof build/run | `git apply .../fix.patch` then build+ctest | 0 / 0 | build-5-green2.log, test-4-green2.log |
| Feature gates (1st) | `feature_check.py <worktree>` | 1 | feature-check-1.log (file-length FAIL: 537) |
| Feature gates (compressed test) | same | 1 | feature-check-2.log (503), feature-check-3.log (501) |
| Feature gates (final) | same | 0 | feature-check-4.log / feature-check-5.log (all PASS) |
| Final-form RED proof | revert `fix-final.patch`, build, ctest | 8 | build-9-revert.log, test-8-reverted-red.log (3 FAIL, `Totals: 14 passed, 3 failed`) |
| Final-form GREEN proof | reapply, build, ctest | 0 | build-10-green.log, test-9-green.log |
| Direct green run (per-case PASS list) | `./build/tests/RecordingRecoveryMenuTest` | 0 | test-11-direct-green.log (`Totals: 17 passed, 0 failed`) |
| Sibling suite | `ctest -R JournalBeginGuardTest --output-on-failure` | 0 | test-5-journalguard.log / test-10-journalguard.log |
| Product build | `cmake --build build --target zene -j4` | 0 | build-11-zene.log |

Note: an intermediate compressed test form failed to compile (`QVERIFY` has no value
in a `QJsonObject`-returning helper; build-7-final-green.log EXIT=2) and that run's
ctest used a stale binary — discarded. Helpers were rewritten to void/out-param form,
the file-length gate passes, and RED/GREEN were re-proved on the final form above.

## Self-check
- REAL with evidence above (pre-fix lines + registry/mechanism flow). ✔
- Deterministic regression test, RED without fix / GREEN with it, on the final form
  (test-8 EXIT=8, test-9/test-11 EXIT=0). No skips, sleeps or races. ✔
- Cause fixed minimally; every sibling in the recovery/journal family audited
  (full `transactionPayload` scan); paired-command and no-inverse paths untouched. ✔
- No collateral damage: no wire/schema/project-file change; `JournalBeginGuardTest`
  and full `RecordingRecoveryMenuTest` pass; `zene` builds. ✔
- No audio-thread allocation/locking/logging added; undo remains one honest recorded
  step; no control commands added (snapshot canary untouched). ✔
- feature_check PASS (exit 0, feature-check-5.log); file-length PASS only after
  compressing the new test helpers (464→<=500 code lines) without weakening asserts. ✔

- Sibling commands named by submit_check in the changed files
  (`record.arm_track, record.disarm_all, record.disarm_track, record.get_state,
  record.input_get_state, record.input_set, record.journal_begin,
  record.journal_finish, record.journal_update, record.midi_capture_commit,
  record.midi_capture_status, record.recovery_discard,
  record.recovery_get_state, record.recovery_place, record.recovery_restore`):
  each was checked against its `transactionPayload` call (full audit, this session).
  `record.recovery_place`/`record.recovery_restore`/`record.journal_begin`
  (overwrite path only) are the three fixed here. `record.journal_begin`'s normal
  paired-command inverse (`record.recovery_discard`, `applies:command`), 
  `record.journal_update`/`record.journal_finish` paired inverses, and the honest
  no-inverse records (`record.recovery_discard`, `record.arm_track`:
  `reversible=false`, empty op) are unchanged and remain consistent - they already
  name either an invokable command or honestly claim no inverse. Read-only verbs
  (`recovery_get_state`, `get_state`, input/capture status) record no transaction.
  No sibling was widened or altered beyond the three journal inverses.

## Other findings (not fixed here)
Same prose-in-inverse-op pattern exists outside the recovery family and should be a
separate, scoped job each (not widened into this fix):
- `src/core/ControlCommandsBounceLand.cpp:105` — `"remove the landed track and restore the source's mute"` (`bounce.land`, TrueInverse row at `ControlReversibilityTableLive.cpp:93`)
- `src/core/ControlCommandsStems.cpp:293` — `"remove the created tracks"`
- `src/core/ControlCommandsProjectArchive.cpp:428` already fixed this pattern for `project.relink` (comment at :430-434) — precedent for the `control.undo` naming used here.
- `src/core/ControlCommandsCollectMedia.cpp:251,305`, `src/core/ControlCommandsTrackRole.cpp:396` — prose ops with `reversible=true`.

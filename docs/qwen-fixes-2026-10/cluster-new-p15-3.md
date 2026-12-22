FIXED

# Cluster new-p15-3: an idempotent `track.set_solo` added an undo step

## Verdict and evidence

REAL, and worse than the finding describes in one direction: the no-op step did
not only "sit there", under the journal's one-step bound it evicted the real solo.

The finding's `src/core/ControlCommandsArrangement.cpp:416-419` is historical; the
handler is `setTrackSolo()` at `src/core/ControlCommandsArrangement.cpp:459`.

Before this change (base `8e48d6bd3`), on every call:

- `ControlCommandsArrangement.cpp:484-486` built a composite checkpoint of **every**
  song track and pushed it with `control::addUndoStep(step)`, unconditionally —
  before `track->setSolo(value)` (`:487`) and before anything compared `value` with
  `previous`.
- `ControlCommandsArrangement.cpp:496-509` always supplied a `__transaction`, so the
  call was always recorded as a change even when the flag did not move.
- `control::addUndoStep(QVector<JournallingObject*>)` forwards to
  `ProjectJournal::addJournalCheckPoint()` (`src/core/ControlReversibility.cpp:154-159`),
  which pushes a step unconditionally (`src/core/ProjectJournal.cpp:283-300`).
- The solo model itself does NOT journal an equal value:
  `AutomatableModel::setValue()` returns before `addJournalCheckPoint()` when the value
  is unchanged (`src/core/AutomatableModel.cpp:495-503`). So the only thing a no-op
  request recorded was that composite checkpoint.

Measured, not inferred: `test-1-red.log` ran the new regression test against that code
and failed with `Actual (undoDepth()): 4 / Expected (depth): 3` (EXIT=1), and the run
below a one-step cap (`test-7-reversed.log`) shows the second half: one `control.undo`
after an idempotent request left the track soloed, because the empty step had evicted
the solo's own step.

The user-visible path is the finding's `when`: Ctrl+Z is
`MainWindow::undo()` → `Engine::projectJournal()->undo()`
(`src/gui/MainWindow.cpp:1759-1762`), which pops the top step. With the empty step on
top, one press restored the state that was already there.

## What changed

One product file, `src/core/ControlCommandsArrangement.cpp`, one predicate:

- `const bool changes = value != previous;` (`:473`).
- the composite checkpoint is pushed only `if (changes)` (`:493-498`); `track->setSolo()`
  and the headless `toggleSolo()` are unchanged in effect (`setSolo` of an equal value
  is a no-op, and the toggle was already guarded by the same comparison).
- the `__transaction` is supplied only `if (changes)` (`:511-526`). The reply keeps the
  same `track` / `soloed` / `tracks` fields, so a client sees no difference.

Why the transaction had to be gated too — measured, not guessed: with only the
checkpoint gated, `test-2-green.log` failed with EXIT=1 and the typed refusal
`cannot undo 'track.set_solo' (class 'true_inverse'): ... no journal step was recorded
for this inverse ... there is no fallback: the change cannot be reversed`. `control.undo`
reads the newest transaction record (`undoLastCommand`,
`src/core/ControlCommandsControl.cpp:465-472`, then `answerIrreversibleTop`
`:423-429`) and refuses to step over a record it cannot reverse. A no-op that left a
record would have replaced an empty step with a blocked undo. With both gated, the call
records nothing at all, which
is the rule the registry already states for "a call that changed nothing ... records
nothing" (`changedNothing`, `src/core/ControlRegistry.cpp:322-333`): `step == 0`, no
`__transaction`, row class `TrueInverse` → `changed=false`, no record.

Undo stays one step: a request that changes the flag still pushes the ONE composite
checkpoint over every track and is still merged into one step by
`ControlRegistry::runHandler` (`ControlRegistry.cpp:541`), and `track.set_solo` has no
coalescing row (`R(...)`, `src/core/ControlReversibilityTableLive.cpp:117`).

## Test matrix

| Case | Covered by | Result |
|---|---|---|
| Normal path: a request that changes the flag | existing `trackMuteAndSoloReadBack`, `trackSetSoloRepeatedInHeadlessModeIsIdempotent`; the first solo of each new test | PASS (`test-4-ctest-green.log`, `test-6-family-green.log`) |
| The bug: an idempotent request adds a step, and the next undo spends itself on it | `trackSetSoloNoOpRequestLeavesNoUndoStep` | FAILs reversed (`test-7-reversed.log`), PASSes (`test-8-restored.log`) |
| The record: a no-op must not become the newest transaction (else `control.undo` refuses) | `trackSetSoloNoOpRequestKeepsTheChangeBeforeIt` (both directions: solo and unsolo) | FAILs reversed (7 vs 6 records), PASSes |
| Exhaustion: a one-step cap, where the empty step evicted the real solo | `trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo` | FAILs reversed (undo left the track soloed), PASSes |
| Failure path: an unknown track id | unchanged: `resolveTrack` returns the typed error at `:461-462`, before any checkpoint or transaction; covered by the existing typed-id tests of this file | no new path |
| Reconfiguration | `track.set_solo` is an `R()` row, not an `RC()` row, so the coalescing window cannot merge it; the journal's caps are the exhaustion case above | no new path |
| Audio thread | the handler runs through `ControlRegistry::runOnUiThread`; the change REMOVES a checkpoint loop from the no-op path and adds no allocation, lock, log or signal | no new realtime code |
| Supported-platform build | plain C++/Qt, no platform API, no Qt-6-only call added | built and ran on this box |

## Corrected existing test (not a weakened check)

`trackSetSoloNoOpRequestInvertsToTheStateItFound` asserted that an idempotent request
*writes a transaction* whose inverse names the state it found. That premise is what made
the empty step necessary: a record with no step above it blocks `control.undo`
(measured above). It is now `trackSetSoloNoOpRequestKeepsTheChangeBeforeIt`: the same
direction pair and the same "not `!value`" property, plus the new assertion that the
record count does not move (`transactionRecords()` before/after) — the no-op records
nothing, so the newest record is still the real change and names the state THAT change
found. Nothing was skipped, relaxed or deleted: the test is strictly stronger (it now
checks the record AND the count).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-3.r1/logs/`.
Every EXIT below is the last line of its log, except the `git diff` that wrote
`fix.patch`, whose exit was printed to the session (`DIFF_EXIT=0`) and whose 81-line
result is that file; its two applications are logged.

| Command | Log | EXIT |
|---|---|---|
| `{ cmake --build build --target ControlEditCommandsTest -j4; echo EXIT=$?; } > .../build-1.log 2>&1` (test only, no fix) | build-1.log | 0 |
| `{ ./ControlEditCommandsTest trackSetSoloNoOpRequestLeavesNoUndoStep; echo EXIT=$?; } > .../test-1-red.log 2>&1` (cwd `build/tests`) | test-1-red.log | 1 (depth 4 vs 3) |
| `{ cmake --build build --target zene ControlEditCommandsTest -j4; echo EXIT=$?; } > .../build-2-green.log 2>&1` (checkpoint gated only) | build-2-green.log | 0 |
| `{ ./ControlEditCommandsTest trackSetSoloNoOpRequestLeavesNoUndoStep; echo EXIT=$?; } > .../test-2-green.log 2>&1` | test-2-green.log | 1 (`control.undo` refused: record without a step) |
| `{ cmake --build build --target zene ControlEditCommandsTest -j4; echo EXIT=$?; } > .../build-3-green.log 2>&1` (final fix) | build-3-green.log | 0 |
| `{ ./ControlEditCommandsTest trackSetSoloNoOpRequestLeavesNoUndoStep trackSetSoloNoOpRequestKeepsTheChangeBeforeIt trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo; echo EXIT=$?; } > .../test-3-green.log 2>&1` | test-3-green.log | 0 |
| `{ ctest -R ControlEditCommandsTest --output-on-failure; echo EXIT=$?; } > .../test-4-ctest-green.log 2>&1` | test-4-ctest-green.log | 0 (1/1) |
| `{ cmake --build build --target ReversibilityUndoTest UndoHonestyStateTest UndoBoundsTest NoteNoOpEditUndoStepTest ControlNoteNoOpUndoTest ControlReversibilityTranscript -j4; echo EXIT=$?; } > .../build-4-family.log 2>&1` | build-4-family.log | 2 (the last name is not a build target; the five others built) |
| `{ ctest -R 'ReversibilityUndoTest\|UndoHonestyStateTest\|UndoBoundsTest\|NoteNoOpEditUndoStepTest\|ControlNoteNoOpUndoTest\|ControlEditCommandsTest' --output-on-failure; echo EXIT=$?; } > .../test-6-family-green.log 2>&1` | test-6-family-green.log | 0 (6/6) |
| `git diff -- src/core/ControlCommandsArrangement.cpp > .../fix.patch` | fix.patch | 0 (81 lines) |
| `{ git apply -R .../fix.patch; echo EXIT=$?; } > .../patch-ops-1.log 2>&1` | patch-ops-1.log | 0 |
| `{ cmake --build build --target zene ControlEditCommandsTest -j4; echo EXIT=$?; } > .../build-5-reversed.log 2>&1` | build-5-reversed.log | 0 |
| `{ ./ControlEditCommandsTest trackSetSoloNoOpRequestLeavesNoUndoStep trackSetSoloNoOpRequestKeepsTheChangeBeforeIt trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo; echo EXIT=$?; } > .../test-7-reversed.log 2>&1` | test-7-reversed.log | 3 (all three FAIL) |
| `{ git apply .../fix.patch; echo EXIT=$?; } > .../patch-ops-2.log 2>&1` | patch-ops-2.log | 0 |
| `{ cmake --build build --target zene ControlEditCommandsTest -j4; echo EXIT=$?; } > .../build-6-restored.log 2>&1` | build-6-restored.log | 0 |
| `{ ./ControlEditCommandsTest trackSetSoloNoOpRequestLeavesNoUndoStep trackSetSoloNoOpRequestKeepsTheChangeBeforeIt trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo; echo EXIT=$?; } > .../test-8-restored.log 2>&1` | test-8-restored.log | 0 (5 passed) |
| `{ FEATURE_CHECK_LOG_DIR=.../logs/gates-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-3; echo EXIT=$?; } > .../gates-1.log 2>&1` | gates-1.log | 0 (`RESULT: PASS`, 8/8 rows PASS) |

## Self-check

1. **Regression fails reversed, passes restored.** Reversed (`test-7-reversed.log`,
   EXIT=3): `trackSetSoloNoOpRequestLeavesNoUndoStep` 4 vs 3, `...KeepsTheChangeBeforeIt`
   7 vs 6 records, `...UnderAOneStepCapKeepsTheRealSolo` left the track soloed. Restored
   (`test-8-restored.log`, EXIT=0): all three PASS. Both directions were built
   (`build-5-reversed.log`, `build-6-restored.log`, each EXIT=0) after the patch was
   reversed (`patch-ops-1.log` EXIT=0) and re-applied (`patch-ops-2.log` EXIT=0).
2. **Deterministic.** The tests drive `track.add`, `track.set_solo`, `control.undo_depth`,
   `control.transactions` and `control.undo` directly, in one thread; no sleep, no clock,
   no thread. The only state they change outside their own tracks is the journal's count
   cap in the exhaustion test, which a `qScopeGuard` restores to
   `ProjectJournal::MAX_UNDO_STATES`.
3. **Cause and complete.** The cause is the unconditional composite checkpoint plus the
   unconditional transaction in the one handler; both are now gated by the same
   `changes` predicate, and `setSolo`/`toggleSolo` keep their previous effect. Callers:
   `registerTrackSetSolo` (`ControlCommandsArrangement.cpp:551`, handler bound at `:570`)
   is the only caller of `setTrackSolo`; the GUI entry points
   (`src/gui/shell/InspectorPanel.cpp:381`) and the agent socket both reach it through
   the registry, so both get the fix. Siblings in the changed file:
   `track.set_solo` is fixed; `track.set_mute` (`:441-442`) and `track.rename`
   (`:395-396`) have the same pre-checkpoint shape and are NOT touched here — see
   `## Other findings`. `track.add`, `track.remove`, `track.get_state`,
   `track.set_arm`, `track.set_arm_many` and the remaining `track.*` commands are in
   other files and unaffected: none of them compares a requested value with the current
   one after a checkpoint (`set_arm_many` already reports only the tracks it changed and
   refuses a batch with nothing to change — the existing
   `trackSetArmManyReportsOnlyTheTracksItChanged` in this same test binary).
4. **No collateral damage.** The reply shape is unchanged (`track`, `soloed`, `tracks`;
   `__transaction` is stripped from replies either way), a real solo still records ONE
   composite step that one Ctrl+Z reverses (existing tests + `trackMuteAndSoloReadBack`),
   and no limit or check was added. Old projects and saved data are untouched: nothing
   here reads or writes project XML. A no-op no longer marks the song modified or writes
   a `<z:change>` provenance entry — that is the same defect (a request that changed
   nothing claiming a change), not a separate behaviour change.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the reversed run above is the proof
   the defect is real on this branch.
6. **Sibling commands in the changed file** (`track.*` group): `track.set_solo` is the
   fixed one. `track.set_mute` and `track.rename` are the two with the same shape and are
   left alone and reported below. `track.add`, `track.remove`, `track.get_state`,
   `track.set_arm`, `track.set_arm_many`, `track.list`, `track.move`, `track.set_*`
   (color/icon/delay/folder/locked/routing/monitor/role/spacer/visible/pinned/...),
   `track.preset_*`, `track.folder_*`, `track.version_*`, `track.visibility_*`,
   `track.drum_rack*`, `track.articulations*`, `track.input_transform_*`,
   `track.flatten`, `track.overview`, `track.midi_out`, `track.add_to_new_bus`: not
   affected — they are separate handlers in separate files, none of them pushes a
   checkpoint for a request that changes nothing (they either always change something or
   refuse typed before writing).

## Other findings

- `track.set_mute` has the same defect: `src/core/ControlCommandsArrangement.cpp:441`
  pushes the mute model's checkpoint before `setMuted(value)` (`:442`), and
  `AutomatableModel::setValue` skips journalling an equal value
  (`src/core/AutomatableModel.cpp:495-503`), so an idempotent
  `track.set_mute` leaves a checkpoint that restores the state it found. The same
  transaction gate as here is needed, because a record for it would be the same
  `control.undo` blocker. Not changed: a separate command and a separate finding.
- `track.rename` too: `src/core/ControlCommandsArrangement.cpp:395-396` checkpoints the
  whole track before `setName(name)` without comparing with `track->name()`.
- `control.undo`'s refusal (by design, `src/core/ControlCommandsControl.cpp:409-420`)
  makes any no-op that records a transaction block the whole undo stack; a handler that
  can be idempotent must therefore record nothing. That is the rule this fix follows and
  the reason the existing `trackSetSoloNoOpRequestInvertsToTheStateItFound` expectation
  could not survive.

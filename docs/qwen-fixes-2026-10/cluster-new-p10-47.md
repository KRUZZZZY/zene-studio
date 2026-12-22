ALREADY-FIXED

# Cluster new-p10-47: Failed restore commands may leave phantom undo actions

new-p10-47: ALREADY-FIXED

## Decision and evidence

The finding said `plugin.state_load` (`src/core/ControlCommandsPluginState.cpp`) and
`project.restore_revision` (`src/core/ControlCommandsProjectFiles.cpp`) called
`addUndoStep` before a fallible restore, leaving a phantom undo step on failure.
On this branch both handlers already restore FIRST and register the step only on
success, and the ControlRegistry additionally rolls back any step a failed
mutating handler leaves behind. Two independent mechanisms, so the phantom step
cannot survive.

- `src/core/ControlCommandsPluginState.cpp:201` — `controlRestoreDeviceState(handle, bytes)`;
  `:202` — `if (!restored.ok) { return restored; }`;
  `:203` — `control::addUndoStep(...)`. Comment at `:197-200` states the intent
  ("the step is registered only once the load has succeeded"). The handler's
  `cmd.mutating = true` is at `:163`.
- `src/core/ControlCommandsProjectFiles.cpp:377` —
  `if (!control::restoreProjectRevision(target, revision, &error))`;
  `:379` — `return ControlResult::failure(ControlErrorKind::NotFound, error);`;
  `:393` — `control::addUndoStep(...)`. Comment at `:367-373` (Luna cluster 5737)
  states the intent. Pre-restore captures are still taken first:
  `liveExisted` at `:376`, `restoredSha` (by content) at `:387`.
- Siblings match: `openFileInInstrument` in the same file restores the previous
  state and returns at `:282-283` before `addUndoStep` at `:289`;
  `applyRestore` in `src/core/ControlCommandsRevisions.cpp:459` returns on
  `!restoreTimelineRevision(...)` before `recordRestoreUndoStep` at `:461`
  (comment at `:440-445`, Luna cluster 4877).
- Registry guarantee: `settledStepSerial` in `src/core/ControlRegistry.cpp:414-421`
  (cluster 4039) rolls back the top step of a failed mutating call via
  `ProjectJournal::rollBackTopStep()` before coalescing/recording. Both commands
  are mutating, so even a pre-restore `addUndoStep` would be removed.
- Existing regression tests (already registered, already in the tree):
  `tests/src/core/ReversibilityUndoTest.cpp:346` `aFailedStateLoadRecordsNoUndoStep`
  (depth unchanged after a refused `plugin.state_load`) and
  `tests/src/core/RevisionTimelineTestParts2.h:153`
  `aFailedRestoreRecordsNoUndoStep` (missing revision 1: NotFound, depth and
  file bytes unchanged).
- Falsification proof (this session): I temporarily re-injected the historical
  bug — an `addUndoStep` before the fallible restore in both handlers — rebuilt,
  and `RevisionTimelineTest::aFailedRestoreRecordsNoUndoStep` still PASSED
  (exit 0, `test-red-final.log`), because the registry's failed-handler rollback
  removes the step. A faithful move of the whole existing `addUndoStep` block
  does not compile for `project.restore_revision`: its redo closure captures
  `restoredSha`, which is computed from the restored live file at
  `src/core/ControlCommandsProjectFiles.cpp:387` and cannot exist before the
  restore (`build-red2.log`, EXIT 2) — i.e. the ordering is structural, not a
  convention. `aFailedStateLoadRecordsNoUndoStep` is SKIPPED on this box
  ("this build exposes no loadable built-in instrument",
  `ReversibilityUndoTest.cpp:349`); its assertion is the same depth comparison
  as the running revision test's, and the injection in `plugin.state_load`
  compiled and was covered by the same registry rollback path
  (`ControlRegistryFailedEditTest` green, below).

No product change was needed and none was made. The injection was reverted
(`git apply -R .../fix.patch`, EXIT 0); `git status` is clean apart from this
report.

## Commands and EXIT codes (logs in ~/.config/kads/zene/state/runs/new-p10-47.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build --target ReversibilityUndoTest RevisionTimelineTest -j4 > logs/build-1.log 2>&1` | 0 |
| green ctest | `ctest -R 'ReversibilityUndoTest\|RevisionTimelineTest' --output-on-failure > logs/test-green-1.log 2>&1` (from build/tests): 2/2 Passed | 0 |
| inject bug (real closures) | edit both handlers to call addUndoStep before the restore | — |
| build faithful injection | `cmake --build build --target ReversibilityUndoTest RevisionTimelineTest -j4 > logs/build-red2.log 2>&1` — does not compile: `'restoredSha' is not captured` | 2 |
| revert | `git checkout -- src/core/ControlCommandsPluginState.cpp src/core/ControlCommandsProjectFiles.cpp` | 0 |
| inject minimal phantom step | `addUndoStep([]() {}, []() {});` before `restoreProjectRevision`; full real closure before `controlRestoreDeviceState` in plugin.state_load | — |
| build | `cmake --build build --target ReversibilityUndoTest RevisionTimelineTest -j4 > logs/build-red.log 2>&1` | 0 |
| red ctest | `ctest -R 'ReversibilityUndoTest\|RevisionTimelineTest' --output-on-failure > logs/test-red-1.log 2>&1`: 2/2 Passed (phantom step rolled back) | 0 |
| direct runs | `./RevisionTimelineTest aFailedRestoreRecordsNoUndoStep` → PASS; `./ReversibilityUndoTest aFailedStateLoadRecordsNoUndoStep` → SKIP (no loadable built-in instrument) | 0 |
| proof patch | `git diff -- src/core/ControlCommandsPluginState.cpp src/core/ControlCommandsProjectFiles.cpp > logs/fix.patch` | 0 |
| red via patch | build (build-red-final.log, EXIT 0) + `./RevisionTimelineTest aFailedRestoreRecordsNoUndoStep > logs/test-red-final.log` → PASS | 0 |
| un-inject | `git apply -R logs/fix.patch` | 0 |
| green via patch | build (build-green2.log, EXIT 0) + `./RevisionTimelineTest aFailedRestoreRecordsNoUndoStep > logs/test-green-final2.log` → PASS | 0 |
| final build | `cmake --build build --target ReversibilityUndoTest RevisionTimelineTest ControlRegistryFailedEditTest -j4 > logs/build-green-final.log 2>&1` | 0 |
| final ctest | `ctest -R 'ReversibilityUndoTest\|RevisionTimelineTest\|ControlRegistryFailedEditTest' --output-on-failure > logs/test-verify.log 2>&1`: 3/3 Passed | 0 |
| gates | `python3 .../feature_check.py <worktree> > logs/feature-check.log 2>&1`: RESULT: PASS (0 changed files) | 0 |

## Self-check

- **Decision backed by evidence:** ALREADY-FIXED. The code cites are above;
  the behaviour was executed this session (`test-verify.log`, EXIT 0, 3/3) and
  the historical bug shape was re-injected and shown harmless (rollback).
- **Fails-without-fix test:** not applicable to an ALREADY-FIXED verdict — there
  is no product diff to revert. The equivalent falsification was run: with the
  bug re-injected (`fix.patch` applied, rebuild EXIT 0) the regression test
  still passes because `settledStepSerial`
  (`src/core/ControlRegistry.cpp:414-421`) rolls the phantom step back. The
  tests that encode the contract are the pre-existing
  `aFailedStateLoadRecordsNoUndoStep` (`ReversibilityUndoTest.cpp:346`, skipped
  on this box — no loadable built-in instrument) and
  `aFailedRestoreRecordsNoUndoStep` (`RevisionTimelineTestParts2.h:153`, runs
  and passes). Both are deterministic: no sleeps, threads or timestamps.
- **At the cause and complete:** nothing was changed, so no sibling can be
  inconsistent. The three restore handlers were all read and all restore first:
  `plugin.state_load` (`ControlCommandsPluginState.cpp:201-203`),
  `project.restore_revision` (`ControlCommandsProjectFiles.cpp:377-393`),
  `revisions.restore` (`ControlCommandsRevisions.cpp:459-461`), plus
  `plugin.open_file` (`ControlCommandsPluginState.cpp:280-289`).
- **No collateral damage:** no file changed; saved data, limits and behaviour
  are untouched. No new control command (no canary risk); undo stays one honest
  step (the handlers push exactly one step, only on success).
- **Realtime:** no audio-thread code touched. The handlers and registry run on
  the control/UI side.
- **Gates:** `feature_check.py` RESULT: PASS, EXIT 0 (`feature-check.log`).

## Other findings

- `aFailedStateLoadRecordsNoUndoStep` (ReversibilityUndoTest.cpp:346) SKIPs on
  this box, so the `plugin.state_load` half of this contract has no running
  regression coverage here; it passes wherever a built-in instrument is
  loadable. Worth a note to whoever owns test-plugin provisioning, not fixed
  here (out of scope for this unit).
- The handlers' "register only after success" ordering is now belt-and-braces
  with the registry's failed-call rollback (cluster 4039). Either alone prevents
  the phantom; keeping both is harmless and the handler-side ordering also keeps
  the pre-restore snapshot (`m_pendingSnapshot` handed to the step at push time)
  honest. No action proposed.

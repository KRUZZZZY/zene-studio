FIXED

## Verdict and cause

REAL. `track.set_spacer` left a recorded undo step but described no transaction, so the registry's fallback row named neither the state that step puts back nor an inverse.

- `src/core/ControlCommandsTrackSpacers.cpp:63-73` at HEAD (pre-fix, the finding's `line: 70` is exactly the `addUndoStep` there): `setSpacer` read `before`, applied the spacer, called `addUndoStep(...)` at `:70` and returned `ControlResult::success(spacerJson(track))` at `:73` — the reply carried the new state only, and no `__transaction`.
- `src/core/ControlRegistry.cpp:623-642`: a handler that supplies no `__transaction` takes the `recorded.isEmpty()` branch. It fills `command`, `step`, `cls` and `mechanism`, but `before` and `inverse` stay default-constructed (`honest` is a bare `Transaction`), and `provenance::recordChange` gets an empty before-state (`:640`).
- `src/core/ControlTransactions.cpp:140-141`: `transactions()` publishes exactly `tx.before` and `tx.inverse` per record, so `control.transactions` reported `before: {}` and `inverse: {}` for the spacer edit.
- `src/core/ControlReversibilityTableW3Library.cpp:123-124` is the contract the record has to match: `track.set_spacer` is `true_inverse`, reversible, mechanism "action checkpoint: the recorded undo step puts the previous spacer back". A record that does not say which spacer that was does not describe its own step.
- `src/core/ControlSchema.cpp:245-247`: `finishResult` strips `__transaction` from the wire result, so the finding's "the reply gives its new state but not its reversibility" is the surface's design for every command — the reversibility record is `control.transactions`, and that is where the defect is visible (same reading as `docs/qwen-fixes-2026-10/cluster-3776.md`). The missing row content, not the stripping, is the bug; the test asserts both facts.

The observed RED output is exactly that empty before-state: `Actual (before.value(...\"track\").toString()): ""` / `Expected (id): "trk-9"` (log `002-test-red.log`, `011-test-4b-red.log`).

## Fix

`src/core/ControlCommandsTrackSpacers.cpp` — the handler now describes its own edit, as every other action-checkpoint command in this tree does (`ControlCommandsBounceLand.cpp:103-108`, `ControlCommandsBusFreeze.cpp:163`):

- `:60-64` `priorSpacerJson()` — the prior spacer state, keyed as the reply keys the state it leaves: `track`, `height`, `label`.
- `:77-88` — the reply object is built once; when the spacer actually changed (the same condition that records the undo step) it gains `__transaction` = `transactionPayload(before, "control.undo", {}, true, "action checkpoint: the recorded undo step puts the previous spacer back")`. A call that changes nothing still records nothing, so `changedNothing()` (`ControlRegistry.cpp:322-336`) keeps suppressing a no-op record.
- No command id, description, argument or result schema changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move, and no header changed.

## Regression test

`tests/src/core/ArrangingSpacerReferenceTest.cpp:134-174` `aSpacerEditRecordsItsPriorStateForUndo` (the existing test file for the area). It sets a spacer to `24/"A"`, edits it to `40/"B"`, then asserts on the newest `control.transactions` row: command `track.set_spacer`, class `true_inverse`, `reversible: true`, `before` = `{track: trk-N, height: 24, label: "A"}`, `inverse.op` = `control.undo`, non-empty `mechanism`; then that one `control.undo` restores `24/"A"`; then that a `NotFound` call adds no record.

## Commands and results

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-22.r1/logs/`. Builds ran in the worktree, ctest in `build/tests`. Every command is unpiped; the exit code is `echo EXIT=$?` after the redirect.

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | 0 | `001-build-red.log` |
| `ctest -R '^ArrangingSpacerReferenceTest$' --output-on-failure` | 8 | `002-test-red.log` — RED: new test fails on the empty `before` |
| `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | 0 | `003-build-green.log` — rebuilt `core/ControlCommandsTrackSpacers.cpp.o` |
| `ctest -R '^ArrangingSpacerReferenceTest$' --output-on-failure` | 0 | `004-test-green.log` — 100% tests passed out of 1 |
| `./ArrangingSpacerReferenceTest aSpacerEditRecordsItsPriorStateForUndo` | 0 | `005-slot-green.log` — `Totals: 3 passed, 0 failed` |
| `ctest -N -R 'Arranging\|LibraryMenus'` | 0 | `006-list-family.log` — 406, 407, 496 |
| `cmake --build build --target zene ArrangingCatchUpTest LibraryMenusTest -j4` | 0 | `007-build-family.log` |
| `ctest -R '^(ArrangingCatchUpTest\|ArrangingSpacerReferenceTest\|LibraryMenusTest)$' --output-on-failure` | 8 | `008-test-family.log` — `ArrangingSpacerReferenceTest` and `LibraryMenusTest` pass; `ArrangingCatchUpTest` fails for two environment reasons (see Other findings) |
| `git diff -- src/core/ControlCommandsTrackSpacers.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | product-only patch written (41 lines) and reversed |
| `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | 0 | `010-build-4b-red.log` |
| `ctest -R '^ArrangingSpacerReferenceTest$' --output-on-failure` | 8 | `011-test-4b-red.log` — the test fails again with the product fix removed |
| `ctest -R '^ArrangingCatchUpTest$' --output-on-failure` | 8 | `012-test-4b-catchup.log` — the same two `ArrangingCatchUpTest` failures WITHOUT my product change: pre-existing |
| `git apply .../logs/fix.patch` | 0 | product fix restored |
| `cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | 0 | `013-build-4b-green.log` |
| `ctest -R '^ArrangingSpacerReferenceTest$' --output-on-failure` | 0 | `014-test-4b-green.log` — 100% tests passed out of 1 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `015-feature-check.log` — `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (product hunk only, `git apply -R fix.patch`): `010-build-4b-red.log` exit 0, `011-test-4b-red.log` exit 8 with `FAIL! : ...aSpacerEditRecordsItsPriorStateForUndo()` at `ArrangingSpacerReferenceTest.cpp(159)`. Restored (`git apply fix.patch`): `013-build-4b-green.log` exit 0, `014-test-4b-green.log` exit 0. The pre-fix RED run is `002-test-red.log` exit 8.
- **The test is deterministic.** No wall clock, no sleep, no thread: it drives `ControlRegistry::invoke` on the UI thread and reads the states in order (`24/"A"` → `40/"B"` → undo → `24/"A"`). The one time-dependent field of a record (`at`, ISO date) is not read; the assertions are on `command`, `class`, `reversible`, `before`, `inverse.op`, `mechanism`.
- **The fix is at the cause and complete.** Callers of the changed handler: `LibraryCommandMenus.cpp:269,273` dispatch `track.set_spacer` through the registry, so both the "Edit/Add Spacer Below" and "Remove Spacer Below" entries reach the same handler and get the payload (`LibraryMenusTest` passes in `008-test-family.log`). The only product caller of `TrackSpacers::setSpacer` is this handler's `apply()` (`ControlCommandsTrackSpacers.cpp:52-55`); nothing else writes spacers. The sibling `track.spacers` is a read (`ControlReversibilityTableW3Library.cpp:125`), records nothing, and is unchanged. The wider type the value flows into is `ControlRegistry::Transaction::before` (a `QJsonObject`) which also feeds `provenance::recordChange`/`targetFrom` (`ProvenanceSection.cpp:115-123`): the record now names `trk-N` as the change's target instead of nothing, which is the intended provenance behaviour. `arrangement.nudge`-style wrappers do not call this command; nothing else had to change.
- **No collateral damage.** No header, save/load, schema or command id changed (`git status --short` before the commit lists only the product file and the test). The `<track-spacers>` writer/reader is untouched, and the whole `ArrangingSpacerReferenceTest` binary — including its save-and-reload slots `aSpacerIsOneStepAndSurvivesASave`, `aLoadedSpacerLabelIsLimited` and `aProjectWithoutSpacersWritesNone` — exits 0 in `004-test-green.log` and `014-test-4b-green.log`, with `005-slot-green.log` reporting `0 failed, 0 skipped` for the driven slots. No limit or check was added, so no other caller can be refused by it; the record grows by a few dozen bytes against the unchanged `MaxTransactionBytes`. The full ctest suite was not run in this session: the collateral evidence is the untouched loader, the family run above, and those save/reload slots.
- **Undo and realtime.** The handler still records exactly one journal action step and the reply's payload adds none — the test drives one `control.undo` and lands on the prior spacer, and `aSpacerIsOneStepAndSurvivesASave` still undoes a first edit to "no spacer". `TrackSpacers` is UI-thread state written only by this command (`include/TrackSpacers.h:44`); nothing in the render path reads it, and the added `QJsonObject` work runs in the control thread inside the handler, never in `processImpl`/`play`/`renderPeriod`. No new command, so `ControlCommandsSnapshot` is unmoved.
- **ALREADY-FIXED / FALSE-POSITIVE branch.** Not taken; the verdict is FIXED. The fallback record this finding describes was present on this branch at `src/core/ControlRegistry.cpp:623-642` before the fix, as the RED run shows.

## Other findings

- `ArrangingCatchUpTest` fails on this machine in both states (with and without my change): `newDocumentsCarryTheirTypesTemplate` cannot write `/home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt`, and `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` finds no `tripleoscillator` plug-in (`008-test-family.log`, `012-test-4b-catchup.log`). Environment, not this fix; I did not set `LMMS_PLUGIN_DIR`.
- `ArrangingSpacerReferenceTest::theReferenceCopiesDevices` already contained a `QSKIP` for missing effect plug-ins before this job; I added none and left it as it is.

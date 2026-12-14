FIXED

# Cluster new-p19-1-port: unchanged patch wiring still gets a reversible transaction

Hand-port (round 3) of the accepted fix on `bugs/qwen-new-p19-1` (commit `6c596e2a21`), in three disjoint pieces rather than a cherry-pick, per the round-2 diagnostic: (1) only the `src` hunk of `6c596e2a21`; (2) the regression slot hand-inserted as the LAST slot before `private:` in `tests/src/core/PatcherCommandsTest.cpp` (after the slot ending at line 912), preserving the last-slot invariant; (3) the `tests/upstream-modifications.txt` registration line appended at the current EOF (line 6587 of the pre-edit file) rather than the drifted `:6307` context of the original patch.

BUG 9 is real. `patcher.set_wiring` computed `changed` after the write and then attached its reversible transaction regardless of that value, so re-applying the wiring a chain already had recorded a reversible no-op **on top of** the last real edit. `control.undo` reads the top record, so the next undo restored the wiring that was already in force and the real edit stayed. The fix returns the same result without the transaction when `changed` is false; the registry already treats a Snapshot row that replies `changed:false` with no transaction and no journal step as changing nothing, so the one seam is the handler.

## Evidence (file:line, current tree)

- `src/core/ControlCommandsPatcherEdit.cpp:398-399` computes `changed` = authored/derived flip OR effective wiring differs. Correct as it stood.
- `src/core/ControlCommandsPatcherEdit.cpp:426-435` builds and attaches the `transactionPayload(..., "patcher.set_wiring", inverseArgs, true, ...)` — reached now only past the early return.
- Fix: `src/core/ControlCommandsPatcherEdit.cpp:408` — `if (!changed) { return ControlResult::success(result); }` before the transaction is built (comment at `:400-407`). The result object is otherwise identical; only the private `__transaction` key is dropped.
- Regression: `tests/src/core/PatcherCommandsTest.cpp` slot `reapplyingTheWiringItAlreadyHasRecordsNoUndoStep()` (comment at line 914, function at line 923, the last slot before `private:` at line 968; failure point `PatcherCommandsTest.cpp:952`). Helpers reused unchanged: `appliedWiring` (`:964` pre-edit numbering), `channel()`, `readState()`, `inputTo`, plus `ControlRegistry::lastTransaction()` / `transactionsReport()`.
- Registration: `tests/upstream-modifications.txt` last line names this slot and cluster.
- No new command, no schema change: `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched and its canary does not move.

## Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| Normal | real edit (derived → authored) records one reversible step; repeating the SAME wiring and output replies `changed:false`, records nothing, and leaves the top record the real edit's | new slot, `QVERIFY2(registry->transactionsReport() == records)` at `PatcherCommandsTest.cpp:952` |
| Normal, undo | after the no-op, `control.undo` takes the REAL edit back (chain derived again) | new slot |
| Failure / refusal | unknown ref, cycle, unreachable output, junk args: typed refusal, nothing written, nothing recorded | existing `refusalsWriteNothing()`, `aPresentButInvalidPortIsRefusedRatherThanBecomingPortZero()`, `aChainWithNoGraphRefusesAnEdit()` — all still PASS |
| Reconfiguration | clearing an authored wiring to the derivation (real change) and authoring an identical authored wiring (`changed:true`) keep their records | existing `anEmptyWiringRestoresTheDerivedRoute()`, `switchingToAnIdenticalAuthoredWiringReportsChanged()` — PASS |
| Exhaustion | not applicable: no bounded resource added or consumed; the new slot compares the whole `transactionsReport()` across the no-op, so an eviction would fail it | new slot |
| Audio thread | no audio-path file touched; the changed lines run in the control-thread handler | existing `aPatchedBlockAllocatesNothing()` — PASS |
| Platforms | Qt JSON + one early return; no new API, no Qt-6-only call, no POSIX path | build logs below |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-1-port.r3/logs`. `cmake`/`git` ran from the worktree root, `ctest` from `build/tests`. Every command's EXIT is recorded unpiped in its log run.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (slot only, no fix) | `cmake --build build --target PatcherCommandsTest -j4` | 0 | `build-1.log` |
| RED run (no fix) | `ctest -R PatcherCommandsTest --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log` |
| GREEN build (fix) | `cmake --build build --target zene PatcherCommandsTest -j4` | 0 | `build-2-green.log` |
| GREEN run (fix) | `ctest -R '^PatcherCommandsTest$' --output-on-failure` | 0 | `test-2-green.log` |
| 4b save product diff | `git diff -- src/core/ControlCommandsPatcherEdit.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b revert product change | `git apply -R .../logs/fix.patch` | 0 | (shell) |
| 4b rebuild reverted | `cmake --build build --target zene PatcherCommandsTest -j4` | 0 | `build-3-reverted.log` |
| 4b run reverted | `ctest -R '^PatcherCommandsTest$' --output-on-failure` | 8 | `test-3-reverted-red.log` |
| 4b re-apply fix | `git apply .../logs/fix.patch` | 0 | (shell) |
| Family build | `cmake --build build --target zene PatcherCommandsTest PatcherCanvasTest PatcherWiringPersistenceTest ControlRegistryTest ControlRegistryNestingTest ReversibilityUndoTest ReversibilityContractTest UndoBoundsTest UndoHonestyTest UndoHonestyStateTest NoteNoOpEditUndoStepTest ControlNoteNoOpUndoTest ControlChainPresetTest -j4` | 0 | `build-4-family.log` |
| Family run | `ctest -R '^(PatcherCommandsTest\|PatcherCanvasTest\|PatcherWiringPersistenceTest\|ControlRegistryTest\|ControlRegistryNestingTest\|ReversibilityUndoTest\|ReversibilityContractTest\|UndoBoundsTest\|UndoHonestyTest\|UndoHonestyStateTest\|NoteNoOpEditUndoStepTest\|ControlNoteNoOpUndoTest\|ControlReversibilityTranscript\|ControlUndoStructuralTranscript\|ControlChainPresetTest)$' --output-on-failure` | 8 | `test-4-family.log` (14/15 pass; `ControlChainPresetTest` fails pre-existing — see below) |
| ChainPreset alone (fix) | `ctest -R '^ControlChainPresetTest$' --output-on-failure` | 8 | `test-5-chainpreset-alone.log` |
| ChainPreset alone (fix reverted) | `git apply -R fix.patch` (0), rebuild (0, `build-5-chainpreset-reverted.log`), same ctest | 8 | `test-6-chainpreset-reverted.log` |
| Restored build | `cmake --build build --target zene PatcherCommandsTest -j4` | 0 | `build-7-restored.log` |
| Restored GREEN run | `ctest -R '^PatcherCommandsTest$' --output-on-failure` | 0 | `test-7-restored-green.log` |
| Gates (3 product/test files) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| Gates (4 files, + this report) | same command | 0 | `gates-2.log` |

**RED (test-1-red.log, fix absent):**
```
FAIL!  : PatcherCommandsTest::reapplyingTheWiringItAlreadyHasRecordsNoUndoStep() 'registry->transactionsReport() == records' returned FALSE. (re-applying the wiring already in force recorded a transaction)
   Loc: [../../tests/src/core/PatcherCommandsTest.cpp(952)]
Totals: 17 passed, 1 failed, 0 skipped, 0 blacklisted
EXIT=8
```

**RED with the product change reverted (test-3-reverted-red.log):** identical failure at `PatcherCommandsTest.cpp(952)`, `Totals: 17 passed, 1 failed`, `EXIT=8`.

**GREEN (test-2-green.log and test-7-restored-green.log):** `100% tests passed out of 1`, `EXIT=0`.

**Family (test-4-family.log):** 14 of 15 pass (`PatcherCommandsTest`, `PatcherCanvasTest`, `PatcherWiringPersistenceTest`, `ControlRegistryTest`, `ControlRegistryNestingTest`, `ReversibilityUndoTest`, `ReversibilityContractTest`, `UndoBoundsTest`, `UndoHonestyTest`, `UndoHonestyStateTest`, `NoteNoOpEditUndoStepTest`, `ControlNoteNoOpUndoTest`, `ControlReversibilityTranscript`, `ControlUndoStructuralTranscript`), EXIT=8 only because `ControlChainPresetTest` fails. That failure is pre-existing on this base and unrelated: it fails identically with the fix reverted (`test-6-chainpreset-reverted.log`, EXIT=8, same `FAIL! ...anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes() '!source.isEmpty()' returned FALSE. (could not create an instrument track)` at `ControlChainPresetTest.cpp(689)`); the test file never calls `patcher.set_wiring`, and its sibling slots report `SKIP ... this build exposes no loadable built-in instrument`.

## Gates (`gates-1.log` and, with the report added, `gates-2.log`; exit codes unpiped)

```
feature-check kads-new-p19-1-port (base f014192e8, 3 changed files in gates-1 / 4 in gates-2; logs in .../build/feature-check)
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

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted: `git apply -R fix.patch` (EXIT 0), rebuild (EXIT 0, `build-3-reverted.log`), `ctest -R '^PatcherCommandsTest$'` → **EXIT 8**, `FAIL! ... reapplyingTheWiringItAlreadyHasRecordsNoUndoStep()` at `PatcherCommandsTest.cpp(952)` (`test-3-reverted-red.log`). Restored: `git apply fix.patch` (EXIT 0), rebuild (EXIT 0, `build-7-restored.log`), same ctest → **EXIT 0** (`test-7-restored-green.log`). The initial RED (slot only, no fix ever applied) also gave EXIT=8 (`test-1-red.log`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It drives `ControlRegistry::invoke` synchronously on the test thread and reads the recorded records (`ControlRegistry::transactionsReport()`, `lastTransaction()`) plus the reply's `changed` flag; there is no thread, timer or sleep involved. No skip was added (`QSKIP`/`QEXPECT_FAIL` absent; totals show `0 skipped`).
3. **The fix is at the cause and complete: every caller and sibling checked.** `patcher.set_wiring` has one handler (`ControlCommandsPatcherEdit.cpp` `setWiring`) and one registration (same file, `registerPatcherEditCommands`, called from `ControlCommandsPatcher.cpp`); the GUI Chain Canvas dispatches the same command (`applyWiring`/`resetWiring` in `PatcherCanvas.cpp`), so the menu, keyboard and agency paths all reach this one handler. The sibling read `patcher.get_state` is a `NotMutating` row with no transaction-building branch, untouched (its test passes). The registry side needed no change: `changedNothing` already covers a Snapshot row that replies `changed:false` with no payload, and the same seam was used for `script.set_memory_budget`. The early return is after `previous`/`changed` are inserted, so `changed:true` calls keep their record exactly as before (existing `controlUndoRestoresTheWiring()`, `switchingToAnIdenticalAuthoredWiringReportsChanged()` pass).
4. **No collateral damage.** The client-visible result is byte-identical except the private `__transaction` key, which `finishResult` strips from every wire reply anyway. No serialization, model, save or load code is touched, so old projects load exactly as before; no limit or check was added. Family: 14/15 pass; the one failure (`ControlChainPresetTest`, instrument-track creation) fails identically with the fix reverted (EXIT=8 both ways, `test-5`/`test-6` logs) — pre-existing on this base, not caused by this change.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The pre-fix behaviour was observed in `test-1-red.log` and `test-3-reverted-red.log` (a no-op set_wiring changed `transactionsReport()`), not merely read. On this branch the fix was absent before this round (`git diff` showed no `changed` early return; `6c596e2a21` is only on `bugs/qwen-new-p19-1`).
6. **Undo and reversibility.** A real edit still records exactly one Snapshot record with `applies: command` (`controlUndoRestoresTheWiring()` passes), and a no-op records nothing, so `control.undo` still spends its single step on the last honest edit — asserted end-to-end in the new slot.
7. **Realtime.** No render-path code is touched: the diff is one control-thread handler early return and one test. `aPatchedBlockAllocatesNothing()` still passes, and no allocation, lock, wait, log or signal was added on the audio thread.
8. **Portability.** The added code is a `bool` and a `return`; no new API, no Qt-6-only call, no absolute POSIX path. The changed translation unit compiles clean in the configured build.
9. **Registration and gates.** `tests/upstream-modifications.txt` gained the slot's line at EOF (file ends with a newline); `feature_check.py` RESULT: PASS, EXIT=0 (`gates-1.log`, and `gates-2.log` with the report added).

## Other findings

- `patcher.set_wiring` still calls `EffectChain::setPatchWiring()` for an unchanged wiring. That is a cost, not a correctness defect, and outside this finding.
- `ControlChainPresetTest` fails on this base with and without this fix (`could not create an instrument track`, `ControlChainPresetTest.cpp(689)`; sibling slots SKIP for `no loadable built-in instrument`). Pre-existing environment/base issue, not fixed here.
- Other command handlers attaching `__transaction` unconditionally were not audited: each needs its own reproduction. Out of scope here.

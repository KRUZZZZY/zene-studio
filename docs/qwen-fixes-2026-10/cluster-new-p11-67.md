FALSE-POSITIVE

new-p11-67: FALSE-POSITIVE

Finding (line numbers historical): `ControlRegistry::stampContract()` clears a handler's `reversible` claim only for `Irreversible` rows, so a `snapshot` row whose table entry says `reversible=false` can still be recorded as reversible when its handler reports `true`. Proposed fix: clamp handler claims against `entry->reversible` for every class.

The finding is not a defect. The row's `reversible` field is a **default verdict for a call that succeeds**, not a ceiling, and every snapshot row that declares `false` either claims `false` itself or documents the per-call `true` that its handler records. The proposed clamp would rewrite correct, tested records as "not reversible" and make `control.undo` refuse edits it can actually undo. That is measured below, not assumed.

The function the finding names is now at `src/core/ControlRegistry.cpp:674-702` (the finding's 476 is stale).

## Why it is not a defect (code evidence)

1. **The field is a default, in two places.** `include/ControlReversibility.h:86` — `bool reversible; //!< the class's default verdict for a call that succeeds`; `include/ControlReversibility.h:390-392` — "The class's default verdict: true when the mechanism applies the inverse by itself, false when the recorded state is a manual fallback only." A default is what a call starts from, not a bound on what it may report.
2. **The "less, never more" rule is about the CLASS.** `src/core/ControlRegistry.cpp:676-679` says "The CLASS comes from the one table ... A handler may still record LESS than its class allows (an instrument replacement inside plugin.load), never more", and the code that enforces it is the `Irreversible` branch at `:694-701`. For a `snapshot` row the class's mechanism *is* a bounded recorded state, so a handler that recorded one may say so.
3. **Three snapshot rows declare `reversible=false` and their own mechanism text names the per-call `true`:**
   - `rack.remove_chain` — `src/core/ControlReversibilityTableSnapshot.cpp:154-171`, mechanism at `:160-163`: "a structural step re-creates it ... **and the record says reversible: true**". Handler: `src/core/ControlCommandsRack.cpp:238` (`true` when `journalled`), `:243` (`false` for an inner chain).
   - `plugin.load` — `src/core/ControlReversibilityTableSnapshot.cpp:113-124`, mechanism at `:117-121`: "the effect branch ... **is therefore one undoable step**". Handler: effect branch `src/core/ControlCommandsPlugin.cpp:198` (`true`), instrument branch `:259` (`false`).
   - `control.set_undo_depth` — `src/core/ControlReversibilityTableSnapshot.cpp:172-175`, reason at `:173`: "**A change that drops no steps is reversible**". Handler: `src/core/ControlCommandsUndo.cpp:180` (`const bool reversible = dropped == 0;`).
4. **The other three snapshot rows that declare `false` claim `false` themselves**, so no call promises an inverse the contract lacks: `mixer.remove_channel` (`src/core/ControlCommandsMixer.cpp:376`), `plugin.state_save` (`src/core/ControlCommandsPluginState.cpp:128`), `plugin.preset_save` (`src/core/ControlCommandsPluginPreset.cpp:254`). Those six are every snapshot row with `reversible=false` in the table.
5. **The rule that must be enforced already is.** Besides the class clamp, `src/core/ControlRegistry.cpp:661-668` downgrades a JOURNAL inverse that left `step == 0` (only `applies: command` and `applies: journal_later` keep the claim, `:662-663`). Each per-call `true` in point 3 is one of those cases: a recorded journal/action step, or `applies: command`. `tests/src/core/UndoHonestyStateTest.cpp:414-437` covers the failure direction (`rack.remove_chain` with the journal paused records `reversible: false`).
6. **This contract was accepted by an earlier lane.** `docs/qwen-fixes-2026-10/cluster-new-p8-84.md:3` — verdict FIXED: "`control.set_undo_depth` now records a cap change as reversible only when it dropped no undo steps." `tests/src/core/UndoBoundsTest.cpp:314-321` asserts the row is `reversible == false`, while `:236-237` asserts that the call's record is `reversible == true` and `:240-243` that `control.undo` puts the caps back.

## The proposed clamp, measured (why it is the defect and not the correction)

The finding's clamp was applied to `stampContract` as an experiment only:

```cpp
tx->cls = control::reversibilityClassName(entry->cls);
if (!entry->reversible && tx->reversible)   // the finding's clamp
{
    tx->reversible = false;
    tx->mechanism = QStringLiteral("handler claimed an inverse but the contract row is not "
        "reversible; the claim is dropped. ") + tx->mechanism;
}
```

With that in place, `tests/src/core/UndoBoundsTest.cpp` fails on the behaviour the contract documents:

```
FAIL!  : UndoBoundsTest::setUndoDepthRecordsAnUndoableCapChange() 'tx->reversible' returned FALSE. (the record claims the cap change is not reversible)
   Loc: [../../tests/src/core/UndoBoundsTest.cpp(237)]
Totals: 15 passed, 1 failed, 0 skipped, 0 blacklisted, 1289ms
```

The clamp was then reversed, the tree rebuilt, and the same four suites pass again (`test-3-restored.log`, EXIT=0). No product file is changed by this report: after the reverse-apply, `git status --short` and `git diff` are empty.

## Test matrix (formed from the audit before the experiment)

| Path | What it exercises | Evidence this session |
| --- | --- | --- |
| Normal | a journalled last-chain removal records `reversible: true` and `control.undo` unwinds it | row text `ControlReversibilityTableSnapshot.cpp:160-163`; handler `ControlCommandsRack.cpp:238` |
| Failure | the journal refuses the step: no step, no claim | `UndoHonestyStateTest` passes (`test-1-baseline.log`) |
| Exhaustion / bounds | a cap change that evicts steps is recorded irreversible and undo refuses it | `UndoBoundsTest::loweringCapAfterEvictionsCannotBeUndone`, `:315-318`; passes |
| Reconfiguration | an effect load is one undoable step; an instrument replacement is not | `ControlCommandsPlugin.cpp:198` vs `:259`; row `:117-121` |
| Reconfiguration (cap, no eviction) | per-call `true`, `control.undo` restores both caps | `UndoBoundsTest::setUndoDepthRecordsAnUndoableCapChange`, `:236-243`; passes |
| Audio thread | `stampContract` runs on the control thread; no allocation, lock, wait or log is added here (and nothing is changed) | read of `ControlRegistry.cpp:674-702` |
| Platforms | no new platform-specific code; the table is data and no header changed | no product diff |

## Commands and exit codes

Every command below was run in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-67`; logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-67.r1/logs`.

| Purpose | Exact command | Exit |
| --- | --- | --- |
| Read `stampContract`, the step clamp, the entry docs and the six rows | `nl -ba src/core/ControlRegistry.cpp \| sed -n '674,706p'` etc., collected with `{ ... } > <logs>/001-code-evidence.txt 2>&1; echo EXIT=$? >> <logs>/001-code-evidence.txt` | 0; `001-code-evidence.txt` |
| Read the handler claims and `UndoBoundsTest`'s two assertions | same shape, into `<logs>/002-handler-claims.txt` | 0; `002-handler-claims.txt` |
| Build the regression family on the unchanged tree | `cmake --build build --target UndoBoundsTest ReversibilityContractTest RackMacrosTest UndoHonestyStateTest -j4 > <logs>/build-1-baseline.log 2>&1; echo EXIT=$? >> <logs>/build-1-baseline.log` | 0 |
| Baseline run, current code | `cd build/tests && ctest -R 'UndoBoundsTest\|RackMacrosTest\|ReversibilityContractTest\|UndoHonestyStateTest' --output-on-failure > <logs>/test-1-baseline.log 2>&1; echo EXIT=$? >> <logs>/test-1-baseline.log` | 0 (`4/4`, `100% tests passed out of 4`) |
| Save the experiment | `git diff -- src/core/ControlRegistry.cpp > <logs>/clamp-experiment.patch; echo EXIT=$? >> <logs>/clamp-experiment.patch` | 0 (24 lines) |
| Build with the finding's clamp | `cmake --build build --target zene UndoBoundsTest RackMacrosTest ReversibilityContractTest UndoHonestyStateTest -j4 > <logs>/build-2-clamp.log 2>&1; echo EXIT=$? >> <logs>/build-2-clamp.log` | 0 |
| Run with the finding's clamp | the same `ctest -R ...` into `<logs>/test-2-clamp.log` | **8**; `UndoBoundsTest (Failed)`, the `FAIL!` above |
| Reverse the clamp | `git diff -- src/core/ControlRegistry.cpp > <logs>/clamp-experiment-clean.patch; git apply -R <logs>/clamp-experiment-clean.patch` | 0; `git status --short` and `git diff` empty |
| Rebuild the restored tree | the same `cmake --build ...` into `<logs>/build-3-restored.log` | 0 |
| Re-run the restored tree | the same `ctest -R ...` into `<logs>/test-3-restored.log` | 0 (`4/4`, `100% tests passed out of 4`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-67 > <logs>/gate-1-feature-check.log 2>&1; echo EXIT=$? >> <logs>/gate-1-feature-check.log` | 0; `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length "no new item in your files") |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p11-67 > <logs>/submit-1.log 2>&1; echo EXIT=$? >> <logs>/submit-1.log` | 0; `RESULT: PASS - submit` (commits on the branch, working tree clean, report, claim-only test closure, gates all PASS; the five ASK items are answered in `## Self-check`) |

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p11-67.md` (this report).

No product file, test, table row, snapshot or manual page changed. No control command was added.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable: there is no product change to revert, because the finding is not a defect. What was run instead is the finding's own fix: applied (`test-2-clamp.log`, EXIT=8, `UndoBoundsTest` fails at `UndoBoundsTest.cpp(237)`), reversed (`git apply -R`, EXIT=0), rebuilt (`build-3-restored.log`, EXIT=0) and re-run (`test-3-restored.log`, EXIT=0). No test of mine claims to catch anything; the code and the row texts are the evidence.
- **"The test is deterministic."** Not applicable (no test added). The evidence runs are existing ctest/Qt suites: no sleeps, no wall clock, no threads beyond the engine fixture they already use; `test-1`, `test-2` and `test-3` each finish in about 3 s with identical test selection.
- **"The fix is at the cause and complete: every caller and sibling checked."** No fix. The four `stampContract` callers were read and are consistent with the class clamp: `src/core/ControlRegistry.cpp:629` (the honest record with no payload), `:669` (a payload record), `src/core/ControlRegistryRecords.cpp:103` (`extendForMergedStep`, which additionally requires `child.step != 0` at `:104`) and `:137` (`recordAggregate`, `:138`). Every snapshot row that declares `reversible=false` was audited against its handler (the six rows in point 3 and 4).
- **"No collateral damage."** No product, data or format change: the experiment was reversed and the tree is identical to `HEAD` (`git status --short` empty, `git diff` empty). Old projects and saved data are untouched. The rejected clamp is exactly the change that would have damaged other callers (it reports a recorded journal step as irreversible), which is what `test-2-clamp.log` shows.
- **"If ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract that shows it."** `include/ControlReversibility.h:86` and `:390-392` (the row field is a default verdict); `src/core/ControlRegistry.cpp:676-679` and `:694-701` (the clamp belongs to the class); `src/core/ControlReversibilityTableSnapshot.cpp:154-171` and `ControlCommandsRack.cpp:238`; `...Snapshot.cpp:113-124` and `ControlCommandsPlugin.cpp:198/259`; `...Snapshot.cpp:172-175` and `ControlCommandsUndo.cpp:180`; plus the accepted earlier lane `docs/qwen-fixes-2026-10/cluster-new-p8-84.md` and its test `tests/src/core/UndoBoundsTest.cpp:236-243,314-321`.
- **Gates and registration.** `gate-1-feature-check.log` is `RESULT: PASS`, EXIT=0, with 0 changed files before the report. No file was added under `src/` or `tests/`, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no entry.
- **Stale binaries.** The baseline was built and run on this tree before the experiment; the failure was reproduced only after rebuilding `zene` and the test targets with the clamp in place (`build-2-clamp.log`, EXIT=0), and the pass only after rebuilding the reverted tree (`build-3-restored.log`, EXIT=0).

## Other findings

- The finding's suggested fix is not neutral: applying it would make `control.undo` refuse a cap change it can undo (`UndoBoundsTest.cpp:237`) and would silently mark journalled `rack.remove_chain` and effect `plugin.load` calls irreversible while their journal steps still exist. Anyone re-opening this cluster should not apply it.
- The finding's line anchor (476) is stale for this branch; `stampContract` is at `src/core/ControlRegistry.cpp:674`.

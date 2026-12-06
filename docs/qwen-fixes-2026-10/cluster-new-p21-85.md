FALSE-POSITIVE

## Finding

Cluster `new-p21-85` (Luna's patrol): "removeDevicesRecorded redo dereferences a possibly null chain",
`src/core/ControlDeviceMoves.cpp:149` (historical line). The redo lambda it names is
`src/core/ControlDeviceMoves.cpp:150` on this branch - one line lower than the patrol's line because commit
`4d1f4e9020` (new-p22-95) added a line at `ControlDeviceMoves.cpp:102`:

```cpp
[chainOf, holder, slot, plugin]() { removeRecordedEffect(chainOf(), *holder, slot, plugin); },
```

## Evidence: the null chain never reaches a dereference

`removeRecordedEffect()` resolves the device through `madeEffect()` and only then touches the chain:

- `src/core/ControlStructuralSupport.cpp:613-616` - `madeEffect()`'s FIRST statement is
  `if (chain == nullptr) { return nullptr; }`; `chain->effects()` is reached at :616 only after it.
- `src/core/ControlStructuralSupport.cpp:627-635` - `removeRecordedEffect()` calls `madeEffect()` at :629 and enters
  its body only when that returned a real effect, so `chain->removeEffect(effect)` at :631 cannot run with a null
  chain. Its only other statement, `made = nullptr` at :634, writes the `QPointer`, not the chain.

A redo whose `chainOf()` answers nullptr therefore removes nothing and dereferences nothing. The guard the finding
asks to add already exists one call below the lambda, and every recorded removal shares it:

| Caller | Line | Shape |
|---|---|---|
| `recordRecreation`'s undo (devices recreated) | `src/core/ControlDeviceMoves.cpp:74` | `removeRecordedEffect(chain, ...)` with a possibly null `chain` from `chainOf()` at :71 |
| redo of a recorded removal (this finding) | `src/core/ControlDeviceMoves.cpp:150` | `removeRecordedEffect(chainOf(), ...)` |
| `journalEffectUnload`'s redo | `src/core/ControlStructuralSupport.cpp:763-766` | `removeBuiltDevice(chainOf(), ...)`, which refuses a null chain at :642 |
| `journalEffectLoad`'s undo | `src/core/ControlStructuralSupport.cpp:775` | `removeRecordedEffect(chainOf(), ...)` |

This is FALSE-POSITIVE, not ALREADY-FIXED: the lambda and `removeRecordedEffect()` were introduced together in
`b81a13ec85` (2026-10-05) already delegating to `madeEffect()`, and `madeEffect()` has carried the null guard since it
was written in `57980beef4` (2026-10-04). No version of this path ever dereferenced a missing chain
(`logs/git-evidence.log`).

## Empirical check (deterministic; no timing, sleeps or threads)

A scratch probe was added to `tests/src/core/DeviceMovesUndoTest.cpp`, built, run, and then removed again; it is not
committed and `git status` is clean. Its exact text is
`logs/probe-theRedoOfARecordedRemovalToleratesAMissingChain.txt`. It reaches the redo with a gone chain the way the
finding describes:

1. `Engine::mixer()->createChannel()`, then `plugin.load` of the `amplifier` fixture on it;
2. `control::removeDevicesRecorded(chain, devices)` records the removal step (its finder resolves by channel id);
3. `Engine::mixer()->deleteChannel(index)` deletes the chain - `chain(target) == nullptr`;
4. `control.undo()` runs the step's undo with no chain, then `control.redo()` runs **the redo lambda above with no chain**.

Results actually observed:

- Committed code: `./DeviceMovesUndoTest theRedoOfARecordedRemovalToleratesAMissingChain` EXIT=0
  (`logs/test-1.log`, `logs/test-3-restored.log`: `PASS : ...theRedoOfARecordedRemovalToleratesAMissingChain()`,
  `Totals: 3 passed`).
- Mutation (temporary, reverted): deleting the null guard at `ControlStructuralSupport.cpp:615` and rebuilding makes the
  same probe die, EXIT=139, `Received signal 11 (SIGSEGV) ... at instruction ... <lmms::control::removeRecordedEffect(...)+66>`
  (`logs/test-2-mutation.log`). So the probe does execute the null-chain redo, and the guard is what keeps it safe.

The positive control for the same lambda already exists: `thePointerOverloadFindsARebuiltChain` removes a device with
`removeDevicesRecorded`, undoes it, redoes it, and asserts the device is gone
(`tests/src/core/DeviceMovesUndoTest.cpp`, `Engine::projectJournal()->redo(); QVERIFY(names(target).isEmpty());`).

## Test matrix

| Path | Case | Evidence |
|---|---|---|
| Normal | chain present at redo: the rebuilt device is removed, undo restores it | existing `thePointerOverloadFindsARebuiltChain`, `copiedDevicesAreUndoneOnARebuiltTrack` (ctest EXIT=0) |
| Failure | chain gone at redo: nothing removed, nothing dereferenced | scratch probe, EXIT=0; mutation EXIT=139 |
| Exhaustion | empty chain / no devices recorded | existing `removeDevicesRecordedToleratesAMissingChain`; `removeDevicesRecorded` stops on a missing chain (`ControlDeviceMoves.cpp:135`) and skips devices no longer in it (`:139`) |
| Reconfiguration | chain rebuilt as a NEW object after `track.remove` + undo (finder resolves by id, not address) | existing `thePointerOverloadFindsARebuiltChain`, `aWrappedChannelCanDisappearBeforeUndo` |
| Audio thread | none of this runs per period; the callee deletes through `deleteLater()` (`ControlStructuralSupport.cpp:632`) | code reading; no product change |
| Platform | no Qt-6-only API and no product code changed, so Qt 5.15 / MSVC builds are untouched | no diff under `src/`, `include/`, `plugins/` |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-85.r1/logs/`.
Builds were long-running and started as background processes; their exit code is the process status.

| # | Command (worktree = this branch) | EXIT |
|---|---|---|
| 1 | `cmake --build build --target zene DeviceMovesUndoTest amplifier bassbooster -j4 > logs/build-1.log 2>&1` | 0 |
| 2 | `cd build/tests && ./DeviceMovesUndoTest theRedoOfARecordedRemovalToleratesAMissingChain > logs/test-1.log 2>&1; echo EXIT=$?` (probe, committed code) | 0 |
| 3 | temporary mutation: delete `if (chain == nullptr) { return nullptr; }` at `src/core/ControlStructuralSupport.cpp:615`; `cmake --build build --target zene DeviceMovesUndoTest -j4 > logs/build-2-mutation.log 2>&1` | 0 |
| 4 | `cd build/tests && ./DeviceMovesUndoTest theRedoOfARecordedRemovalToleratesAMissingChain > logs/test-2-mutation.log 2>&1; echo EXIT=$?` | 139 (SIGSEGV in `removeRecordedEffect`) |
| 5 | mutation reverted from `tmp/ControlStructuralSupport.cpp.orig`; `cmake --build build --target zene DeviceMovesUndoTest -j4 > logs/build-3-restored.log 2>&1` | 0 |
| 6 | `cd build/tests && ./DeviceMovesUndoTest theRedoOfARecordedRemovalToleratesAMissingChain > logs/test-3-restored.log 2>&1; echo EXIT=$?` | 0 |
| 7 | probe source restored from `tmp/DeviceMovesUndoTest.cpp.orig`, `git status --short` empty; `cmake --build build --target zene DeviceMovesUndoTest UndoHonestyStateTest -j4 > logs/build-4-final.log 2>&1` | 0 |
| 8 | `cd build/tests && ctest -R '^(DeviceMovesUndoTest\|UndoHonestyStateTest)$' --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$?` | 0 (2/2 passed) |
| 9 | `git blame -L 610,622 --date=short -- src/core/ControlStructuralSupport.cpp` and `git log -S "if (chain == nullptr) { return nullptr; }" -- src/core/ControlStructuralSupport.cpp` > `logs/git-evidence.log` | 0 |
| 10 | `FEATURE_CHECK_LOG_DIR=logs/feature-check-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 |
| 11 | same gate rerun after this report was written: `... > logs/gate-2.log 2>&1` | 0 |

Step 4b does not apply: there is no product change for `git diff -- <product files>` to capture, so no reverse-patch
run exists. The probe/mutation pair above plays that role: the path is safe with the code as committed (EXIT=0) and
crashes at the finding's own function when the only guard on the path is deleted (EXIT=139).

Gate tables. `logs/gate-1.log` was run before this report existed (0 changed files); `logs/gate-2.log` is the same
gate on the final change set (1 changed file: this report). Both EXIT=0:

```
feature-check kads-new-p21-85 (base 3436a808b, 0 changed files; logs in .../logs/feature-check-1)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS

feature-check kads-new-p21-85 (base 3436a808b, 1 changed files; logs in .../logs/feature-check-2)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-85`, run after the first
commit of this report, EXIT=0 (`logs/submit-1.log`):

```
PRE-SUBMIT CHECK for new-p21-85
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-85.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five `ASK` items that run printed are answered, in order, by the `## Self-check` bullets below.

## Self-check

- **Regression test fails with the product change reverted, passes with it.** There is no product change: the verdict is
  FALSE-POSITIVE, so there is nothing to revert and no committed test. The equivalent proof was run instead: the probe
  passes on the committed code (EXIT=0, `logs/test-1.log`, `logs/test-3-restored.log`) and crashes (EXIT=139,
  `logs/test-2-mutation.log`) when the only guard on the path is deleted. Committing a test that passes without any
  product change is exactly the "wrong test" the rules forbid, so the probe stays out of the tree and its text is
  archived in the log folder.
- **The test is deterministic.** No wall clock, sleeps, timers, threads or injected timing: the probe drives the
  production path (`plugin.load`, `control::removeDevicesRecorded`, `Mixer::deleteChannel`, `control.undo`,
  `control.redo`) and the journal's own step order, and asserts object identity (`chain(target) == nullptr`) rather
  two independent runs on the committed code gave the same result (EXIT=0, EXIT=0), and the mutated build crashed on
  its single run (EXIT=139) with the stack frame the finding names.
- **The fix is at the cause and complete.** No fix was made. All four recorded steps that can pass a missing chain to
  a device remover share one contract, `madeEffect()`'s null guard: `ControlDeviceMoves.cpp:74`, `:150`,
  `ControlStructuralSupport.cpp:649` (through `removeBuiltDevice`'s own check at :642) and `:775`. A private guard in
  the redo lambda would duplicate it and leave the three siblings different from the one changed.
- **No collateral damage.** No product file, no saved format, no limit and no command schema changed; old projects load
  as before because nothing in the load or save path was touched (confirmed by `git status --short` being empty apart
  from this report, and by the gates, which report no new complexity or file-length item).
- **FALSE-POSITIVE evidence.** `src/core/ControlStructuralSupport.cpp:615` (null guard, first statement of
  `madeEffect()`), `:616` (the chain is read only after it), `:629-633` (`removeRecordedEffect()` reaches
  `chain->removeEffect()` only for a non-null effect), `:642` (the sibling `removeBuiltDevice()`'s explicit null
  check), `src/core/ControlDeviceMoves.cpp:150` (the lambda the finding names). History: `git blame` shows the guard
  belongs to `madeEffect`'s introduction (`57980beef4`, 2026-10-04) and the lambda was written against it
  (`b81a13ec85`, 2026-10-05) - `logs/git-evidence.log`.
- **Realtime, undo and commands.** Nothing was changed, so nothing was added to the audio thread, undo structure or the
  command surface; no command file changed, so the `ControlCommandsSnapshot` canary does not move.

## Other findings

- The patrol filed the same description twice: `docs/qwen-fixes-2026-10/cluster-new-p22-95.md` closes "new-p21-84"
  (the undo lambda at `ControlDeviceMoves.cpp:70-75`) with the same `madeEffect()` guard I cite for the redo lambda at
  `:150`. Worth de-duplicating in the patrol inventory.
- The configured build tree had neither `build/tests/DeviceMovesUndoTest` nor the `amplifier`/`bassbooster` test
  fixtures built; targets 1 above built them (build-1.log). Nothing else was missing.
- No other problem was noticed in the code I read.

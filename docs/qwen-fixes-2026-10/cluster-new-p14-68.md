FIXED

# Cluster new-p14-68 — journal-backed wrapper records falsely irreversible for payload-less children

## Verdict evidence

REAL. `ControlRegistry::recordTransactionOf` (`src/core/ControlRegistry.cpp:624-635`) treats a mutating
call with an empty `__transaction` as reversible when its contract class is `true_inverse` and it left a
journal step:

```cpp
const bool journalled = step != 0 && honest.cls == QLatin1String("true_inverse");
honest.reversible = journalled;
```

`src/core/ControlRegistryRecords.cpp` did not apply that fallback in either wrapper path:

- `recordAggregate` (was line 139-141): `stamped.reversible = recorded.value("reversible").toBool(false)`
  — a child that omits the payload reads `false`, so `everyChildReversible` goes false and the aggregate
  record claims irreversible although every child left a journal step.
- `extendForMergedStep` (was line 102-104): same raw read, flipping the run's top record to
  `reversible = false` on a coalesced press.

Real payload-less `true_inverse` children exist, e.g. `project.settings`
(`src/core/ControlCommandsProjectInfo.cpp:98-118`, `addUndoStep` at :114, returns
`settingsJson(...)` with no `__transaction`) and `project.metadata` (:127-142, `addUndoStep` at :138).
Their contract rows are `RC::TrueInverse` (`src/core/ControlReversibilityTableW3Library.cpp:51-54`).

## Fix

`src/core/ControlRegistryRecords.cpp` — in both `extendForMergedStep` and `recordAggregate`, after
`stampContract`, apply the same fallback as `recordTransactionOf`:

```cpp
const bool journalled = recorded.isEmpty() && child.step != 0
    && stamped.cls == QLatin1String("true_inverse");
const bool reversible = (stamped.reversible || journalled) && child.step != 0;
```

A child with a non-empty payload keeps its handler-claimed verdict (still downgraded by
`stampContract` for `irreversible` rows); a payload-less child is reversible only when its contract
class is `true_inverse` and it left a step. `snapshot`/`irreversible`/unrowed children are unchanged.

## Regression test

`tests/src/core/ControlRegistryFailedEditTest.cpp` —
`aggregateOfPayloadLessTrueInverseChildrenStaysReversible`: a non-mutating wrapper invokes
`project.settings` and `project.metadata` (both payload-less `true_inverse`); asserts one journal
step, one aggregate record with `reversible: true` and `class: true_inverse`, and that
`control.undo` restores both the tempo and the title.

Placed in `ControlRegistryFailedEditTest` (307 code lines → ~350) rather than
`ControlRegistryNestingTest`, which sat at 498 code lines against the 500-line ratchet; adding the
~40-line case there tripped the file-length gate (538). The nesting file is unchanged in the final diff.

Note on `extendForMergedStep`: its payload-less-child case needs a coalescing wrapper over a
payload-less coalescing child. The only production coalescing wrapper is `arrangement.nudge`
(`src/gui/ControlCommandsArrangerView.cpp:498`, needs a GUI arranger/selection, absent in this guiless
test), and its child `clip.move` always sends a payload (`src/core/ControlCommandsClip.cpp:243-245`).
A test-side `mixer.set_volume` stand-in cannot be registered (duplicate-id `qFatal`, and a fresh
registry re-registers the real handler via `registerControlCommands` at
`src/core/ControlRegistry.cpp:133`). The identical two-line fallback is applied there for consistency,
but is not separately exercised by this regression test.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-68.r2/logs`

| Step | Command | Log | EXIT |
|---|---|---|---:|
| Build (baseline) | `cmake --build build --target ControlRegistryNestingTest -j4` | build-0.log | 0 |
| Build (test added, no fix) | `cmake --build build --target ControlRegistryNestingTest -j4` | build-1.log | 0 |
| RED (no fix) | `ctest -R '^ControlRegistryNestingTest$' --output-on-failure` (from `build/tests`) | test-red-1.log | 8 (aggregate case FAIL: `reversible` false) |
| Build (fix) | `cmake --build build --target ControlRegistryNestingTest -j4` | build-2.log | 0 |
| GREEN (fix) | `ctest -R '^ControlRegistryNestingTest$' --output-on-failure` | test-green-1.log | 0 |
| Reverse-apply fix | `git diff -- src/core/ControlRegistryRecords.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | fix.patch | 0 |
| Build (reverted) | `cmake --build build --target ControlRegistryNestingTest -j4` | build-red3.log | 0 |
| RED re-proof | `ctest -R '^ControlRegistryNestingTest$' --output-on-failure` | test-red3.log | 8 |
| Re-apply + build | `git apply …/logs/fix.patch`; `cmake --build build --target ControlRegistryNestingTest -j4` | build-3.log | 0 |
| Gate (first) | `python3 …/feature_check.py <worktree>` | gate.log | 1 (file-length: nesting test 538) |
| Relocate test + build | `cmake --build build --target ControlRegistryNestingTest ControlRegistryFailedEditTest -j4` | build-relocated.log | 0 |
| GREEN (relocated, family) | `ctest -R '^(ControlRegistryFailedEditTest\|ControlRegistryNestingTest)$' --output-on-failure` | test-relocated-green.log | 0 |
| Reverse-apply fix | `git diff -- src/core/ControlRegistryRecords.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | fix.patch | 0 |
| Build (reverted) | `cmake --build build --target ControlRegistryFailedEditTest -j4` | build-final-red.log | 0 |
| RED final | `ctest -R '^ControlRegistryFailedEditTest$' --output-on-failure` | test-final-red.log | 8 (11 passed, 1 failed at `ControlRegistryFailedEditTest.cpp:431`) |
| Re-apply fix + build | `git apply …/logs/fix.patch`; `cmake --build build --target ControlRegistryFailedEditTest -j4` | build-final-green.log | 0 |
| GREEN final (family) | `ctest -R '^(ControlRegistryFailedEditTest\|ControlRegistryNestingTest)$' --output-on-failure` | test-final-green.log | 0 (2/2) |
| Gates | `python3 …/feature_check.py <worktree>` | gate2.log | 0 (all PASS) |
| Submit check | `python3 …/submit_check.py <worktree> new-p14-68` | submit-1.log | 0 (RESULT: PASS) |

All ctest runs were from `build/tests`. No wall-clock timing in the new test (coalescing window set to
0 via `control.set_undo_coalescing`); the tempo/title values are fixed literals.

## Self-check

- **Decision with evidence:** REAL — `ControlRegistry.cpp:632` fallback vs `ControlRegistryRecords.cpp`
  raw `toBool(false)` reads; payload-less rows at `ControlReversibilityTableW3Library.cpp:51-54`.
- **Regression test fails without / passes with fix:** RED exit 8 (`test-final-red.log`), GREEN exit 0
  (`test-final-green.log`), both after the final `git apply -R` / `git apply` cycle on the committed
  test location.
- **Complete at the cause:** both wrapper paths (`recordAggregate`, `extendForMergedStep`) got the
  fallback; payload-bearing children unchanged. `extendForMergedStep`'s case is not separately
  exercised (see above) — flagged here rather than claimed.
- **No collateral damage:** no saved-data, schema, or command-set change; no new control commands;
  snapshot/irreversible/unrowed children keep their previous verdicts. Nesting + failed-edit families
  pass (2/2).
- **Realtime/undo:** change is in control-thread record bookkeeping only; one journal step stays one
  undo step; nothing allocates on the audio thread (no audio-path file touched). Local TSan does not
  run on this box; the change follows the existing single-threaded record path, no new shared state.
- **Registration/gates:** `feature_check.py` exit 0, all PASS (`gate2.log`); no new product file, no
  header change, so no `fork-sources.txt`/`upstream-modifications.txt` entry is needed (both changed
  files are already registered fork sources; `fork-sources` gate PASS confirms).

## Other findings

- `extendForMergedStep`'s payload-less case has no production driver today: the sole coalescing
  wrapper (`arrangement.nudge`) wraps `clip.move`, which always sends a payload. The fix there is
  defensive consistency; if a payload-less coalescing child is ever added, it will already be handled.

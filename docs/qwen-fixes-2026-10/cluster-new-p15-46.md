FIXED — cluster new-p15-46: a non-finite root reached an undefined `double`→`int` cast

**Finding:** `src/core/ControlScaleSupport.cpp:159` (base `34b5e30a24`): `std::clamp()` was believed to make the root safe to cast. It does not for a NaN: every comparison against a NaN is false, so `std::clamp(NaN, -1.0, 12.0)` returns the NaN, and converting a NaN to `int` is undefined (C++20 [conv.fpint]/1: the behaviour is undefined when the truncated value cannot be represented). The comment above the line claimed the opposite.

**Verdict: FIXED.** The cast was reachable with a real, measurable undefined conversion on this host (RED below: `call.invalidExceptions: 1`), and the branch now refuses a non-finite root before any conversion.

## Evidence (file:line on this branch)

- Defect (base `34b5e30a24`, `src/core/ControlScaleSupport.cpp:150-169`): the cast at **line 159**, `const int index = static_cast<int>(std::clamp(number, -1.0, 12.0));`, with the comment at 157-158 asserting the clamp covers the cast. A NaN passes it unchanged; `±inf` and a finite `1e300` ARE clamped, so only non-finite values are the defect.
- Reachability: `rootArgumentSchema()` (`src/core/ControlScaleSupport.cpp:287-294`) declares no `type` for a root — the schema subset allows one type per property and a root is an index or a name — so schema validation is not a guard. `readScaleRoot` is the handler's own reader, called directly by `rootSet` (`src/core/ControlCommandsScale.cpp:210`) and by `resolveScale` (`ControlScaleSupport.cpp:261`), which the scale/note verbs share: `ControlCommandsScale.cpp:112,134`, `ControlCommandsScaleEdit.cpp:74`, `ControlCommandsNoteShape.cpp:328`, `ControlCommandsNoteStep.cpp:136`, `ControlCommandsNoteStepFill.cpp:216`, `ControlCommandsInputTransform.cpp:89`. One reader, one guard, all callers covered.
- The wire cannot deliver it (measured with a scratch probe against Qt 6.12: `QJsonDocument::fromJson` answers `error=7 illegal number` for `NaN`, `Infinity` and `1e400`; output in `qt-probe-fpflags.log`), so the reachable path is the in-process caller the finding names: a `QJsonValue(double)` built in C++. Qt's `QJsonValue(double)` itself raises `FE_INVALID` for a NaN (same probe log), which is why the regression test builds its argument object **outside** the measured window (`ControlNoteScaleVerbsTest.cpp:190-208`).
- Fix, `src/core/ControlScaleSupport.cpp:150-161`: `scaleRootIndex(double)` checks `std::isfinite` first (line 158) and only then clamps and casts (159), and keeps the 0..11 window (160) — the same shape `customScaleDegree` already uses for a stored degree (`ControlScaleSupport.cpp:75-85`, finiteness at 82). `readScaleRoot` (`163-186`) now calls it (170) and refuses at (171-183); a non-finite value gets its own typed message (179-181, "is not a finite number"), while a FINITE out-of-range value keeps the byte-identical message it had (177-178).
- Regression test, `tests/src/core/ControlNoteScaleVerbsTest.cpp`: helpers `RootCall` (181-185), `callRootSetHandler` (190-208), `scaleStateJson` (212-216), `requireNonfiniteRootRefused` (220-231), `requireFiniteRootRefused` (235-242); tests `nonfiniteRootIsRefusedBeforeTheIntCast` (**582-592**) and `finiteRootWindowIsUnchanged` (**598-615**).
- Complexity: `readScaleRoot` drops from CCN 13 (`tests/QA-GATES.md:457`, base) to 11 by the extraction; the new `scaleRootIndex` is CCN 4 (1 base + `if` + two `&&`). `lizard` is not installed in this environment (`build/feature-check/complexity.log`: "lizard is not installed"), so the complexity row passed with no items measured; the counts above are by hand and are offered as such.

## Test matrix (before editing)

| Path | Expectation | Covered by |
| --- | --- | --- |
| Normal: numeric root 0..11 and named roots | accepted, context updated | existing tests in `ControlNoteScaleVerbsTest.cpp` + family below (all PASS on this tree) |
| Normal: the last key, 11 | still accepted after the new check | `finiteRootWindowIsUnchanged` (11 accepted, `root` == 11) |
| Failure: NaN root | typed `InvalidArgs`, message says non-finite, no conversion | `nonfiniteRootIsRefusedBeforeTheIntCast` (NaN, `+inf`, `-inf`) |
| Failure: finite out of range (12, 11.5, -0.5, 5.5, ±1e300) | refused typed, bounded by the clamp, no `FE_INVALID` | `finiteRootWindowIsUnchanged` |
| Exhaustion / reconfiguration | not applicable: no resource pool, no reconfiguration path; the context is process state | — |
| Realtime / audio thread | not applicable: the reader runs on the control path only; no render code touched | — |
| Platform build | Qt 5.15/MSVC/macOS: the `FE_INVALID` measurement is inside `#if defined(__linux__) && defined(__x86_64__)` (existing idiom at `ControlNoteScaleVerbsTest.cpp:901-917`); the portable assertions are the refusal, the message and the unchanged state | — |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-46.r1/logs`. `ctest` runs from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| Build, test added, product unfixed | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > build-1-red.log 2>&1` | 0 |
| RED, first version (the assertion order let the message check return early) | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-1-red.log 2>&1` | 8 |
| Build, assertion order fixed | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > build-2-red.log 2>&1` | 0 |
| **RED** (product unfixed) | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-2-red.log 2>&1` | **8**: `FAIL! : nonfiniteRootIsRefusedBeforeTheIntCast() Actual (call.invalidExceptions): 1` |
| Build, fix v1 | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-3-green.log 2>&1` | 0 |
| GREEN v1 (failed: the measured window still contained Qt's `QJsonValue(double)`, which raises the flag itself) | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-3-green.log 2>&1` | 8 |
| Build, test window fixed | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-4-green.log 2>&1` | 0 |
| **GREEN** (fix + test) | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-4-green.log 2>&1` | **0** |
| Named run of the two added tests | `./ControlNoteScaleVerbsTest nonfiniteRootIsRefusedBeforeTheIntCast finiteRootWindowIsUnchanged > test-5-green-named.log 2>&1` | 0 (`Totals: 4 passed, 0 failed, 0 skipped`) |
| Family build (`scale.root_set` consumers) | `cmake --build build --target ControlNoteNoOpUndoTest MidiInputTransformTest NoteEditingCommandsTest NoteToolsTest -j4 > build-5-family.log 2>&1` | 0 |
| Family run | `ctest -R "ControlNoteScaleVerbsTest\|ControlNoteNoOpUndoTest\|MidiInputTransformTest\|NoteEditingCommandsTest\|NoteToolsTest" --output-on-failure > test-6-family.log 2>&1` | 0 (5 of 5) |
| 4b: product diff only | `git diff -- src/core/ControlScaleSupport.cpp > logs/fix.patch` | 0 |
| 4b: revert the fix | `git apply -R logs/fix.patch` | 0 |
| 4b: build unfixed | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-6-reverted.log 2>&1` | 0 |
| 4b RED, named tests | `./ControlNoteScaleVerbsTest nonfiniteRootIsRefusedBeforeTheIntCast finiteRootWindowIsUnchanged > test-7-red-reverted.log 2>&1` | **1**: `Actual (call.invalidExceptions): 1` |
| 4b: re-apply the fix | `git apply logs/fix.patch` | 0 |
| 4b: build fixed | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-7-restored.log 2>&1` | 0 |
| 4b GREEN, named tests | `./ControlNoteScaleVerbsTest nonfiniteRootIsRefusedBeforeTheIntCast finiteRootWindowIsUnchanged > test-8-green-restored.log 2>&1` | **0** (`Totals: 4 passed, 0 failed, 0 skipped`) |
| 4b repeat through ctest: revert | `git apply -R logs/fix.patch` | 0 |
| 4b repeat: build unfixed | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-8-reverted-ctest.log 2>&1` | 0 |
| 4b repeat RED through ctest | `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure > test-9-red-ctest.log 2>&1` | **8**: `Actual (call.invalidExceptions): 1`, `Loc: ControlNoteScaleVerbsTest.cpp(228)` |
| 4b repeat: re-apply | `git apply logs/fix.patch` | 0 |
| 4b repeat: build fixed | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > build-9-restored-ctest.log 2>&1` | 0 |
| 4b repeat GREEN through ctest | `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure > test-10-green-ctest.log 2>&1` | **0** |
| Restored product file is byte-identical to the patch | `git diff -- src/core/ControlScaleSupport.cpp > now.patch && diff -u logs/fix.patch now.patch` (scratch `now.patch` under `$TMPDIR`, deleted) | 0 |

**Gates (final tree):** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1-feature-check.log 2>&1`, unpiped **EXIT=0**:

```
feature-check kads-new-p15-46 (base 34b5e30a2, 2 changed files; logs in <worktree>/build/feature-check)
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

**Files committed:** `src/core/ControlScaleSupport.cpp` (fork-authored, already in `tests/fork-sources.txt:2087`), `tests/src/core/ControlNoteScaleVerbsTest.cpp` (tests/** is allowed by Gate 6 and already named in `tests/upstream-modifications.txt:2124,2398-2400,5415`), `docs/qwen-fixes-2026-10/cluster-new-p15-46.md`. No new source file, so no manifest change; no control command added and `commands_snapshot.json` is untouched.

**Completion check:** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-46 new-p15-46 > gate-4-submit-check.log 2>&1`, unpiped **EXIT=0**, every mechanical row PASS ("commits on the branch", "working tree clean", "report …", "tests added or changed", "gates (feature_check.py)"), `RESULT: PASS - submit`. Each `?` item is answered below.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Yes, twice. Named-run pair: RED `test-7-red-reverted.log` EXIT=1, GREEN `test-8-green-restored.log` EXIT=0. ctest pair: RED `test-9-red-ctest.log` EXIT=8, GREEN `test-10-green-ctest.log` EXIT=0. The RED failure is the causal assertion (`Actual (call.invalidExceptions): 1` — the undefined SSE conversion ran), not a wording check; after the fix the same assertion reads 0 and the refusal names the value as non-finite.
2. **Deterministic.** No clock, sleep, thread or filesystem. The seam is the FP exception flag: the helper clears `FE_INVALID` immediately before the handler call and reads it immediately after, restoring the previous environment (`ControlNoteScaleVerbsTest.cpp:190-208`). The injected values are `std::nan("0")`, `HUGE_VAL`, `-HUGE_VAL` and fixed finite bounds. The argument object is built before the window because Qt's `QJsonValue(double)` raises `FE_INVALID` by itself (measured; see Evidence).
3. **Fix at the cause and complete.** The cause is the unchecked conversion in the one reader every root goes through; the guard sits there (`ControlScaleSupport.cpp:150-161`), so all seven call sites listed above inherit it and none keeps a copy. Siblings checked: `customScaleDegree` (same file, 80-89) already refuses `!std::isfinite` and needs no change; `readScaleName` is string-only; `scaleDegreesOf`/`scalePitchClasses` take already-validated ints. `ControlCommandsScale.cpp:210` (`root_set`) and `resolveScale` behave identically for every finite input: the finite refusal message is byte-identical to the base text.
4. **No collateral damage.** The reader is argument validation for the control surface; `scaleContext` is process state (`scaleContextState()`, `ControlScaleSupport.cpp:240-254`) and is not saved into a project, so old projects load exactly as before. The added check refuses only non-finite values, which no JSON document can carry (Qt parser measured: `illegal number` for `NaN`, `Infinity`, `1e400`). The 0..11 window is unchanged: 11 is still accepted and 12/11.5/-0.5/5.5/±1e300 are still refused (`finiteRootWindowIsUnchanged`), and the five family executables pass.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is FIXED; the base code and the measured RED run are cited above.
6. **Realtime, undo, commands.** No render or play code is touched; the change runs on the control/argument path only, with no allocation, lock, wait, I/O or log added. No command id, schema or reversibility row changed, so the `ControlCommandsSnapshot` canary does not move. The tests call the handler directly, which records no transaction, so the undo journal is untouched by them (`finiteRootWindowIsUnchanged` restores the context through the handler for the same reason).
7. **Platforms.** The product change uses only `<cmath>` `std::isfinite` and the existing `<algorithm>` `std::clamp` — C++20 on every supported compiler. The FP-exception measurement is guarded by `#if defined(__linux__) && defined(__x86_64__)`, following the existing usage in this file (`ControlNoteScaleVerbsTest.cpp:901-917`); the portable assertions (typed refusal, "finite" in the message, unchanged state) carry the regression on hosted CI. Qt 5.15 has every API used.

## Other findings

- Qt 6's `QJsonValue(double)` raises `FE_INVALID` when the double is non-finite (measured with a standalone probe against Qt 6.12: `FE_INVALID=1` for `QJsonValue(nan)`, output in `qt-probe-fpflags.log`), apparently from the CBOR/JSON encoder deciding whether the value is an integer. Not a Zene defect and not touched here; it only mattered because it widened the regression test's measurement window.
- `tests/complexity-gate.sh --check` cannot measure CCN on this box: `build/feature-check/complexity.log` contains only "lizard is not installed — run: pip install lizard", so `feature_check.py`'s complexity row passes without an item list. The manual counts in Evidence are the substitute; a machine with lizard should re-measure before trusting that row.

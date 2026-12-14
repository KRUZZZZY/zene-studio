FIXED

Cluster new-p11-93: "Clearing a patch reports success when no routing graph exists"
(`patcher.set_wiring` with an empty/absent edge list on a chain that does
not render through its routing graph).

## Verdict evidence (REAL)

- `src/core/EffectChainPatcher.cpp:234` (pre-fix): `applied = wiring.isEmpty() || (m_graphActive && !m_patchDropped)` — an empty wiring succeeded regardless of `m_graphActive`, and `setPatchWiring` returned true.
- `include/EffectChain.h:170` (the contract): "Refused, with error set and nothing written, when the chain does not render through a graph at all (no effects, an effect that routes its own audio ports, an unknown block size)".
- `src/core/ControlCommandsPatcher.cpp:209` (`editabilityJson`): `editable` is false with a "no wiring to replace" reason when the graph is inactive — so the read already said a clear has nothing to reset, while the write reported success.
- `src/core/EffectChainPatcher.cpp:126,131,189`: `m_graphActive=false` at rebuild start, early return for `frames==0 || m_effects.empty()`, true only after a graph is built — a zero-effect chain never has a graph.
- Control-side: `src/core/ControlCommandsPatcherEdit.cpp:273` `validateWiring` short-circuits empty wiring, and `src/core/ControlCommandsPatcherEdit.cpp:384` maps an engine refusal to `ControlErrorKind::Refused` — so the engine refusal is what the caller sees for an empty clear on an inactive chain.

## Fix

`src/core/EffectChainPatcher.cpp` `setPatchWiring()`: drop the `wiring.isEmpty()` shortcut so `applied` requires `m_graphActive && !m_patchDropped` for every wiring, empty included. The rationalizing comment that called the derivation "applicable to any chain" was replaced with the contract statement. The refusal still rebuilds the previous wiring in place under the existing `requestChangeInModel`/`doneChangeInModel` guard (control thread; the audio thread is untouched), and `reportPatchWiringRefusal(hasGraph=false, ...)` supplies the "no wiring to replace" error, which the command maps to `Refused`.

Siblings checked and kept consistent:
- `src/core/ControlCommandsPatcherEdit.cpp:273` — `validateWiring`'s empty shortcut was left in place deliberately: engine refusal then surfaces typed as `Refused` at line 385, and no undo transaction is recorded (the handler returns before the transaction block at line 418), which is the correct outcome for a refused clear. Undo of a real edit onto a derived chain still uses an empty inverse (line 415); on a chain that has since lost its graph it is now refused typed instead of silently succeeding — consistent, not a silent no-op.
- `src/core/EffectChainPatcher.cpp:249` `loadPatchWiring()` sets `m_patch` directly and does not go through `setPatchWiring`; saved projects (empty wiring is the normal saved form) load exactly as before. `PatcherWiringPersistenceTest` re-verified green.
- `src/gui/PatcherCanvas.cpp:300` `resetWiring()` dispatches `patcher.set_wiring` with only a target (the omitted-edges clear) and will now receive a typed refusal on inactive chains instead of silent success; no GUI code changed.
- Active-chain behaviour unchanged: `anEmptyWiringRestoresTheDerivedRoute` still passes (empty clear on an active two-effect chain succeeds).

## Regression test

Extended `aChainWithNoGraphRefusesAnEdit` (`tests/src/core/PatcherCommandsTest.cpp`) with case (c): `patcher.set_wiring` on the empty (no-graph) channel with both an explicit empty `edges` array and with `edges` omitted must return `!ok`, `errorKind == Refused`, error containing "no wiring to replace", and `patcher.get_state` must equal the pre-call state. The slot's doc comment was revised (it previously defended the exemption). Fully deterministic: no sleeps, no wall-clock, no races. CCN unchanged (assertions added to an existing slot, no new function).

## Commands and EXIT codes (all logs in the run log folder)

RED (test written before the fix; `cmake --build build --target PatcherCommandsTest -j4`, EXIT=0 — `build-1.log`):
```
ctest -R PatcherCommandsTest --output-on-failure   (from build/tests)   EXIT=8
FAIL!  : PatcherCommandsTest::aChainWithNoGraphRefusesAnEdit() '!cleared.ok' returned FALSE. (clearing a chain with no routing graph reported success)
Totals: 18 passed, 1 failed, 0 skipped   (test-red-1.log)
```

GREEN (`cmake --build build --target PatcherCommandsTest PatcherWiringPersistenceTest zene -j4`, EXIT=0 — `build-2.log`):
```
ctest -R PatcherCommandsTest --output-on-failure   (from build/tests)   EXIT=0   (test-green-1.log)
ctest -R PatcherWiringPersistenceTest --output-on-failure   (from build/tests)   EXIT=0   (test-persistence-green-1.log)
```

4b (proves the test catches the bug):
```
git diff -- src/core/EffectChainPatcher.cpp > .../logs/fix.patch   EXIT=0
git apply -R .../logs/fix.patch                                    EXIT=0
cmake --build build --target PatcherCommandsTest -j4               EXIT=0   (build-4b-red.log)
ctest -R PatcherCommandsTest --output-on-failure                   EXIT=8   (test-4b-red.log)
  FAIL!  aChainWithNoGraphRefusesAnEdit() '!cleared.ok' returned FALSE ... Totals: 18 passed, 1 failed
git apply .../logs/fix.patch                                       EXIT=0
cmake --build build --target PatcherCommandsTest PatcherWiringPersistenceTest zene -j4   EXIT=0   (build-4b-green.log)
ctest -R PatcherCommandsTest --output-on-failure                   EXIT=0   (test-4b-green.log)
ctest -R PatcherWiringPersistenceTest --output-on-failure          EXIT=0   (test-4b-persistence-green.log)
```

Gates:
```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   EXIT=0
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity (no new item), file-length (no new item)   (feature-check-1.log)
```

Note on one refused invocation: an early `cd build/tests && ctest` shell command was denied on form; everything above was run in the sanctioned form (`ctest` with workdir `build/tests`, output redirected to the log folder, exit code echoed unpiped).

## Self-check

- [x] Verdict REAL, evidence file:line above (`EffectChainPatcher.cpp:234` pre-fix, `EffectChain.h:170`, `ControlCommandsPatcher.cpp:209`).
- [x] Deterministic regression test fails without the fix and passes with it (RED EXIT=8, GREEN EXIT=0, and the 4b reverse-apply cycle EXIT=8 then EXIT=0).
- [x] Fix at the cause, complete: single expression in `EffectChain::setPatchWiring`; every caller/sibling checked (`validateWiring` shortcut kept so the refusal types as `Refused`; `loadPatchWiring` bypass means saved projects unaffected; undo inverse consistent; canvas `resetWiring` now gets a typed refusal).
- [x] No collateral damage: empty wiring on an active graph still restores the derived route (`anEmptyWiringRestoresTheDerivedRoute` passes); persistence suite green; only the two intended files changed (2 files, +42/-15).
- [x] Realtime/undo/commands: fix is on the control thread inside the existing model-change guard; no audio-thread allocation/lock/logging added; a refused clear records no undo transaction (correct); no new control command added.
- [x] Registration: no new product file, no header change — `feature_check.py` all PASS (EXIT=0).
- [x] Report and proof committed on branch `bugs/qwen-new-p11-93`; `submit_check.py` FAILs fixed (see `## Self-check` answers above, each backed by a log in the run folder).

FALSE-POSITIVE

# new-p21-81: removeReceive calls deleteLater on an effect already removed from its chain

## Verdict and evidence

The finding is **FALSE-POSITIVE**. `EffectChain::removeEffect` does not delete,
does not take ownership of the effect's lifetime, and does not free it. The
`deleteLater()` on the next line in `removeReceive` is the required destruction
step, not a double-delete.

- The cited site: `src/core/ControlCommandsW3Engine.cpp:159-176` is
  `removeReceive`. At `:168` it calls `to->m_fxChain.removeEffect(effect)` and
  at `:169` `effect->deleteLater()`. The lookup is by the stable fx id stored in
  `*receive.fxId` (`:165-171`), written by `makeReceive` at `:154`
  (`*receive.fxId = effect->id()`), and the loop breaks after the first match.
- `EffectChain::removeEffect` (`src/core/EffectChain.cpp:309-346`) only:
  closes the device's native editor if found (`:317-320`), takes the model-change
  guard (`:322`, `:326`/`:337`), erases the pointer from `m_effects` (`:329`),
  detaches the back-pointer (`:333`, `setEffectChain(nullptr)`, fixed by
  new-p21-143), rebuilds the routing graph (`:335`), and refreshes latency
  (`:344`). There is no `delete` of `_effect` anywhere in the function, and no
  transfer of ownership. The effect object is still alive and valid on return.
- The sibling that really deletes is `EffectChain::clear()`
  (`src/core/EffectChain.cpp:543-579`): it pops each effect and `delete e` at
  `:571`. That is a different function with a different contract; `removeReceive`
  does not call `clear()`.
- The documented contract says the same thing in three places:
  - `include/ControlStructuralSupport.h:63-64` — "unloading an effect:
    `EffectChain::removeEffect` + `deleteLater` destroys the instance".
  - `src/core/ControlCommandsPlugin.cpp:200-203` — the recorded undo step
    unloads "through the same EffectChain::removeEffect + deleteLater path
    plugin.unload uses".
  - `src/core/ControlStructuralSupport.cpp:635-636` — `removeRecordedEffect`:
    "Same lifetime as plugin.unload's: the audio engine may still hold the
    pointer for the period in flight, so it is deleted later", then
    `chain->removeEffect(effect); effect->deleteLater();` at `:641-642`.
- Every other production caller follows the identical pair, which is the
  intended contract, not a repeated bug:
  - `src/core/ControlCommandsPlugin.cpp:384-387` — `detachEffect(chain, effect)`
    (which is `removeEffect`, `src/core/ControlStructuralSupport.cpp:690-697`)
    then `effect->deleteLater()`, with the comment "the audio engine may still
    hold the pointer for the period in flight".
  - `src/core/ScriptDawEdit.cpp:269-270` — same pair in `applyRemoveEffect`.
  - `src/core/ControlStructuralSupport.cpp:641-642` — same pair in
    `removeRecordedEffect` (above).
  - `removeReceive` (`ControlCommandsW3Engine.cpp:168-169`) is one more instance
    of the same idiom, and notably does not go through `detachEffect` only
    because it also handles the sidechain send removal (`:172-175`); the
    effect-lifetime half is identical.
- Deleting later (rather than immediately) is deliberate for realtime safety:
  `removeEffect` runs under `requestChangeInModel()`/`doneChangeInModel()`, so
  the audio thread cannot be rendering the effect during the erase, but a period
  already in flight may still hold the raw pointer. `deleteLater()` defers the
  actual destruction to the control thread's event loop, after that period has
  finished. Dropping the `deleteLater()` as the finding suggests would leak the
  device and leave its QObject parented to the chain (`Effect::instantiate`
  passes the chain as the `Model` parent, `src/core/Effect.cpp:388` →
  `Plugin` → `Model(parent)`, `src/core/Plugin.cpp:69-71`), so it would be
  destroyed only when the chain itself dies — and by then `clear()` would
  `delete` it again from `m_effects` if it were still listed, or leak it if not.
  Either way the finding's suggested fix makes things worse.
- The undo/redo path the finding names (`chain.receive`, registered at
  `src/core/ControlCommandsW3Engine.cpp:231`) is exercised by the existing
  registered test `W3EngineTest::aChannelReceivesAnotherInsideItsChain`
  (`tests/src/core/W3EngineTest.cpp:510-527`), which does
  `chain.receive` → `control.undo` for four levels and asserts the send and the
  device are gone after undo. It passes on this tree (see Commands below),
  which is the behaviour the finding claims crashes.

No product code was changed. A "fix" that removes `deleteLater()` would leak
every receive device on undo and break the contract above; a test for the
finding's hypothesis would pass both with and without such a change (the
existing undo test asserts device count, not double-free).

## Commands run and exit codes

All commands from the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-81`
unless noted; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-81.r1/logs/`.

| Command | EXIT | Log |
| --- | ---: | --- |
| `cmake --build build --target W3EngineTest -j4` | 0 | `build-1.log` |
| `cd build/tests && ctest -R '^W3EngineTest$' --output-on-failure` | 0 | `test-1.log` (1/1 passed, includes `aChannelReceivesAnotherInsideItsChain` undo of `chain.receive`) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (all 8 rows PASS, `RESULT: PASS`) |

No reverse-patch step (procedure 4b) applies: there is no product change to
revert, and the verdict is FALSE-POSITIVE with claim-only closure (the checker
marks this as "independent QA must verify its cited code/contract").

## Self-check

- **Regression test FAILS with product change reverted / PASSES with it.**
  Not applicable: verdict is FALSE-POSITIVE, no product change exists. The
  existing registered `W3EngineTest` (which drives the exact
  `chain.receive` → undo path the finding names) passes with EXIT=0
  (`test-1.log`); it would also pass if `deleteLater()` were removed, because
  it asserts chain membership, not lifetime — which is why no new test is
  claimed here.
- **Deterministic.** The supporting evidence is static code reading plus the
  existing deterministic `W3EngineTest` run (no sleeps or timing in the
  receive/undo path; `ctest` EXIT=0 in `test-1.log`).
- **Fix at the cause and complete; every caller and sibling checked.**
  No fix was made, so nothing can drift. All production callers of
  `removeEffect`/`detachEffect` were checked and every one pairs the removal
  with `deleteLater()`: `ControlCommandsW3Engine.cpp:168-169` (cited),
  `ControlCommandsPlugin.cpp:384-387`, `ScriptDawEdit.cpp:269-270`,
  `ControlStructuralSupport.cpp:641-642`. `EffectChain::clear`
  (`EffectChain.cpp:543-579`) is the only path that deletes inline, and it does
  not call `removeEffect`.
- **No collateral damage.** No product, header, test or registration file was
  changed; this report is the only file in the diff. Saved projects and undo
  behaviour are byte-for-byte unchanged.
- **FALSE-POSITIVE evidence.** `src/core/EffectChain.cpp:309-346` (erase +
  detach, no delete), `include/ControlStructuralSupport.h:63-64` and
  `src/core/ControlCommandsPlugin.cpp:200-203` (the stated
  `removeEffect + deleteLater` contract), `src/core/ControlStructuralSupport.cpp:635-642`
  (same idiom with the realtime rationale), and the passing
  `W3EngineTest::aChannelReceivesAnotherInsideItsChain`
  (`tests/src/core/W3EngineTest.cpp:510-527`, `test-1.log` EXIT=0).
- **Sibling commands.** No `ControlCommands*` file is in the diff, so the
  checker's sibling list is empty. For the record, `chain.receive` undo
  (`ControlCommandsW3Engine.cpp:231`) is the only caller of `removeReceive`.

## Other findings

- `removeReceive` does not use `control::detachEffect` (which pauses the
  journal around `removeEffect`); it calls `removeEffect` directly. That is
  intentional-looking (the undo step itself is the record; see the extended
  comment at `ControlStructuralSupport.cpp:692-694`) and is not part of this
  finding. Not changed here.

FALSE-POSITIVE

new-p22-51: FALSE-POSITIVE

# Cluster new-p22-51: "wiring ports are not validated against graph node existence"

## Verdict

FALSE-POSITIVE. The code the finding names is there — `wiringPortsFit` does
`continue` past an edge whose source or destination has no `RoutingGraph` node
(`src/core/ControlCommandsPatcherEdit.cpp:207`) — but the conclusion drawn from it,
"a wiring referencing a graph hole can pass validation", does not hold. The finding's
own precondition, *"a patch names a node whose patchNodeId is nonnegative but whose
RoutingGraph node is null"*, is not a state `EffectChain::patchNodeId` can produce, and
the wiring the skip applies to is rejected a few lines later by `wiringIds`.

No product code was changed. I drove the claim with a temporary probe (removed before
the commit) and it refused the wiring on this branch; with the described bug injected
into `wiringIds` the same probe fails. The logs are named below.

## Evidence (file:line, read this session)

1. The skip under discussion: `src/core/ControlCommandsPatcherEdit.cpp:200-223`,
   `if (source == nullptr || dest == nullptr) { continue; }` at `:207`.
2. Both helpers resolve the SAME references through the SAME function:
   `wiringPortsFit` at `:205-206` (`graph.node(chain.patchNodeId(edge.from/edge.to))`)
   and `wiringIds` at `:83-84` (`chain.patchNodeId(edge.from/edge.to)`).
   `validateWiring` takes `const RoutingGraph& graph = chain.routingGraph();` at `:277`
   and passes that same graph into `wiringPortsFit` at `:278`; there is no second graph
   and no mutation between the two calls (one control-thread call, no rebuild).
3. `EffectChain::patchNodeId` can only return an id whose graph slot it has just read
   as non-null: `src/core/EffectChainPatcher.cpp:192-214`. `:194` returns -1 for a null
   graph; `:200` reads `m_graph->node(id)`; `:201` skips a null slot; `:208` returns -1
   for an effect index outside `m_effects`; `:211` returns `id` only for the node it
   matched; `:213` returns -1 otherwise. So for every ref,
   `graph.node(patchNodeId(ref)) == nullptr` **iff** `patchNodeId(ref) == -1`.
4. `validateWiring` rejects exactly that case, unconditionally after the port check:
   `src/core/ControlCommandsPatcherEdit.cpp:283-287` — `wiringIds` returns false when
   any edge end is negative (`:85`) or when the input/output id is negative (`:90`), and
   `:285` sets the refusal reason. The region where the port check is skipped is
   therefore exactly the region validation refuses; the skip cannot admit a wiring.
5. The apply path has its own node check, so even a wiring that skipped validation
   cannot reach a null node: `wireGraph` resolves refs through `nodeIdFor`
   (`src/core/EffectChainPatcher.cpp:68-78`, -1 for a missing node) and refuses at
   `:96` / `:101`; `RoutingGraph::connect` refuses `"node does not exist"` and
   out-of-range ports (`src/core/RoutingGraph.cpp:204-215`). A saved `<patchwiring>`
   goes through the same rebuild (`rebuildRoutingGraph`, `:120-190`), which drops a
   patch the node set cannot take and rebuilds the derivation.
6. A chain graph cannot even hold a hole in product code:
   `EffectChain::rebuildRoutingGraph` clears and re-adds every node from the effect list
   (`src/core/EffectChainPatcher.cpp:122-190`), and `RoutingGraph::removeNode`
   (`include/RoutingGraph.h:104-105`, which does leave a hole) has no product caller — it is
   listed as unused product API in `tests/QA-GATES.md:1879`. Even if a hole existed,
   `patchNodeId` skips it and returns -1 (`:201`), so item 4 still refuses.
7. What the existing tests already pin: an unknown reference and the port-arity refusal
   (`tests/src/core/PatcherCommandsTest.cpp:453-503`, `refusalsWriteNothing`), and a
   chain with no graph refusing an edit (`:548-584`, `aChainWithNoGraphRefusesAnEdit`).

## Measurement: the claim driven, and not reproduced

A temporary probe slot in `tests/src/core/PatcherCommandsTest.cpp` built the closest
state a chain can reach to the finding's precondition: an `EffectChain` whose effect
list holds one effect (`PatcherScaleEffectWithPorts`, an audio-ports effect) while the
graph has **no** node for it, because such a chain keeps the pre-existing path
(`EffectChainPatcher.cpp:137-140`). In that state `patchNodeId(PatchRef::effect(0))`
is -1, `routingGraph().node(-1)` is null, and a wiring `input -> effect:0` (output
`effect:0`) has its ports skipped — the finding's exact path. The probe asserts that
`validateWiring` refuses it, that on the live two-effect chain every non-negative
`patchNodeId` is a real node, that an accepted wiring's ends all resolve, and that an
out-of-range port IS refused by `wiringPortsFit` (so the helper is not dead code).

Commands and exit codes, copied from the logs:

| # | command | EXIT |
|---|---|---|
| 1 | `cmake --build build --target PatcherCommandsTest -j4` (build-1.log) | 0 |
| 2 | `cmake --build build --target PatcherWiringPersistenceTest PatcherCanvasTest -j4` (build-2.log) | 0 |
| 3 | `cd build/tests && ctest -R Patcher --output-on-failure` (test-1.log) | 8 — only `PatcherCommandsTest` existed then and passed; the other two were "Not Run" until build 2 |
| 4 | `cmake --build build --target PatcherCommandsTest -j4` with the probe (build-4.log) | 0 |
| 5 | `cd build/tests && ./PatcherCommandsTest probeWiringNamingAGraphlessNode` (test-3.log) | 0 — `graphless wiring: accepted=0 reason=the wiring names a node this chain's graph does not have` |
| 6 | `cmake --build build --target PatcherCommandsTest -j4` with the bug injected into `wiringIds` (build-5.log) | 0 |
| 7 | `cd build/tests && ./PatcherCommandsTest probeWiringNamingAGraphlessNode` (test-4.log) | 1 — `accepted=1`, `FAIL! ... '!accepted' returned FALSE` at `PatcherCommandsTest.cpp(877)` |
| 8 | `git restore -- src/core/ControlCommandsPatcherEdit.cpp && cmake --build build --target PatcherCommandsTest -j4` (build-6.log; it recompiled `src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsPatcherEdit.cpp.o`) | 0 |
| 9 | `cd build/tests && ./PatcherCommandsTest probeWiringNamingAGraphlessNode` (test-5.log) | 0 — `accepted=0` |
| 10 | `git restore -- tests/src/core/PatcherCommandsTest.cpp && cmake --build build --target PatcherCommandsTest PatcherWiringPersistenceTest PatcherCanvasTest -j4` (build-7.log) | 0 |
| 11 | `cd build/tests && ctest -R Patcher --output-on-failure` (test-6.log) | 0 — 3/3 passed |

The injection in step 6 was the bug as described: in `wiringIds`, `if (from < 0 || to
< 0) { continue; }` and `return true;` instead of rejecting. It made validation accept
the graphless wiring (step 7), so the probe is not vacuous; restoring the file (step 8)
and re-running (step 9) returns to the branch's real behaviour. A first probe build
(rejected: the function was below `private:`, so QtTest did not see it) is in
build-3.log / test-2.log; it measured nothing about the product.

The probe is not committed: on this branch the correct behaviour is already in place,
so a committed test would assert today's behaviour without any change to test against.
The reviewer's evidence is the code argument above plus the measurement logs.

## Why the proposed fix is not worth making

Changing `wiringPortsFit`'s skip to `return false` would not change any verdict. The
only reachable state with a null node and a ref that exists in the effect list is a
chain that does not render through its graph (an audio-ports effect, or an unknown
block size). There `wiringIds` already refuses at `ControlCommandsPatcherEdit.cpp:283`,
with the message "the wiring names a node this chain's graph does not have" — accurate
for that state, and `patcher.get_state`'s `editable` (`src/core/ControlCommandsPatcher.cpp`)
already reports the real reason. The edit would only replace one refusal string with
another, changing a command's message for no behavioural gain.

## Self-check

1. **Regression test fails with the product change reverted, passes with it.** Not
   applicable: no product change and no fix is claimed. The measurement is the inverse
   pair — the probe PASSES on this branch (test-3.log EXIT=0, `accepted=0`; repeated
   after restoring the product file, test-5.log EXIT=0) and FAILS when the finding's bug
   is injected into `wiringIds` (test-4.log EXIT=1, `accepted=1`, `FAIL! '!accepted'`).
   The product file was restored with `git restore` before the commit; `git status` is
   clean and the report is the only committed change.
2. **Deterministic.** The probe is single-threaded: it constructs an `EffectChain`,
   calls `patchNodeId` / `validateWiring` directly and asserts on their return values
   and on the reason string. No timestamps, no sleeps, no wall-clock assertion, no
   second thread. The existing family tests it runs beside already stop the dummy audio
   device thread in `initTestCase` and drive the mixer synchronously.
3. **Fix at the cause, callers consistent.** No fix. For completeness: `wiringPortsFit`
   has one caller (`validateWiring`, `:278`), `wiringIds` one (`:283`), `validateWiring`
   one (`setWiring`, `:376`), and `patchNodeId` has exactly two product callers, the two
   helpers above (`:205-206`, `:83-84`); the apply path resolves refs through its own
   `nodeIdFor` (`src/core/EffectChainPatcher.cpp:68-78`). Each of them resolves a ref
   the same way, which is why the skip cannot diverge from the id check.
4. **No collateral damage.** The final diff is documentation only
   (`docs/qwen-fixes-2026-10/cluster-new-p22-51.md`). No product file, test, list file
   or command changed, so old projects, saved `<patchwiring>` data and every existing
   caller behave exactly as before. The family `ctest -R Patcher` is 3/3 green
   (test-6.log EXIT=0).
5. **FALSE-POSITIVE code evidence.** `src/core/EffectChainPatcher.cpp:192-214`
   (`patchNodeId` returns -1 or an id it just saw non-null),
   `src/core/ControlCommandsPatcherEdit.cpp:77-91` and `:271-301` (the id check runs
   unconditionally after the port check and refuses every -1), and the second line of
   defence at `src/core/EffectChainPatcher.cpp:68-102` and
   `src/core/RoutingGraph.cpp:204-215`.

## Other findings

Not fixed here (different findings, out of this cluster's scope):

- `wiringEdgesAreDistinct` (`src/core/ControlCommandsPatcherEdit.cpp:166-197`) is
  `[[maybe_unused]]` and nothing calls it, so a wiring with a duplicated edge passes
  `validateWiring` and is refused later by `RoutingGraph::connect`
  (`src/core/RoutingGraph.cpp:217-224`) as a typed `Refused` rather than `InvalidArgs`.
  The outcome is still a refusal that writes nothing; only the error class and message
  differ.
- `EffectChain::patchNodeId` loops to `m_graph->nodeCount()` (the count of NON-NULL
  slots) rather than the node table size (`src/core/EffectChainPatcher.cpp:198`). If a
  hole were ever introduced (only `RoutingGraph::removeNode` can, and no product code
  calls it), nodes after the hole would not be examined and a valid effect ref could
  resolve to -1. Latent, unreachable today.

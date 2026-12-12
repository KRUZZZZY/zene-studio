FIXED

## Cluster 5215 — Output-only patch wiring is reported as empty

Verdict: **FIXED**. `PatchWiring::isEmpty()` asked only "are there edges", while the class
documents the derived wiring as *no edges and no output*. A wiring with an output node and no
edge was therefore applied as the derivation everywhere: the rebuild wired the linear route,
`patchActive()` said "not a patch", and `saveSettings()` wrote no `<patchwiring>` element, so the
authored output was silently dropped. The fix makes `isEmpty()` require both, and the XML reader
(the writer's inverse) decide on the output attribute instead of the edge count.

### Evidence

* `include/PatchWiring.h:138` — now `auto isEmpty() const -> bool { return m_edges.empty() && !m_output.isSet(); }`.
  Before the fix it was `return m_edges.empty();`, ignoring `m_output`.
* The intended contract, in the same file: `include/PatchWiring.h:119-125` ("An EMPTY wiring ...
  means 'the derived wiring'") and `include/PatchWiring.h:148-154` (`linear()`: "Empty (no edges,
  no output) for a chain with no effects"). The empty state is documented as *both* conditions.
* The state is reachable from the agent surface: `control::wiringFromArgs`
  (`src/core/ControlCommandsPatcherEdit.cpp:304-346`) accepts `edges: []` plus
  `output: "input"`, and `control::validateWiring` (`src/core/ControlCommandsPatcherEdit.cpp:273`)
  short-circuited it as "the derived wiring is always valid".
* What the bug did with that state, all in the same session's reads:
  * `src/core/EffectChainPatcher.cpp:186-188` — `m_patch.isEmpty() ? derived : m_patch`; with
    `isEmpty()` true the chain was wired LINEARLY and the authored output node was ignored.
  * `src/core/EffectChainPatcher.cpp:234` — `applied = wiring.isEmpty() || ...` reported the write
    as applied although the graph had taken the derived wiring.
  * `include/EffectChain.h:138` — `patchActive()` is `!m_patch.isEmpty()`, so
    `patcher.get_state` (`src/core/ControlCommandsPatcher.cpp:251`) answered `wiring: "derived"`.
  * `src/core/PatchWiring.cpp:259` — `saveXml()` returned early, so the output never reached the
    project file, and the pre-fix guard at `src/core/PatchWiring.cpp:293` would have dropped it on
    load anyway.

### The fix

| file | change |
| --- | --- |
| `include/PatchWiring.h:130-138` | `isEmpty()` = no edges **and** no output, with the contract stated on the line. |
| `src/core/PatchWiring.cpp:293-298` | `loadXml()`'s derivation guard: no `<edge>` **and** no `output` attribute means the derivation; an output-only element is parsed and restored (the exact inverse of `saveXml()`). |
| `src/core/ControlCommandsPatcherShared.h:72-76` | doc of `wiringFromArgs` says that empty `edges` **with** an `output` is an authored output-only wiring, not the derivation. Comment only. |

No behaviour outside the bug changed: a `<patchwiring>` with edges and an output loads exactly as
before, an element with neither still means the derivation, an element with edges and no output is
still refused, and a chain with no authored wiring still writes no element
(`derivedChainSavesNoWiringElement` still passes).

### Callers and siblings checked

1. `saveXml()` (`src/core/PatchWiring.cpp:257-259`) — the writer; with the fix it writes
   `<patchwiring output="input"/>` for the bypass. No code change needed.
2. `loadXml()` (`src/core/PatchWiring.cpp:275-301`) — the reader and the one sibling that had to
   change, or the fix would have saved a wiring it could not load.
3. `EffectChain::setPatchWiring()` (`src/core/EffectChainPatcher.cpp:216-250`) — the `applied`
   gate now requires the graph to have taken an authored output-only wiring, and rolls back with
   `reportPatchWiringRefusal` when it did not. Its comment already says this ("except for *no patch
   at all*"); no change needed.
4. `EffectChain::rebuildRoutingGraph()` (`src/core/EffectChainPatcher.cpp:186-188`) — applies it
   through `wireGraph()`, which connects no edge and calls `graph.setOutputNode(inputId)`. No change.
5. `control::validateWiring()` (`src/core/ControlCommandsPatcherEdit.cpp:271-299`) — the
   short-circuit now only covers the true derivation, so an output-only wiring goes through the
   checks that already existed (refs, output, ports, DAG, reachability). Deliberate consequence:
   `patcher.set_wiring {edges: [], output: "effect:0"}` is now REFUSED as "renders silence" where it
   used to answer `ok` and be ignored — the same rule the non-empty case already enforces
   (`tests/src/core/PatcherCommandsTest.cpp:480-486`). No code change.
6. `EffectChain::patchActive()`, `control::effectiveWiring()` and `patcherStateJson()`
   (`src/core/ControlCommandsPatcher.cpp:249-272`) — now report the output-only wiring as authored.
   No change needed.
7. `setWiring()`'s A16 inverse (`src/core/ControlCommandsPatcherEdit.cpp:412-415`) — records
   `output` whenever the previous wiring was authored, so the inverse of an output-only set is the
   same output-only wiring. No change needed.
8. `PatchWiring::clear()`, `linear()` and `equals()` — unchanged; `linear(0)` and a default
   `PatchWiring` are still empty (asserted in the test).

Registration: no product file is new (`include/PatchWiring.h`, `src/core/PatchWiring.cpp`,
`src/core/ControlCommandsPatcherShared.h` and `tests/src/core/PatcherWiringPersistenceTest.cpp` are
already in `tests/fork-sources.txt`), and no control command was added or changed. No GUI file is
touched, so no GUI harness or screenshot applies.

### Test matrix

The regression test is added to the existing test for this area,
`tests/src/core/PatcherWiringPersistenceTest.cpp` (registered in `tests/CMakeLists.txt:904`, inside
the 500-line limit; both new slots are straight-line, CCN 1).

| path | case | assertion |
| --- | --- | --- |
| normal (data) | `outputOnlyWiringIsNotTheDerivedWiring` | output-only is not empty; `size() == 0`; the output is set; default `PatchWiring{}` and `linear(0)` are still empty, `linear(1)` is not |
| normal (engine) | `outputOnlyWiringIsAppliedSavedAndLoaded` | `setPatchWiring` true, `routesThroughGraph()` true, `patchActive()` true, `patchDropped()` false, 0 connections, graph output node == `patchNodeId(PatchRef::input())` |
| normal (file) | same slot | exactly one `<patchwiring>`, `output="input"`, zero `<edge>` children |
| reconfiguration | same slot | load into a fresh chain: `patchActive()`, `patchWiring().equals(bypassWiring())`, graph output node is the input node again |
| failure | `malformedWiringFallsBackToDerivation` (existing, still passing) | malformed `<patchwiring>` leaves the chain on the derivation |
| failure (reachability) | `refusalsWriteNothing` in `PatcherCommandsTest` (existing, still passing) | a wiring whose output the input cannot reach is refused and writes nothing — now also true when the edge list is empty |
| exhaustion | no capacity limit exists for a wiring (a bounded vector of edges); "empty" is asserted in both directions so the fix cannot swallow the default |
| audio thread | nothing new runs there: the changed expressions are evaluated by `saveXml`/`loadXml`/`validateWiring` (control thread) and `rebuildRoutingGraph` (called under `AudioEngine::requestChangeInModel`). No allocation, lock, wait or log is added. The graph shape the fix newly permits is already processed today: unconnected `EffectNode`s are exercised by `PatcherCommandsTest` (`effect:0` bypassed) and `EffectNode::process` walks `inputs(0)` instead of dereferencing it (`src/core/RoutingChainNodes.cpp:69-99`); `ChainInputNode::process` writes its own buffer (`:36-55`) and `RoutingGraph::process` copies `output->output(0)` (`src/core/RoutingGraph.cpp:299-318`), so an input node as the block output is a normal node copy. Verified by the passing runs; not TSan-verified (local TSan does not run on this box). |
| platform | two boolean expressions and one `QString`; no Qt-6-only API, no POSIX path, no `std::filesystem`. Built and tested here on Qt 6.12/GCC; Qt 5.15 and MSVC were not built in this session. |

### Commands and exit codes

All from the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5215`;
logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5215.r1/logs/`. ctest runs from `build/tests`.

| # | command | log | exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PatcherWiringPersistenceTest -j4` (test only, product unfixed) | `build-1-red.log` | 2 — my new test was missing `#include "RoutingGraph.h"`; fixed in the test, then rebuilt |
| 2 | `cmake --build build --target PatcherWiringPersistenceTest -j4` (test only, product unfixed) | `build-2-red.log` | 0 |
| 3 | `ctest -R PatcherWiringPersistenceTest --output-on-failure` (RED) | `test-1-red.log` | 8 — `Totals: 6 passed, 2 failed`: `'!bypass.isEmpty()' returned FALSE` and `'chain.patchActive()' returned FALSE` |
| 4 | `cmake --build build --target zene PatcherWiringPersistenceTest PatcherCommandsTest PatcherCanvasTest -j4` (after the fix; 175 TUs recompiled from the header) | `build-3-green.log` | 0 |
| 5 | `ctest -R Patcher --output-on-failure` (GREEN, family) | `test-2-green.log` | 0 — 3/3 (`PatcherCommandsTest`, `PatcherWiringPersistenceTest`, `PatcherCanvasTest`) |
| 6 | `ctest -R PatcherWiringPersistenceTest -V` (slot-level) | `test-3-green-verbose.log` | 0 — `Totals: 8 passed, 0 failed`, both new slots `PASS` |
| 7 | `git diff -- include/PatchWiring.h src/core/PatchWiring.cpp src/core/ControlCommandsPatcherShared.h > .../fix.patch` | `step4b-revert.log` | `DIFF_EXIT=0` (53-line patch) |
| 8 | `git apply -R .../fix.patch` (product change reverted) | `step4b-revert.log` | `REVERT_EXIT=0` |
| 9 | `cmake --build build --target PatcherWiringPersistenceTest -j4` | `build-4-reverted.log` | 0 |
| 10 | `ctest -R PatcherWiringPersistenceTest --output-on-failure` (4b: no product change) | `test-4-red-reverted.log` | 8 — `Totals: 6 passed, 2 failed`, the same two assertions |
| 11 | `git apply .../fix.patch` (restored) | `step4b-reapply.log` | `REAPPLY_EXIT=0` |
| 12 | `cmake --build build --target PatcherWiringPersistenceTest -j4` | `build-5-reapplied.log` | 0 |
| 13 | `ctest -R PatcherWiringPersistenceTest --output-on-failure` (4b: restored) | `test-5-green-reapplied.log` | 0 |
| 14 | `cmake --build build --target zene PatcherWiringPersistenceTest PatcherCommandsTest PatcherCanvasTest -j4` (final) | `build-6-final.log` | 0 |
| 15 | `ctest -R Patcher --output-on-failure` (final) | `test-6-final.log` | 0 — 3/3 |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | `GATES_EXIT=0`, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Rows 7-13 above: with the three product hunks reversed (`git apply -R`, `REVERT_EXIT=0`) and
   rebuilt, `ctest -R PatcherWiringPersistenceTest` exits **8** with
   `'!bypass.isEmpty()' returned FALSE` and `'chain.patchActive()' returned FALSE`; with the patch
   reapplied (`REAPPLY_EXIT=0`) and rebuilt it exits **0**, `Totals: 8 passed, 0 failed`.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** No timer, sleep, thread or
   injected clock is involved. The slots build an `EffectChain` on the `Engine` from
   `initTestCase` (the file's existing fixture, which stops the audio device thread with
   `audioDev()->stopProcessing()`), call `setPatchWiring()` and `saveSettings()`/`loadSettings()`
   synchronously, and compare node ids and XML. The values they inject are the wiring itself
   (`PatchRef::input()`) and the effect count (2).
3. **The fix is at the cause and complete.** The cause is one predicate
   (`include/PatchWiring.h:138`). The list "Callers and siblings checked" above walks every caller
   of `isEmpty()` (`saveXml`, `loadXml`, `setPatchWiring`'s `applied` gate, `rebuildRoutingGraph`,
   `validateWiring`, `patchActive`/`patcher.get_json`) and keeps the writer and the reader
   symmetric. The one caller whose observable result changes for an output-only wiring with an
   unreachable output is `patcher.set_wiring`: it now refuses instead of answering `ok` and doing
   nothing, which is the rule that call already applied to a non-empty edge list
   (`tests/src/core/PatcherCommandsTest.cpp:480-486`, still passing).
4. **No collateral damage.** Old projects: the element was never written for a derived chain
   (`derivedChainSavesNoWiringElement` passes), a missing element still means the derivation
   (`loadingXmlWithoutWiringRestoresDerivation` passes), a malformed one still falls back
   (`malformedWiringFallsBackToDerivation` passes), and a non-linear authored wiring round-trips
   unchanged (`authoredWiringSurvivesSaveAndLoad` passes). No limit or check was added, so nothing
   can start rejecting a caller that legitimately exceeds one. The whole `Patcher` family
   (`PatcherCommandsTest`, `PatcherWiringPersistenceTest`, `PatcherCanvasTest`) is green in row 15.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the
   pre-fix line is in the report above (`isEmpty()` returned `m_edges.empty()`; row 3 and row 10
   show it failing).

## Other findings

* `patcher.get_state`'s `note` (`src/core/ControlCommandsPatcher.cpp:262`) still says "The
  wiring is session state: it is not written into `<fxchain>` yet", which the persistence feature
  (`PatcherWiringPersistenceTest`) already contradicts. Stale documentation, not touched here.
* `patcher.set_wiring {edges: [], output: "effect:<n>"}` (an output no cable can reach) changes from
  "accepted, silently ignored" to a typed `invalid_args` refusal. That is the bug's own behaviour
  and the rule the non-empty case already enforced; it is recorded here because a caller that
  relied on the silent no-op would see the refusal.

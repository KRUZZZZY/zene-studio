FIXED

# cluster new-p10-148: failed patch wiring left partial edges in the derived fallback

The finding is **REAL** and is now **FIXED**. `wireGraph()` connected a patch
edge-by-edge and returned `false` on the first edge it could not apply,
leaving the edges it had already connected on the graph (its own comment said
so). `EffectChain::rebuildRoutingGraph()` then fell back to the derived
linear wiring on that same graph without clearing anything, so a partial
patch edge survived beside the derivation — or, when the partial edge
duplicated a derived edge, made the derivation itself fail.

## Evidence that the bug is real (read and run this session)

- `src/core/EffectChainPatcher.cpp:90-103` (pre-fix) `wireGraph()`: each edge
  was connected in a loop and every failure path was a bare `return false`;
  the doc comment stated "A false leaves whatever connected cleanly on the
  graph".
- `src/core/EffectChainPatcher.cpp:169-176` (pre-fix, now `:191-208`)
  `rebuildRoutingGraph()`: on that `false` it cleared `m_patch` and called
  `wireGraph(*m_graph, derived, ids)` again — on the graph still holding the
  partial patch edges. `RoutingGraph::clear()` (`src/core/RoutingGraph.cpp:250`)
  also destroys the nodes, so it cannot be used here without rebuilding the
  node set; the edges are what must be removed.
- `src/core/RoutingGraph.cpp:217-224` `connect()` refuses a repeated
  connection, which is the second failure mode below.
- Reproduced by execution: three new tests in
  `tests/src/core/PatcherWiringPersistenceTest.cpp` fail on the unfixed tree
  (`test-8-red-final.log`, EXIT=8) —
  * `failedPatchFallbackLeavesNoPartialFanInEdge`: patch
    `input -> effect:1`, `effect:1 -> effect:2` (output `effect:2`), then
    `removeEffect` of effect 2. The first edge connects, the second fails,
    and the fallback graph held **3** connections instead of the derived 2
    (the stray `input -> effect:1` fan-in survived).
  * `failedPatchFallbackLeavesNoPartialDuplicateEdge`: patch
    `input -> effect:0`, `effect:0 -> effect:2`. After removal the fallback's
    own `input -> effect:0` is a repeat, so the derived wiring failed too
    and `routesThroughGraph()` was **false** (chain left with no graph).
  * `failedPatchFallbackLeavesNoPartialEdgeWhenOutputFails`: patch
    `input -> effect:1` with output `effect:2`; after removal every edge
    connects but the output names no node — again **3** connections.

## The fix

- **`src/core/EffectChainPatcher.cpp:81-125`** — `wireGraph()` is now
  transactional over the edges it connects: it records each connection it
  makes (`RoutingConnection{from, fromPort, to, toPort}`) and, on every
  failure path (unresolvable reference, refused `connect()`, unresolvable
  output, refused `setOutputNode()`), disconnects exactly those edges via
  the new `disconnectWiredEdges()` helper (`:81-88`) before returning
  `false`. A `false` now leaves the graph as it found it, so the derived
  fallback at `:198` starts from an empty edge set — the "clear before
  applying derived wiring" the finding asks for, without destroying the
  freshly built nodes (`m_effectNodes` point into `m_graph`).
- This fixes the cause rather than the one call site: both attempts in
  `rebuildRoutingGraph()` (the patch attempt at `:191` and the derived
  attempt at `:198`, plus the derived-first attempt for an empty patch) go
  through `wireGraph()`, and `setPatchWiring()`'s refusal path
  (`:255-263`, rebuild previous wiring) inherits the same guarantee. Those
  are the only callers of `wireGraph()` (checked with fff `grep wireGraph`).
- No saved-format change: a dropped patch is still dropped and not written
  (`PatchWiring::saveXml` unchanged); a successfully applied wiring builds
  the identical graph as before. No control command added or changed, no
  header changed (the helper is in the anonymous namespace of the existing
  fork-new translation unit, already registered in
  `tests/fork-sources.txt`). Control-thread only: `rebuildRoutingGraph()`
  already runs under the model-change guard, and nothing on the audio
  thread (`processThroughGraph` / `RoutingGraph::process`) is touched; the
  rollback allocates a small vector of already-known edges on the control
  thread inside that same rebuild.

## Test matrix (procedure step 3, before editing)

| Path | Where it is covered | Result |
| --- | --- | --- |
| normal path: valid authored wiring on a 3-effect chain | each new test asserts `setPatchWiring` succeeds and `patchActive()` before the removal | PASS |
| failure: patch invalidated by effect-list change, early edge is a non-derived fan-in | `failedPatchFallbackLeavesNoPartialFanInEdge` (`removeEffect` at `tests/src/core/PatcherWiringPersistenceTest.cpp:339`) | PASS with fix, FAIL without (3 vs 2 connections) |
| failure: early edge duplicates a derived edge | `failedPatchFallbackLeavesNoPartialDuplicateEdge` (`:376`) | PASS with fix, FAIL without (`routesThroughGraph()` false) |
| failure: edges connect, output reference fails | `failedPatchFallbackLeavesNoPartialEdgeWhenOutputFails` (`:419`) | PASS with fix, FAIL without (3 vs 2 connections) |
| reconfiguration / exhaustion | `rebuildRoutingGraph()` rebuilds nodes from the current list on every topology change (`appendEffect`/`removeEffect`/`moveUp`/`moveDown`/load all call it); the rollback uses only the edges the failed call itself connected, so no count limit is added or needed | covered by the removal cases above |
| audio-thread constraints | fix is in control-thread rebuild code only; `PatcherCommandsTest::aPatchedBlockAllocatesNothing` still passes (family run below) | PASS |
| supported platforms | plain C++20/Qt-free logic added to an existing TU; no Qt-6-only API | builds as before |

Prerequisite confirmed before editing: the existing
`PatcherWiringPersistenceTest` target and its legacy-effect fixture (graph
live because the test effects have no audio-ports model) both exist.

## Commands and EXIT codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-148.r1/logs`

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PatcherWiringPersistenceTest -j4` (test added, no fix) | 0 | `build-1.log` |
| 2 | `ctest -R '^PatcherWiringPersistenceTest$' --output-on-failure` in `build/tests` (RED: fan-in 3 vs 2, duplicate `routesThroughGraph()` false) | (tool result lost; log shows `Failed`, 8 passed / 2 failed) | `test-1-red.log` |
| 3 | `cmake --build build --target PatcherWiringPersistenceTest -j4` (fix applied) | 0 | `build-2-green.log` |
| 4 | `ctest -R '^PatcherWiringPersistenceTest$' --output-on-failure` | 0 | `test-2-green.log` |
| 5 | `cmake --build build --target zene PatcherCommandsTest RoutingGraphLiveTest RoutingGraphScheduleTest PatcherCanvasTest -j4` | 0 | `build-3-family.log` |
| 6 | `ctest -R 'Patcher\|RoutingGraph' --output-on-failure` | 8 — `RoutingGraphTest` **Not Run** (target not built yet); the other 5 passed | `test-3-family.log` |
| 7 | `cmake --build build --target RoutingGraphTest -j4` | 0 | `build-4-routinggraphtest.log` |
| 8 | `ctest -R 'Patcher\|RoutingGraph' --output-on-failure` (6/6) | 0 | `test-4-family.log` |
| 9 | `python3 .../feature_check.py <worktree>` | 0 (`RESULT: PASS`, all 8 gates) | `feature-check-1.log` |
| 10 | third regression test added (output-failure path), `cmake --build build --target PatcherWiringPersistenceTest zene -j4` | 0 | `build-7-green3.log` |
| 11 | `ctest -R '^PatcherWiringPersistenceTest$' --output-on-failure` | 0 | `test-7-green3.log` |

### 4b proof: fails without the fix, passes with it (final tree)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git diff -- src/core/EffectChainPatcher.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 | `fix.patch` |
| 2 | `cmake --build build --target PatcherWiringPersistenceTest -j4` | 0 | `build-8-red-final.log` |
| 3 | `ctest -R '^PatcherWiringPersistenceTest$' --output-on-failure` — all 3 new tests FAIL (3 vs 2 connections; `routesThroughGraph()` false) | **8** | `test-8-red-final.log` |
| 4 | `git apply <logs>/fix.patch` | 0 | (stdout `EXIT=0`) |
| 5 | `cmake --build build --target PatcherWiringPersistenceTest zene -j4` | 0 | `build-9-green-final.log` |
| 6 | `ctest -R '^PatcherWiringPersistenceTest$' --output-on-failure` | **0** | `test-9-green-final.log` |
| 7 | `cmake --build build --target PatcherCommandsTest RoutingGraphLiveTest RoutingGraphScheduleTest RoutingGraphTest PatcherCanvasTest -j4` | 0 | `build-10-family-final.log` |
| 8 | `ctest -R 'Patcher\|RoutingGraph' --output-on-failure` (6/6 on the final tree) | 0 | `test-10-family-final.log` |
| 9 | `python3 .../feature_check.py <worktree>` (with this report in the tree) | 0 (`RESULT: PASS`) | `feature-check-3.log` |

An earlier identical revert/re-apply cycle with the first two tests is in
`build-5-red-revert.log` / `test-5-red-revert.log` (EXIT=8) and
`build-6-green-reapply.log` / `test-6-green-reapply.log` (EXIT=0).

## Registration

No new file: `src/core/EffectChainPatcher.cpp` and
`tests/src/core/PatcherWiringPersistenceTest.cpp` are already in
`tests/fork-sources.txt`; no header changed, so no
`tests/upstream-modifications.txt` entry is needed.

## Self-check

- Verdict backed by evidence: REAL — pre-fix `wireGraph()` left connected
  edges on failure (`EffectChainPatcher.cpp:81-103` pre-fix comment/code)
  and the fallback at pre-fix `:169-176` reused that graph; both failure
  modes reproduced by execution (`test-8-red-final.log`).
- Regression test fails without the fix and passes with it: 4b table above
  (EXIT=8 reverted, EXIT=0 restored), three deterministic removal-driven
  cases. Determinism seam: each case drives the synchronous public
  `EffectChain::removeEffect()` (which rebuilds the graph under the model
  guard on the control thread) and then reads `routingGraph()` directly —
  no wall-clock timing, sleeps, audio thread or races are involved.
- Not ALREADY-FIXED / FALSE-POSITIVE: the verdict is FIXED, so this item
  does not apply; the pre-fix code cited above (`wireGraph()` leaving its
  connected edges on failure) is the evidence the bug was live on this
  branch.
- Fix at the cause, siblings checked: the rollback lives in `wireGraph()`
  itself, covering the patch attempt, the derived fallback, the
  empty-patch derived attempt, and (via rebuild) `setPatchWiring()`,
  `loadSettings`, append/remove/move — every path into
  `rebuildRoutingGraph()`. The only callers of `wireGraph()` are the two
  in `rebuildRoutingGraph()`.
- No collateral damage: saved format untouched (dropped patches still
  clear `m_patch`; applied wirings build the identical graph); no new
  limit; family tests (PatcherCommands, PatcherCanvas,
  PatcherWiringPersistence, RoutingGraph ×3) pass 6/6.
- Realtime/undo/commands: control-thread rebuild only, no audio-thread
  allocation/lock/log added (`aPatchedBlockAllocatesNothing` passes), no
  control command added (canary untouched), undo semantics unchanged (a
  dropped patch was already dropped before this fix; only its partial
  graph edges are now removed).
- Gates: `feature_check.py` EXIT=0, `RESULT: PASS` (`feature-check-3.log`, run with the report in the tree);
  CCN and file-length gates report no new items.

## Other findings

None noticed in the touched code beyond this bug.

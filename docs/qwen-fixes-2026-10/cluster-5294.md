FIXED

# Cluster 5294: graph save can produce documents its loader rejects

## Verdict: REAL
- `RoutingGraph::save()` (src/core/RoutingGraph.cpp, `save`) serialized every live node by `typeName()`.
- `RoutingGraph::createNode()` (src/core/RoutingGraph.cpp:~390) only builds `constant`, `onepole_lowpass`, `gain`, `sink`.
- `loadNodes()` (src/core/RoutingGraph.cpp:84-98) returns false when `createNode()` returns null, so `load()` refused the document.
- The unrebuildable types are `chain_input` and `effect` (include/RoutingChainNodes.h:64,91), and also `rack_chain` and `rack_sum` (include/RackNodes.h:79,144). The finding names the first two, but the same defect applies to the other two.
- These nodes hold non-owning pointers to a host buffer, an `Effect` or an `EffectChain`; none can be rebuilt from XML. Chain and rack graphs are derived state that their owner re-wires (`EffectChain::rebuildRoutingGraph()`, see docs/RELEASE-NOTES-v0.3.0-alpha.md:565-569).
- No production caller of `RoutingGraph::save()` exists (searched src/ and include/); only RoutingGraphTest.cpp calls it, so no saved project file is affected.

## Fix (second option in the finding: refuse to save)
- `save()` now returns `bool` (include/RoutingGraph.h, src/core/RoutingGraph.cpp). Before writing anything it checks every live node with `createNode(node->typeName())`. If any node cannot be rebuilt it returns false and appends nothing.
- Using `createNode()` as the single source of truth means save and load cannot drift apart again when a node type is added.
- Graphs made of loadable nodes save byte-for-byte as before (RoundTripsSaveLoad and BaseNodeSettingsDefaults pass unchanged). `load()` is unchanged. No control command added; no audio-thread code touched (`save()` is control-thread only).

## Regression test
tests/src/core/RoutingGraphTest.cpp: `SaveRefusesNodesLoadCannotRebuild` (rows `chain_input`, `effect`, `rack_sum`). It builds a graph with that node feeding a gain, calls `save()`, and checks that no `<routinggraph>` element was appended and that `load()` of the document is false. It is deterministic (no timing). It does not use the new return value, so the same test compiles with and without the fix. (`rack_chain` needs an EffectChain and is covered by the same code path; not given its own row.)

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5294.r1/logs)
- GREEN build: `cmake --build build --target zene RoutingGraphTest -j4` -> EXIT=0 (build-1.log)
- GREEN test: `cd build/tests && ctest -R RoutingGraph --output-on-failure` -> RoutingGraphTest Passed (test-1.log). ctest EXIT=8 only because RoutingGraphLiveTest and RoutingGraphScheduleTest were "Not Run" (executables not yet built at that point).
- 4b revert: `git diff -- include/RoutingGraph.h src/core/RoutingGraph.cpp > .../fix.patch && git apply -R .../fix.patch` -> EXIT=0; build EXIT=0 (build-2.log); ctest -> EXIT=8, `Totals: 29 passed, 3 failed`; the three failures are the three rows of `SaveRefusesNodesLoadCannotRebuild`, `firstChildElement("routinggraph").isNull()` returned FALSE at RoutingGraphTest.cpp:358 (test-2.log). RED confirmed.
- 4b reapply: `git apply .../fix.patch` -> EXIT=0; build EXIT=0 (build-3.log); ctest RoutingGraphTest Passed (test-3.log). GREEN confirmed.
- Header changed, so I rebuilt its dependents: `cmake --build build --target zene RoutingGraphLiveTest RoutingGraphScheduleTest AllocationProbeTest RackTest PatcherCommandsTest AutomationModesTest RoutingGraphTest -j4` -> EXIT=0 (build-4.log). `ctest -R 'RoutingGraph|AllocationProbe|Rack|PatcherCommands|AutomationModes'` -> EXIT=8 (test-4.log): RoutingGraphTest, RoutingGraphLiveTest, RoutingGraphScheduleTest, AllocationProbeTest, RackTest, PatcherCommandsTest, AutomationModesTest all Passed. The other 13 matches did not pass: 11 "Not Run" (executables not in the targets I built; not checked) and ControlDrumRackPads / ControlDrumRackChains failed with "build lists no loadable audiofileprocessor module" (environment: no loadable plugins here). I did not compare these two against a baseline run, so that attribution is unverified.

## Gates: NOT RUN (blocked)
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=1 (gates-1.log). It aborted before printing any table: the script runs `git -C .../gate-baselines/tree checkout -q --detach <sha>` and the lane guard refused it ("not allowed in a Bunny lane"). I did not work around the guard. So complexity, file-length and registration gate results are unverified. By inspection: `save()` gained one loop and one `&&` condition (CCN well under 10), no new file was added, and both product files and the test are already listed in tests/fork-sources.txt (lines 1364, 2217).

## Self-check
- Red/green: with the product change reverted, `ctest -R RoutingGraph` EXIT=8, `Totals: 29 passed, 3 failed` (the three `SaveRefusesNodesLoadCannotRebuild` rows, test-2.log). With it reapplied, RoutingGraphTest Passed (test-3.log); the ctest exit was 8 only because two other RoutingGraph executables were not built in that run, and they passed in test-4.log. The proof manifest records red_exit 8 and green_exit 0 for RoutingGraphTest alone.
- Deterministic: the test builds a graph in memory and inspects the DOM; no clock, sleep, thread or random input, and no seam needed.
- Complete: callers of `save()` are the two existing RoutingGraphTest cases only (no src/ caller, searched). Siblings: the four node types that `createNode()` does not know (chain_input, effect, rack_chain, rack_sum) are all covered by the `createNode()` check; `load()` is untouched.
- No collateral damage: graphs of loadable node types serialize exactly as before (existing round-trip tests pass); no project loading path calls `save()`; no limit added.
- Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
- Open: the gates item FAILs in submit_check because feature_check.py cannot run here (lane guard refuses its baseline `git checkout`). This is an environment block, not a gate result.
Delegation: Haiku ran the red/green/revert build-and-test sequence and the sibling-target build and ctest run; I read the resulting logs (tails) myself and wrote the fix, test and this report.

## Other findings
- `RoutingGraph::load()` still refuses `rack_sum`, which is stateless and could be loadable; left as is (outside this bug).

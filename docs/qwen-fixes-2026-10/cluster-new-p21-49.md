FIXED

new-p21-49: duplicate patcher edges are not refused by the wiring validation (and a self edge is reported as a cycle)

## Verdict: REAL, fixed at the validation

The finding's *mechanism* is wrong and its *symptom* is real in a narrower form; I reproduced both before
touching anything.

**What does not happen.** `wiringIsAcyclic()` does not count a duplicate edge twice in a way that can invent a
cycle. It builds the adjacency list and the indegree in the same loop (`src/core/ControlCommandsPatcherEdit.cpp:106-111`),
so a duplicate pushes one adjacency entry and one indegree, and the Kahn pass decrements once per adjacency
entry it also pushed (`:128-130`). The counts cancel. Measured: the duplicated wiring below passed the whole of
`validateWiring()` - the acyclic check included - and was refused later by the graph (RED run, `02-test-red.log`:
error kind **5 `Refused`**, not `3 InvalidArgs`).

**What does happen, and is the defect.** `ControlCommandsPatcherShared.h:65-70` and `docs/PATCHER-GRAPH.md:81-82`
both state the refusals `patcher.set_wiring` makes *before the chain is touched*, in this order: "an unknown
reference, **a repeated or self edge**, a port outside a node's arity, a cycle, and an output node the input
cannot reach", all as `invalid_args`. The check exists as `wiringEdgesAreDistinct()`
(`src/core/ControlCommandsPatcherEdit.cpp:166-195`) and nothing called it - it still carried `[[maybe_unused]]`
and a comment saying `PatchWiring::connect`'s refusal "currently reports the duplicate, so nothing calls this
helper yet" (`:156-163` before this change). Consequences, both measured in the RED run:

| request | before | after |
|---|---|---|
| the same edge twice (`input->effect:0`, `effect:0->effect:1`, `effect:0->effect:1`) | passed `validateWiring`, entered `EffectChain::setPatchWiring()`, was refused by `RoutingGraph::connect()` (`src/core/RoutingGraph.cpp:222`, "connection already exists") and came back as `Refused` - the kind reserved for a wiring that is valid for the node set - with no edge named | `invalid_args`, naming the edge: "two edges are the same connection (effect:0 port 0 -> effect:1 port 0)", nothing written |
| a self edge (`effect:0->effect:0`) | `invalid_args`, **"the wiring has a cycle: this graph is a DAG and a feedback path is not expressible in it"** (`:291`), from `wiringIsAcyclic()` at `:96` | `invalid_args`, "effect:0 cannot be connected to itself" |

So the reported misclassification is real in this function - it is what a self edge (the second half of the same
documented check) gets today - and a duplicate edge is a request error that the command never classifies as one.
The finding's fix line, "reject duplicates explicitly", is exactly the documented contract; I implemented that
rather than deduplicating silently, because two edges with the same ends *and* ports are an ambiguous request
and the graph refuses them anyway.

**Fix** (product diff: 17 lines, one hunk of comment and one call): `validateWiring()` now runs
`wiringEdgesAreDistinct()` second, between the reference check and the output-node check
(`src/core/ControlCommandsPatcherEdit.cpp:275`), matching the documented order; the helper lost its
`[[maybe_unused]]` marker and its note about being uncalled. `wiringIsAcyclic()` is unchanged and still answers
for genuine cycles (`refusalsWriteNothing` keeps passing; the 2-node cycle still says "cycle").

## Callers and siblings checked

* `control::validateWiring` has exactly one caller, `setWiring()` (`src/core/ControlCommandsPatcherEdit.cpp:377`),
  the only writer of the group; `patcher.get_state` is read-only.
* The GUI is not rejected by the new check: `PatcherCanvas::finishCable` only sends a cable the canvas does not
  already hold (`src/gui/PatcherCanvas.cpp:364`, `if (m_graph.indexOfEdge(edge) < 0) { ... }`), and the canvas
  rebuilds every edit from the state the command returned, which cannot contain duplicates. No GUI code changed,
  so no screenshot is required for this lane.
* Saved data: `EffectChain::loadPatchWiring()` (`src/core/EffectChainPatcher.cpp:249`) does not call
  `validateWiring` at all, and `PatchWiring::loadXml` accepts `<patchwiring>` as before, so an old project (or a
  file with a repeated edge) loads and is applied-or-dropped exactly as it was. `PatcherWiringPersistenceTest`
  passes (`10-test-family.log`).
* Undo: `patcher.set_wiring`'s inverse is the same command with the previously accepted wiring, which can never
  carry a duplicate; the refusal happens before the transaction is built, so undo stays one honest step
  (`ReversibilityUndoDeviceTest`, `ControlReversibilityTranscript` pass).
* Audio thread: no audio-path file is touched; `EffectChain::setPatchWiring()`/`rebuildRoutingGraph()` are
  unchanged, and the existing `aPatchedBlockAllocatesNothing` slot still measures 0 allocations per block.

## Regression test (test matrix)

Both slots are in the existing area test file, `tests/src/core/PatcherCommandsTest.cpp` (already registered in
`tests/fork-sources.txt`; no new file, no header changed).

| path | what it pins | where |
|---|---|---|
| failure - duplicate edge | `invalid_args`, names the edge, is not a cycle, nothing written | `:543 aDuplicateEdgeIsRefusedByName()` |
| failure - self edge | `invalid_args`, names the node, **not** a cycle, nothing written | `:568 aSelfEdgeIsRefusedByNameNotAsACycle()` |
| failure - genuine cycle | still `invalid_args` "cycle" | existing `refusalsWriteNothing()` |
| normal path | a valid authored wiring is accepted, renders, survives a rebuild | existing `editingTheWiringChangesTheRender()`, `theAuthoredWiringSurvivesADerivedRebuild()` |
| exhaustion | `edges` at `PatchWiring::MaxEdges` parses, one past it is refused | existing `anEdgesArrayIsRefusedBeyondTheDocumentedLimit()` |
| reconfiguration | `control.undo` restores the previous wiring; chain-of-one-effect edits | existing `controlUndoRestoresTheWiring()`, `aChainWithNoGraphRefusesAnEdit()` |
| audio thread | one block through a patched graph allocates nothing | existing `aPatchedBlockAllocatesNothing()` |
| platform | only `std::vector`/`QString` APIs already in the file; no Qt-6-only call added, so the Qt 5 / MSVC CI build is unaffected | - |

No wall-clock timing, sleep or race is involved: the slots drive registered commands synchronously and compare
the command's own reply and the state read back before/after.

## Commands and results (log folder `~/.config/kads/zene/state/runs/new-p21-49.r1/logs`)

| step | command | log | EXIT |
|---|---|---|---|
| RED build (test first) | `cmake --build build --target PatcherCommandsTest -j4` | `01-build-red.log` | 0 |
| RED test | `ctest -R PatcherCommandsTest --output-on-failure` (from `build/tests`) | `02-test-red.log` | **8** (`duplicate.errorKind 5 != 3`; self edge "the wiring has a cycle") |
| GREEN build | `cmake --build build --target zene PatcherCommandsTest -j4` | `03-build-green.log` | 0 |
| GREEN test | `ctest -R PatcherCommandsTest --output-on-failure` | `04-test-green.log` | 0 (1/1 passed) |
| GREEN slots, named | `./PatcherCommandsTest aDuplicateEdgeIsRefusedByName aSelfEdgeIsRefusedByNameNotAsACycle` | `06-test-green-slots.log` | 0 (4 passed, 0 failed) |
| family build, first attempt | `cmake --build build --target PatcherWiringPersistenceTest PatcherCanvasTest RoutingGraphTest RoutingGraphLiveTest ControlCommandsSnapshot ... -j4` | `07-build-family.log` | **2** - the four real targets built, then `make: No rule to make target 'ControlCommandsSnapshot'`: it is a ctest script test, not a build target |
| family build, rest | `cmake --build build --target ReversibilityUndoTest ReversibilityUndoDeviceTest RoutingGraphScheduleTest -j4` | `09-build-family2.log` | 0 |
| family membership | `ctest -N -R 'Patcher\|RoutingGraph\|ControlReversibility\|ReversibilityUndo\|ControlCommandsSnapshot'` | `08-ctest-list.log` | 0 - the ten tests below, and the three binaries still missing then |
| family tests | `ctest -R '^(PatcherCommandsTest\|PatcherWiringPersistenceTest\|PatcherCanvasTest\|RoutingGraphTest\|RoutingGraphLiveTest\|RoutingGraphScheduleTest\|ControlCommandsSnapshot\|ControlReversibilityTranscript\|ReversibilityUndoTest\|ReversibilityUndoDeviceTest)$' --output-on-failure` | `10-test-family.log` | 0 (10/10 passed, snapshot canary included) |
| 4b patch out | `git diff -- src/core/ControlCommandsPatcherEdit.cpp > $L/fix.patch` | - | 0 |
| 4b revert | `git apply -R $L/fix.patch` | - | 0 |
| 4b RED build | `cmake --build build --target PatcherCommandsTest -j4` | `11-build-red2.log` | 0 |
| 4b RED test | `ctest -R '^PatcherCommandsTest$' --output-on-failure` | `12-test-red2.log` | **8** (both new slots fail) |
| 4b re-apply | `git apply $L/fix.patch` | - | 0 |
| 4b GREEN build | `cmake --build build --target zene PatcherCommandsTest -j4` | `13-build-green2.log` | 0 |
| 4b GREEN test | `ctest -R '^PatcherCommandsTest$' --output-on-failure` | `14-test-green2.log` | 0 (1/1 passed) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `15-gates.log` | 0 |

Gate table (`15-gates.log`), unpiped exit 0:

```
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

## No collateral damage

No command, result schema, description or reversibility row changed, so `ControlCommandsSnapshot` and
`ControlReversibilityTranscript` do not move (both pass). No limit was added: the only new refusal is for a
request that was already refused (a duplicate) or refused for the wrong reason (a self edge), and the GUI's own
cable path cannot produce either. `src/gui` is untouched.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
  `git diff -- src/core/ControlCommandsPatcherEdit.cpp > $L/fix.patch` (EXIT 0) and `git apply -R $L/fix.patch`
  (EXIT 0), rebuilt (`11-build-red2.log`, EXIT 0) and ran `ctest -R '^PatcherCommandsTest$' --output-on-failure`:
  **EXIT 8**, `12-test-red2.log` - "Actual (duplicate.errorKind): 5, Expected (InvalidArgs): 3" and the self
  edge "the wiring has a cycle: this graph is a DAG ...". Re-applied (`git apply $L/fix.patch`, EXIT 0),
  rebuilt (`13-build-green2.log`, EXIT 0), reran: **EXIT 0**, `14-test-green2.log` (1/1 passed).
* **Deterministic.** No wall-clock timing, sleep, thread or injected timestamp: both slots call
  `ControlRegistry::instance()->invoke("patcher.set_wiring", ...)` synchronously and compare (a) the reply's
  `errorKind`/`errorMessage` and (b) `patcher.get_state` read back before and after (`QCOMPARE(readState(), before)`).
  The only input is the fixture's two-effect legacy chain built in `initTestCase()`, and the device thread is
  stopped there (`audioDev()->stopProcessing()`), so nothing races the assertions.
* **At the cause and complete.** `validateWiring()` is the single gate before `EffectChain::setPatchWiring()`
  (one caller, `ControlCommandsPatcherEdit.cpp:377`); the call is inserted at the position the header
  (`ControlCommandsPatcherShared.h:65-70`) and `docs/PATCHER-GRAPH.md:81-82` document, so the wrong-kind and
  wrong-diagnosis answers are replaced at their source rather than at the message. The GUI's cable path cannot
  send a duplicate (`src/gui/PatcherCanvas.cpp:364` checks `indexOfEdge` first), and the undo inverse re-sends a
  wiring the command previously accepted, so no sibling needed a change.
* **No collateral damage.** Saved data does not pass through `validateWiring`: `EffectChain::loadPatchWiring()`
  (`src/core/EffectChainPatcher.cpp:249`) and `PatchWiring::loadXml` are untouched, and
  `PatcherWiringPersistenceTest` passes. No limit was added or moved (the MaxEdges bound is the existing slot's
  and still passes). The only behaviour that changed is the two refusal answers: a duplicate is now
  `invalid_args` naming the edge instead of `refused` naming nothing, and a self edge is `invalid_args` naming
  the node instead of "the wiring has a cycle". Command ids, schemas, descriptions and reversibility rows are
  unchanged, so `ControlCommandsSnapshot` and `ControlReversibilityTranscript` pass (`10-test-family.log`, EXIT 0).
* **Verdict item (ALREADY-FIXED / FALSE-POSITIVE).** Not applicable: the verdict is FIXED, and the RED run above
  is the proof that the behaviour was wrong on this branch.
* **Sibling commands.** `patcher.get_state` is read-only and untouched - both slots read it before and after and
  compare it byte for byte, which is also how "nothing written" is asserted. `patcher.set_wiring` is the command
  that changed: its documented refusals (`invalid_args` for a repeated or self edge) now hold, its argument and
  result schemas, its description and its A16 `snapshot` row are untouched.

## Other findings

* `RoutingGraph::connect()` refuses `sourceId == destId` (`src/core/RoutingGraph.cpp:207`) although
  `RoutingGraphTest` also covers cycles; unchanged here.
* The pre-existing `refusalsWriteNothing()` comment (`tests/src/core/PatcherCommandsTest.cpp:497-503`) says the
  port-arity check runs before the cycle check, in the same sentence that lists "a repeated or self edge" first;
  the code order is now the documented one (reference, repeated/self, output node, arity, cycle, reachability).

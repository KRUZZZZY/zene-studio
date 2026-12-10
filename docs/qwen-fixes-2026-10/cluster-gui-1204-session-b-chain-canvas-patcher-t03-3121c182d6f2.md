FIXED

# cluster gui-1204-session-b-chain-canvas-patcher-t03-3121c182d6f2: the Chain Canvas explanation named an internal C++ method

The finding is **REAL** and is now **FIXED**. The read-only note under the Chain Canvas read
"... such a chain keeps its plain effect loop (EffectChain::rebuildRoutingGraph)". The cause is the
`reason` string the patcher state hands the canvas, not the canvas: the sentence was written for a
developer and the window prints it verbatim. The parenthetical is gone, the sibling `note` field of the
same object (which carried the same method name) is reworded to match, and a regression test drives the
real window and fails on the old text.

## Evidence that the bug is real (read this session)

- `src/core/ControlCommandsPatcher.cpp:215-220` (pre-fix) built `editable.reason` as
  `"this chain does not render through its routing graph, ... such a chain keeps its plain effect loop
  (EffectChain::rebuildRoutingGraph)"`. `EffectChain::rebuildRoutingGraph` is the engine's own C++
  method (`src/core/EffectChainPatcher.cpp:120`), so the explanation leaked an implementation name.
- `src/gui/PatcherGraph.cpp:70-71` copies that field into the model the canvas draws:
  `graph.reason = editability.value("reason").toString()`.
- `src/gui/PatcherCanvas.cpp:444` creates the persistent, read-only label (`objectName` `patcherNote`) and
  `:449-455` (`showNote`) prints the reason into it verbatim at `:452`:
  `tr("The cables are shown but cannot be changed here: %1").arg(graph.reason)`.
  The label is the "persistent note at the bottom" the finding names, and the reason is used for every
  non-routable chain, the built-in master chain the repro used included.
- Reproduced by execution this session: with the product change reverted, the new test fails and prints
  the whole sentence, method name and all (`test-1-red.log`, EXIT=8; `test-5-red-reverted.log`, EXIT=1,
  quoted in full below). That cannot happen if the pre-fix string were free of the name.
- Not on the brief's "by design" list: a `multi_grep` of `AGENTS.md` / `plans/CLAUDE-READ-FIRST.md` for
  `rebuildRoutingGraph` / `patcher` finds no "Verified facts" entry covering this text.

## The fix

- **`src/core/ControlCommandsPatcher.cpp:215-220`** - the `reason` sentence ends "... such a chain keeps
  its plain effect loop". One parenthetical removed; nothing else changes, so a client that reads
  `editable.reason` gets the same explanation without the code name, and `editable` / `node_set` /
  `persisted` are untouched.
- **`src/core/ControlCommandsPatcher.cpp:257-264`** - the sibling `note` of the same `patcher.get_state`
  object said "the wiring is re-applied on every `EffectChain::rebuildRoutingGraph()`"; it now says "on
  every rebuild of the graph". Same explanation, same meaning, no implementation name. Fixing one and
  leaving the other would have left the pair inconsistent, and both are prose for a reader.
- No GUI file changes. The window already shows whatever reason it is given, and the defect was the text
  it was handed; sanitising in the widget would have hidden the same developer phrasing from the next
  caller (the Rack > Chain Wiring dialog shows the same JSON).
- No control command added or removed. The `patcher.get_state` **description** in
  `ControlCommandsPatcher.cpp:292-297` never contained the reason/note text, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` and its canary are unchanged.
- No audio-path code is touched: both strings are built in a control-thread command handler
  (`patcherStateJson`, called from `getState`). Undo is not involved (read-only command, one honest step
  everywhere else).

## Siblings and callers checked

- `patcher.get_state` - the only producer of `reason` and `note` (`editabilityJson` is used at
  `ControlCommandsPatcher.cpp:256` and nowhere else, checked with fff `grep editabilityJson`).
- `patcher.set_wiring` - its refusal text lives in `src/core/EffectChainPatcher.cpp:106-115` and names
  no C++ symbol ("the wiring could not be applied to this chain's graph - a reference or a port the
  graph refuses ..."); left as is, it is already in the fixed shape.
- `PatcherGraph::fromState` and `PatcherCanvasWindow` read the field generically; no other reader of
  `reason` exists in `src/gui` (fff `grep patcherNote` / `grep graph.reason`).
- Re-routing the whole family: `PatcherCommandsTest` (the command), `PatcherWiringPersistenceTest` (the
  saved wiring) and `PatcherCanvasTest` (the window) all pass after the change (`test-7-family-final.log`).

## Test matrix (procedure step 3, before editing)

| Path | Where it is covered | Result |
| --- | --- | --- |
| normal path: a chain that routes through its graph | `PatcherCanvasTest::theCanvasShowsTheChainAsTheAgentReadsIt` (still green) - the editable note says "Drag from an output port..." and never carries a reason | PASS |
| the reported case: a chain with no graph, canvas shows the reason | new `theExplanationNamesNoImplementationDetail` - zero-device chain, `editable` false, reason non-empty, the `patcherNote` label shows it | PASS |
| agent surface for the same fields | the same test reads `patcher.get_state`'s `editable.reason` and `note` | PASS |
| a device that routes its own audio ports (audio-ports model) | `addingADeviceAppendsANode` (needs the shipped `amplifier`; unchanged, pre-existing skip when a build has no module) | PASS here |
| exhaustion / reconfiguration | no limit, counter or config value is added or read by this fix (two string literals); the paths above exhaust the field's producers | n/a |
| audio thread | the strings are built in a control-thread handler; no process/render code touched; no allocation, lock or log added anywhere on the audio path | n/a (by construction) |
| supported platforms | only `QStringLiteral` text changed; no Qt-6-only API, no path handling, no OS-specific code | builds as before |

The prerequisite for the whole test is the existing `PatcherCanvasTest` target and its
`PatcherCanvasWindow` fixture - both present in the tree; nothing was missing.

## RED, GREEN and the revert proof (commands and EXIT codes, copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1204-session-b-chain-canvas-patcher-t03-3121c182d6f2.r1/logs`

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PatcherCanvasTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^PatcherCanvasTest$' --output-on-failure` (test added, fix not yet) | **8** | `test-1-red.log` |
| 3 | `cmake --build build --target PatcherCanvasTest PatcherCommandsTest -j4` | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R '^(PatcherCanvasTest\|PatcherCommandsTest\|PatcherWiringPersistenceTest)$' --output-on-failure` | 8 - `PatcherWiringPersistenceTest` was **Not Run** (target not built yet, not a regression); `PatcherCanvasTest` and `PatcherCommandsTest` Passed | `test-2-green.log` |
| 5 | `cmake --build build --target zene PatcherCanvasTest PatcherCommandsTest PatcherWiringPersistenceTest -j4` | 0 | `build-3.log` |
| 6 | `cd build/tests && ctest -R '^(PatcherCanvasTest\|PatcherCommandsTest\|PatcherWiringPersistenceTest)$' --output-on-failure` | **0** (3/3) | `test-3-green.log` |
| 7 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./PatcherCanvasTest theExplanationNamesNoImplementationDetail` | **0** | `test-4-green-note-text.log` |

The RED message (step 2, `test-1-red.log`) is the bug itself:

```
FAIL!  : PatcherCanvasTest::theExplanationNamesNoImplementationDetail() 'explainsWithoutCodeNames(note->text())'
returned FALSE. (The cables are shown but cannot be changed here: this chain does not render through its
routing graph, so there is no wiring to replace: ... such a chain keeps its plain effect loop
(EffectChain::rebuildRoutingGraph))
```

The GREEN message (step 7, `test-4-green-note-text.log`) is the fixed sentence, printed by the test so the
record carries what a person reads:

```
QINFO  : ... canvas note: The cables are shown but cannot be changed here: this chain does not render
through its routing graph, so there is no wiring to replace: ... such a chain keeps its plain effect loop
```

### 4b: the test fails without the product change and passes with it (`4b-commands.log`, `fix.patch`)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git diff -- src/core/ControlCommandsPatcher.cpp > <logs>/fix.patch` (22 lines, product file only) | 0 | `fix.patch` |
| 2 | `git apply -R <logs>/fix.patch` - product change reverted, only the test file left modified | 0 | `apply-reverse.log` |
| 3 | `cmake --build build --target PatcherCanvasTest -j4` | 0 | `build-5-reverted.log` |
| 4 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./PatcherCanvasTest theExplanationNamesNoImplementationDetail` | **1** (FAIL - the old sentence with `(EffectChain::rebuildRoutingGraph)`) | `test-5-red-reverted.log` |
| 5 | `git apply <logs>/fix.patch` - product change restored (`git diff --stat`: 2 files, 36 insertions) | 0 | `apply-forward.log` |
| 6 | `cmake --build build --target zene PatcherCanvasTest -j4` | 0 | `build-6-restored.log` |
| 7 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./PatcherCanvasTest theExplanationNamesNoImplementationDetail` | **0** (PASS) | `test-6-green-restored.log` |
| 8 | `cd build/tests && ctest -R '^(PatcherCanvasTest\|PatcherCommandsTest\|PatcherWiringPersistenceTest)$' --output-on-failure` - final tree | **0** (3/3) | `test-7-family-final.log` |

## Gates (procedure step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - unpiped EXIT=**0**,
saved as `gates-1.log`:

```
feature-check kads-gui-1204-session-b-chain-canvas-patcher-t03-3121c182d6f2 (base 8e48d6bd3, 2 changed files)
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

Registration: `src/core/ControlCommandsPatcher.cpp` is a fork-owned file (already listed at
`tests/fork-sources.txt:1897`), `tests/src/gui/PatcherCanvasTest.cpp` is registered there too
(`tests/fork-sources.txt:3602`), so no list entry is added and both gates above pass on it.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Seen this session, step 4b above: reverted -> EXIT=1 (`test-5-red-reverted.log`, the FAIL line quotes the
old note), restored -> EXIT=0 (`test-6-green-restored.log`), and the same test failed in the first RED run
before any fix existed (`test-1-red.log`, EXIT=8).

**ASK: the test is deterministic - no wall-clock timing, sleeps or races.**
It uses no timer and no sleep. The fixture (`freshChain(0)`, `tests/src/gui/PatcherCanvasTest.cpp:374`)
creates one instrument track with zero devices, and `routesThroughGraph()` is false for a chain with no
effects (`src/core/EffectChainPatcher.cpp:131`, the `m_effects.empty()` early return), so the
non-routable reason is the deterministic state, not a race. The note is filled synchronously: the window
constructor calls `showNote()` (`src/gui/PatcherCanvas.cpp:449-455`) and `QApplication::processEvents()`
in the fixture has already run. No injected timestamps are needed because nothing depends on time.

**ASK: the fix is at the cause and complete - every caller and sibling checked and consistent.**
Cause: the `reason` literal (`ControlCommandsPatcher.cpp:215-220`) is the only place the canvas explanation
comes from; `PatcherGraph::fromState` and the label are generic readers. Sibling: the `note` field of the
same object (`:257-264`) carried the same name and is reworded; `patcher.set_wiring`'s refusal
(`EffectChainPatcher.cpp:106-115`) already named no C++ symbol, so it stays. Both fields are produced by
`patcherStateJson`, whose only caller is `getState` for `patcher.get_state`. `editabilityJson` has no other
caller (fff `grep editabilityJson`: definition `:207`, use `:256`).

**ASK: no collateral damage - old projects and saved data load as before, and no new limit hits other callers.**
Nothing in the save/load path is touched: the change is two string literals in a read-only command, so
`<fxchain>`/`<patchwiring>` parsing, the derived wiring and the persisted authored wiring are byte-identical
before and after (`PatcherWiringPersistenceTest`, which saves and reloads a chain, passes: `test-7-family-final.log`).
No limit, counter or validation was added, so no caller can be newly refused. The JSON keys, their types and
the `editable`/`note` slots are unchanged - only the prose.

**ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, cite the code.** Not applicable: the verdict is
FIXED, and the pre-fix text was reproduced by execution (`test-5-red-reverted.log`).

**ASK: sibling commands in the changed command file - is each consistent with the fix?**
The `patcher` group has two ids, `patcher.get_state` and `patcher.set_wiring`.
- `patcher.get_state` (`ControlCommandsPatcher.cpp`): fixed - `reason` and `note` now name no C++ symbol; the
  header comment at `:203-206` still names `EffectChain::rebuildRoutingGraph()` for developers, which is
  where that name belongs (source, not screen).
- `patcher.set_wiring` (`src/core/ControlCommandsPatcherEdit.cpp` and `EffectChainPatcher.cpp`): not affected -
  its schema, its error kinds and its refusal sentence are untouched, and that sentence already read as
  user-facing prose. No wiring behaviour changed, so no undo step and no journal entry changed.

**GUI evidence: no screenshot, and why.** No file under `src/gui/` changes in this fix - the canvas
already paints the note from the reason it is handed, and the defect was that sentence. A picture of the
canvas window is not reachable over the control socket: `window.screenshot` captures the main window and the
socket has no menu-trigger command, so the Rack > Chain Canvas... action cannot be driven from a script
(the same limit is recorded in `docs/qwen-fixes-2026-10/cluster-gui-1203-session-a-dawproject-import-export-b17-3b4bd1c257a9.md`).
The driven evidence is the test, which builds the real `PatcherCanvasWindow`, reads its `patcherNote`
label and prints the sentence it now carries (`test-4-green-note-text.log`, `test-6-green-restored.log`).

## Other findings (not fixed here)

- `routing.get_state`'s `note` (`src/core/ControlCommandsRouting.cpp:196-207`) still names
  `EffectChain::rebuildRoutingGraph` and cites `src/core/EffectChain.cpp:89`, `include/AudioPlugin.h:462`
  and `include/RoutingGraph.h`. That is a different command's agent-facing engineering note (it is written
  as a measured report with file:line references), not the canvas explanation this finding is about, so it
  is left for its own ticket rather than widened into this one.
- `tests/src/gui/PatcherCanvasTest.cpp` already contains `QSKIP` calls for builds without the `amplifier`
  module (`addingADeviceAppendsANode`, `removingTheSelectedDeviceUnloadsIt`). They predate this job and are
  untouched; the new test adds none.

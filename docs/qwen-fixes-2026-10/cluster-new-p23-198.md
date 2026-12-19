FIXED

# new-p23-198

## Verdict
REAL, fixed (rounds 1-2). `PatcherCanvas::removeSelected()` cleared
`m_selectedNode = -1` before dispatching `plugin.unload` and discarded the
result, so a refused unload left the device in the chain but no longer
selected. Round 1 restored the selection index; the reviewer then showed
the canvas still went blank on the Busy route because the failed state read
inside `dispatch()`'s refresh replaced the graph with an empty one, and the
round-1 test masked that with a manual `refresh()`. Round 2 fixes the blank
canvas at the cause in `refresh()` and extends the tests to assert the
visible graph/selection at the refusal moment, with no test-driven refresh.

## Evidence (verified this session)
- Pre-fix `src/gui/PatcherCanvas.cpp:288-289`: `m_selectedNode = -1;` before
  `dispatch("plugin.unload", ...)`, bool result discarded (`dispatch()`
  returns `ok` at `:239-244` pre-fix).
- Refusal routes with the device still present: handler early-return
  `src/core/ControlCommandsPlugin.cpp:356-362` (removal at `:383-387`), and
  the registry Busy gate `src/core/ControlRegistry.cpp:261-268` reached via
  `runCommand` -> `invoke()` (`src/gui/CommandRun.cpp:140`).
- Round-2 evidence (test-1-red.log, round-1 product code): after a refused
  unload under `setReady(false)`, `visibleNodes: 0, Expected (4)` - the
  selection index was restored but the visible graph was blank, exactly the
  reviewer's finding (`refresh()` emptied the graph at old `:83`).

## Fix
Round 1 (selection):
- `src/gui/PatcherCanvas.cpp` `removeSelected()`: dispatch first, clear to
  `-1` only on success, restore saved index on failure. Same pattern for
  the sibling `disconnectSelected()` (`applyWiring` now returns the dispatch
  result; declaration `include/PatcherCanvas.h:97`) and `moveSelected()`
  (restore original on failure), with empty-graph entry guards. All callers
  (Delete/Backspace key, context-menu Remove/Disconnect, window buttons,
  node drag) go through these slots unchanged.

Round 2 (visible graph, sent-back point):
- `src/gui/PatcherCanvas.cpp:72-101` `refresh()`: a failed
  `patcher.get_state` read no longer unconditionally replaces the graph
  with an empty one. If the target still resolves (`targetAlive`, `:77`),
  the last graph stays on screen; only when the target itself is gone is
  the graph cleared (`:88-92`). Stale-state care: while the state is
  unreadable, every mutating command through `dispatch()` meets the same
  readiness gate in `invoke()`, so no canvas edit applies and the kept
  graph remains the chain's actual graph; node/edge refs (`input`,
  `effect:<n>`) are positional into that unchanged chain, and any edit
  attempt re-derives ids from the live chain (`effectId()`), never from
  the kept graph alone. The next successful read replaces the kept graph
  wholesale (`:84-87`), so external changes resync then. A canvas first
  opened while unreadable starts from the default empty graph as before.

No commands added or changed; undo stays the single `plugin.unload` /
`plugin.move` / `patcher.set_wiring` step. Selection and graph are transient
UI state, never saved; no project/registration impact.

## Regression test
`tests/src/gui/PatcherCanvasTest.cpp` (already registered):
- `aRefusedUnloadKeepsTheDeviceSelected` (`:448`): `freshChain(3)`, click
  node 2, `setReady(false)`, click the real `patcherRemove` button. While
  still not ready and before any `refresh()`: asserts the visible graph has
  4 nodes and node 2 selected (`:458-463`), and captures the screenshot at
  that moment. Then readiness restored, re-asserted, and a final `refresh()`
  is only a resync check against `patcher.get_state`.
- `aRefusedMoveKeepsTheDeviceSelected` (`:476`): same sequence around the
  real `patcherMoveRight` button (`visibleNodes` at `:486-491`).
- `aCutThatStrandsTheOutputIsRefusedAndNothingChanges`: cable selection
  kept after the refused Delete-disconnect (handler-level refusal).
Deterministic: refusal injected via the `setReady` seam, no sleeps/timing;
readiness is restored before any QCOMPARE so a failure cannot leak it.

Commands (run log folder `new-p23-198.r2/logs`; EXIT unpiped):
- RED (extended tests on round-1 product): build-1.log EXIT=0, ctest
  test-1-red.log EXIT=8 (`visibleNodes: 0` in both refusal tests; Totals:
  15 passed, 2 failed).
- GREEN: build-2.log (`zene PatcherCanvasTest`) EXIT=0, ctest test-2-green.log
  EXIT=0; capture run test-3-shot.log EXIT=0; direct run of the three
  refusal cases test-4-direct.log EXIT=0 (all captured via
  `window.screenshot window=active`).
- Reversal proof (round-2 product diff): `git diff -- src/gui/PatcherCanvas.cpp
  > logs/fix.patch` EXIT=0, `git apply -R` EXIT=0, rebuild build-3-reversed.log
  EXIT=0, ctest test-5-reversed-red.log EXIT=8 (visibleNodes 0, 15 passed/
  2 failed); `git apply` EXIT=0, rebuild build-4-restored.log EXIT=0, ctest
  test-6-restored-green.log EXIT=0. Round-1 reversal proof (all product
  files) is in the r1 logs: EXIT=8 -> EXIT=0.
- `feature_check.py <worktree>` gates-1.log EXIT=0, RESULT: PASS (all 8).

Screenshots (opened and checked; captured at the refusal moment, still
not-ready, before any manual refresh):
- `patcher-refused-unload-keeps-selection.png` (17709 bytes, sha256
  dfa552c46ceb9c595c1b635d21b501e12f057c891e418bf68d2ace56ac71e9fb): Input +
  3 devices + cables visible, third node thick-selected, editable note kept
  (the preserved graph retains its editable flag; round 1's blank graph
  showed the read-only note instead).
- `patcher-refused-move-keeps-selection.png` (17709 bytes, sha256
  815869f3db1c4324e2d2d208ac1484f03873d5991a7791e5a4be04ec4456f5ec): first
  device selected, order unchanged.
- `patcher-refused-disconnect-keeps-cable.png` (17192 bytes, sha256
  b436c820a5459b9a648cff0a384d9974ac41312842ccab9c234941fdce253312): refused
  cable still thick/selected.

## Test matrix
| case | coverage |
|---|---|
| normal: unload/move/disconnect succeed | existing success tests still pass; selection cleared/follows as before |
| failure: Busy unload/move + failed state read | new tests assert visible graph (4 nodes) and selection before any refresh, while still not-ready |
| failure: handler refuses wiring | cut-that-strands test; cable selection kept |
| exhaustion/reconfiguration | target-gone clears the graph; next successful read replaces the kept graph; guards no-op stale-index actions against an empty graph |
| audio thread | GUI-thread widget code only |
| platforms | existing offscreen QtTest target; no Qt-6-only API added |

## Self-check
- REAL with evidence: yes (pre-fix lines, both refusal routes, and the
  round-1 `visibleNodes: 0` reproduction of the send-back point).
- Regression fails without fix / passes with it: yes, twice - round-2
  reversal EXIT=8 -> EXIT=0 (test-5/test-6), round-1 reversal in r1 logs.
  Deterministic seam (`setReady`), no sleeps/races/skips.
- Cause fixed, siblings checked: optimistic clears replaced by
  dispatch-first save/restore in all three selection paths; blank-graph
  cause fixed in `refresh()` for every dispatch caller, with target-gone
  still clearing and resync on the next successful read.
- No collateral damage: no commands/schemas added; saved state untouched;
  success behaviour preserved. The `count < 1` / edge-bounds guards only
  fire when there is no graph/device/edge to act on (a live selection after
  a successful refresh is always in range); keeping the last graph only
  applies while the target resolves and mutations are gate-refused, and is
  replaced wholesale on the next successful read.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (REAL/FIXED).
- Gates: `feature_check.py` PASS on the final diff (gates-1.log EXIT=0).
- GUI harness: real button clicks/key presses drive each entry point;
  screenshots taken via `window.screenshot` at the refusal moment and
  inspected (test-4-direct.log confirms the capture route).

## Other findings
- None.

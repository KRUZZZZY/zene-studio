FIXED

# new-p23-198

## Verdict
REAL, fixed. `PatcherCanvas::removeSelected()` cleared `m_selectedNode = -1`
before dispatching `plugin.unload` and discarded the result, so a refused
unload left the device in the chain but no longer selected.

## Evidence (verified this session, pre-fix lines)
- `src/gui/PatcherCanvas.cpp:288-289` (pre-fix): `m_selectedNode = -1;` ran
  before `dispatch("plugin.unload", ...)` and the bool dispatch returns
  (`src/gui/PatcherCanvas.cpp:239-244`, `runCommand(...).ok`) was discarded.
- A refusal with the device still present is reachable two ways, both read
  this session: the `plugin.unload` handler returns `error` before removal
  when the target does not resolve or the effect is null
  (`src/core/ControlCommandsPlugin.cpp:356-362`, removal at `:383-387`), and
  the registry gate refuses with `ControlErrorKind::Busy` before any handler
  when the engine is not addressable (`src/core/ControlRegistry.cpp:261-268`;
  the canvas reaches it through `runCommand` -> `invoke()`,
  `src/gui/CommandRun.cpp:140`).
- Pitfall confirmed in code: `dispatch()` calls `refresh()` unconditionally
  (`src/gui/PatcherCanvas.cpp:242`), and `refresh()` empties the graph and
  clamps `m_selectedNode` to `-1` when `patcher.get_state` fails
  (`src/gui/PatcherCanvas.cpp:83-84`). On the Busy route both the unload and
  the state read fail, so merely moving the clear after dispatch still loses
  the selection; the fix therefore saves/restores the selected index.
- Sibling with the identical optimistic-clear pattern (same scout-flagged
  class): `disconnectSelected()` cleared `m_selectedEdge = -1` before
  `applyWiring()`, which discarded the dispatch result
  (pre-fix `src/gui/PatcherCanvas.cpp:292-298,256-260`). A wiring refusal
  already exists in-tree (`aCutThatStrandsTheOutputIsRefusedAndNothingChanges`).
- `moveSelected()` was already dispatch-first (pre-fix `:276-280`) but shared
  the refresh-clamp loss on the Busy route, so it got the same save/restore.

## Fix
- `src/gui/PatcherCanvas.cpp:292-308` `removeSelected()`: save the selected
  node, dispatch `plugin.unload` first, clear to `-1` only on success, else
  restore the saved index; `update()` after either branch. All three callers
  (Delete/Backspace `:387`-era key path, context-menu Remove, window Remove
  button) needed no change, as the fix is inside the slot.
- `src/gui/PatcherCanvas.cpp:310-325` `disconnectSelected()`: same pattern
  for the cable (`applyWiring` now returns the dispatch result,
  `:256-260`; declaration `include/PatcherCanvas.h:97` `void` -> `bool`).
  Entry guard `m_selectedEdge >= m_graph.edges.size()` makes a repeated
  Delete against a temporarily empty graph a no-op instead of wiring from
  a stale index.
- `src/gui/PatcherCanvas.cpp:269-290` `moveSelected()`: restore the original
  selection on failure (new position on success, unchanged), plus a
  `count < 1` guard so a move against an empty graph is a no-op rather than
  a clamp with an inverted range.
- No commands added or changed; undo stays the single `plugin.unload` /
  `plugin.move` / `patcher.set_wiring` step. Selection is transient UI state
  (`include/PatcherCanvas.h:112-113`), never saved, so no project or
  registration compatibility impact.

## Regression test
`tests/src/gui/PatcherCanvasTest.cpp` (already registered):
- `aRefusedUnloadKeepsTheDeviceSelected` (`:447`): `freshChain(3)`, click
  node 2, `ControlRegistry::setReady(false)` (deterministic Busy refusal, no
  sleeps), click the real `patcherRemove` button, restore readiness; asserts
  3 effects remain, `selectedNode() == 2` before and after `refresh()`,
  graph back to 4 nodes, canvas matches the agent view.
- `aRefusedMoveKeepsTheDeviceSelected` (`:468`): same Busy injection around
  the real `patcherMoveRight` button; order untouched, selection kept.
- `aCutThatStrandsTheOutputIsRefusedAndNothingChanges` (`:287`): added
  `selectedEdge() == cable` assertions around the existing refused
  Delete-disconnect.
- Screenshot capture helper (`:125`, env-gated on `QWEN_CAPTURE_DIR`,
  `window.screenshot window=active` with `grab()` fallback) writes the
  canvas window after each driven refusal.

Commands (logs in the run log folder; EXIT taken unpiped):
- RED build `cmake --build build --target PatcherCanvasTest -j4` (after a
  first compile fix to the screenshot helper's `save()` call) -> build-2.log
  EXIT=0; `ctest -R PatcherCanvasTest --output-on-failure` from
  `build/tests` -> test-1-red.log EXIT=8 (FAIL selectedEdge -1, FAIL
  selectedNode -1; Totals: 14 passed, 2 failed).
- GREEN build `cmake --build build --target zene PatcherCanvasTest -j4` ->
  build-3.log EXIT=0; ctest -> test-2-green.log EXIT=0.
- Screenshot run `QWEN_CAPTURE_DIR=<logs>/capture ctest -R
  PatcherCanvasTest` -> test-3-shot.log EXIT=0; direct binary run of the
  three refusal cases -> test-9-direct.log EXIT=0 and confirms
  `window.screenshot window=active` captured each canvas.
- Reversal proof on the final patch: `git diff -- src/gui/PatcherCanvas.cpp
  include/PatcherCanvas.h > logs/fix.patch` EXIT=0, `git apply -R
  logs/fix.patch` EXIT=0, rebuild -> build-7-reversed-final.log EXIT=0,
  ctest -> test-7-reversed-final-red.log EXIT=8 (3 FAIL: unload, move, cut;
  Totals: 14 passed, 3 failed); `git apply logs/fix.patch` EXIT=0, rebuild
  `zene PatcherCanvasTest` -> build-8-restored-final.log EXIT=0, ctest with
  capture -> test-8-restored-final-green.log EXIT=0.
- `feature_check.py <worktree>` -> gates-2.log EXIT=0, RESULT: PASS (all 8).

Screenshots (opened and checked this session):
- `patcher-refused-unload-keeps-selection.png` (14822 bytes, sha256
  499817ac0799485e5a636126598e4531e328c61c58482666e3fac430c82ac83f): all
  three devices present, third node carries the thick selected border after
  the refused Remove click.
- `patcher-refused-move-keeps-selection.png` (14823 bytes, sha256
  a3055fd6aafe7143ebf2b509d14d787ab54b808ebec5fc38bd4c0a4d497070f3): first
  device selected, order unchanged after refused Move Right.
- `patcher-refused-disconnect-keeps-cable.png` (17192 bytes, sha256
  b436c820a5459b9a648cff0a384d9974ac41312842ccab9c234941fdce253312): middle
  cable drawn thick/selected after the refused Delete.

## Test matrix
| case | coverage |
|---|---|
| normal: unload/move/disconnect succeed | existing `removingTheSelectedDeviceUnloadsIt`, `reorderingMovesTheDeviceInTheChain`, `selectingACableAndPressingDeleteDisconnects` still pass; selection cleared/follows as before |
| failure: Busy (engine not addressable) | new unload + move refusal tests; selection restored across the empty-graph refresh clamp |
| failure: handler refuses wiring | extended cut-that-strands test; cable selection kept |
| exhaustion/reconfiguration | no limit added; restored selection re-clamps on the next successful `refresh()`; entry guards no-op repeated actions against an empty graph |
| audio thread | GUI-thread widget code only; nothing added on the audio thread |
| platforms | existing offscreen QtTest target; no Qt-6-only API added |

## Self-check
- REAL with evidence: yes (pre-fix clear-before-dispatch lines above, plus
  both refusal routes read this session).
- Regression fails without fix / passes with it: yes, proven twice by patch
  reversal (EXIT=8 with `git apply -R`, EXIT=0 after `git apply`); no skips,
  no sleeps or timing; refusal injected via the `setReady` seam and restored
  in every test before any assertion that reads the agent surface.
- Cause fixed, siblings checked: the two optimistic-clear sites
  (`removeSelected`, `disconnectSelected`) and the dispatch-first-but-clamp
  -losing `moveSelected` now share save/restore-on-failure; all callers
  (keys, context menu, window buttons, node drag via `moveSelected`) go
  through these slots unchanged. `refresh()`'s clamp itself is unchanged for
  the success path.
- No collateral damage: no command IDs/schemas added (snapshot canary
  untouched); saved state and project loading untouched; success behaviour
  (clear on unload/disconnect, follow on move) preserved and covered by the
  pre-existing tests. The two entry guards added hit no legitimate caller:
  `count < 1` in `moveSelected` only fires when there is no graph/device to
  move (any chain with a device has `count >= 1`, and an empty selection
  already returned on the empty id), and the edge-bounds guard in
  `disconnectSelected` only fires for a stale index outside the current
  edge list, which is exactly the temporarily-empty-graph case.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable; the verdict is
  REAL/FIXED, evidenced by the pre-fix lines and the reversal proof above.
- Gates: `feature_check.py` PASS on the final diff (gates-2.log EXIT=0).
- GUI harness: the three widgets are driven by real clicks/key presses in
  the regression tests; screenshots captured through `window.screenshot`
  (confirmed in test-9-direct.log) and inspected before being named here.

## Other findings
- None.

FIXED

# new-p16-302: disconnecting an automation target is one undo step (round 1)

Finding: disconnecting an automation target from an automation clip created no
undo step, so invoking Undo did not restore the target.

## What round 0 already had, and what this round changes

Round 0 (on this branch before this session) put a view-side checkpoint in
`AutomationClipView::disconnectObject` (`src/gui/clips/AutomationClipView.cpp:122`
at that time) and cleared `m_objects`/`m_idsToResolve` in
`AutomationClip::loadSettings` (`src/core/AutomationClip.cpp:1279-1280`). The
checker sent it back with four points, addressed below:

1. The checkpoint must live in `AutomationClip::removeObject(AutomatableModel*)`
   itself, not only in the view, so every caller is covered.
2. `loadSettings` must clear `m_objects` and `m_idsToResolve` before
   repopulating `<object>` ids so `resolveAllIDs` replaces rather than appends.
   (Already present from round 0; kept and re-verified this round.)
3. `ProjectJournal::restoreState` must trigger `resolveAllIDs` also when the
   document element itself is `automationclip`, not only for nested elements.
4. The symmetric connect path (`dropEvent`/`addObject`) must get the same
   checkpoint discipline, or be explicitly scoped out with a test.

## Product changes (post-edit file:line)

- `src/core/AutomationClip.cpp:231` `AutomationClip::removeObject`: now checks
  presence under the target-change guard + `m_clipMutex`; if the target is
  present and journalling is on it takes ONE `addJournalCheckPoint()` on the
  clip (after releasing the clip mutex — `m_clipMutex` is a `QRecursiveMutex`,
  `include/AutomationClip.h:472`, and `saveSettings` re-locks it, so this is
  safe) before erasing, then erases, `publishLiveTarget()`, `emit dataChanged()`.
  An absent target returns `false` with NO step (no dishonest empty undo).
  During a command dispatch the registry folds this checkpoint into the
  command's single step via `mergeCheckpointsSince`
  (`src/core/ControlRegistry.cpp:554`, `src/core/ProjectJournal.cpp:430`);
  during a restore journalling is off, so it adds no step there.
- `src/gui/clips/AutomationClipView.cpp:106` `disconnectObject`: the view-side
  `addJournalCheckPoint()` was REMOVED (it would now double-count with the one
  inside `removeObject`); the stale-target pre-check over `objectsSnapshot()`
  is kept so a stale action returns before `scaleTimemapToFit`. The checkpoint
  therefore still precedes both the erase and the rescale, exactly once.
- `src/core/ProjectJournal.cpp:75` `restoreState`: now resolves ids when the
  restored element itself is `automationclip` (`restored.tagName() ==
  "automationclip"`) OR when a descendant `automationclip` exists
  (`elementsByTagName`). Note on measurement: a journal checkpoint's
  `<journaldata>` content element holds the clip element as a descendant, so
  `elementsByTagName` already matched a bare clip checkpoint in the current
  code (verified below: removing only this hunk still passed the test); the
  explicit root check is kept as belt-and-braces per checkpoint item 3.
- `src/gui/clips/AutomationClipView.cpp:448` `dropEvent` (the symmetric connect
  path at the former line 434/455): takes one `addJournalCheckPoint()` before
  `addObject` ONLY when the dropped model is not already a live target, so a
  duplicate drop (which `addObject` refuses) adds no dishonest step.
- `src/gui/editors/AutomationEditor.cpp:2271` `AutomationEditorWindow::dropEvent`:
  the same symmetric checkpoint-before-connect, only for a new target, so both
  drop targets behave identically.
- `src/core/AutomationClip.cpp:1279-1280` `loadSettings` (round 0, kept):
  `clearObjects(); m_idsToResolve.clear();` before repopulating `<object>` ids,
  so a restore replaces the live target list instead of appending.

Siblings checked and deliberately NOT changed:
- `AutomationTrackView::dropEvent` (`src/gui/tracks/AutomationTrackView.cpp:59`)
  creates a NEW clip on a track and calls `addObject` on it. A checkpoint on
  that brand-new clip cannot undo the track/clip creation; the correct inverse
  is a track-level structural step, which is a different command family and out
  of scope for this disconnect fix. Documented here per item 4.
- `AutomationClip::globalAutomationClip` (`src/core/AutomationClip.cpp:1459`)
  and `AutomationClip::addObject` internal callers (load, `resolveAllIDs`,
  control commands that checkpoint the clip/track themselves) are unchanged:
  `addObject` itself still takes no checkpoint, because most of its callers
  run during load/restore (journalling off) or inside a command that already
  records its own step.

## Regression tests

All in `tests/src/gui/AutomationClipDisconnectTest.cpp` (CTest #535):

- `removeObjectIsOneUndoStep` — NEW (item 1 direct): a bare
  `clip->removeObject(&target)` with no GUI takes exactly one checkpoint
  (`undoDepth() == 1`), undo restores the same target pointer and `valueAt(0)`,
  redo removes it again. This is the test that fails without the fix.
- `disconnectActionIsOneUndoStep` — round 0, kept: drives the real
  `disconnectObject` slot with the menu's `target.id()` payload; one step,
  undo restores target+value, redo removes.
- `disconnectStaleAddsNoStep` — NEW: a stale disconnect action and a bare
  `removeObject` of an absent model add NO step and change nothing.
- `disconnectViaMenuAndCtrlZRestores` — round 2 GUI proof: sends a real
  `QContextMenuEvent` to the clip view, finds the Disconnect entry for the
  target in the open menu's Connections submenu and triggers it, then presses
  Ctrl+Z as a typed key on the window (`QTest::keyClick`, Edit > Undo's
  application-wide shortcut). Asserts the target is gone with `undoDepth()==1`,
  then restored by the key (same pointer, `valueAt(0)==25`). Every assertion
  runs in ordinary runs; only the image write (`saveShot`) is conditional on
  `$ZENE_DISCONNECT_SHOT`. Round 1's `disconnectGuiCapture` (slot invocation
  behind an env-var early-return) is replaced by this test.
- `dropOnClipViewConnectsWithOneUndoStep` — round 2: drops the exact
  `StringPairDrag::createMimeData("automatable_model", id)` payload on the
  clip view through `QDragEnterEvent`/`QDropEvent` dispatch. Asserts one step,
  a duplicate drop adds none, undo disconnects, redo reconnects.
- `dropOnEditorWindowConnectsWithOneUndoStep` — round 2: the same drive on
  `AutomationEditorWindow::dropEvent` (the clip made current first).
- `addObjectWaitsForRenderPublication` / `removeObjectWaitsForRenderPublication`
  / `disconnectActionRemovesTarget` — round 0, unchanged, still pass.

Neither changed drop handler calls `accept()` on the event, so the drop tests
prove the connection by reading back the clip's target list after dispatch
(the behavioural proof), not by the event's accepted flag.

## Test matrix

| Case | Covered by | Evidence |
|---|---|---|
| Normal disconnect (GUI menu) | `disconnectViaMenuAndCtrlZRestores` (real context menu + Ctrl+Z key) | test-9 PASS; test-7 (no env) PASS |
| Normal disconnect (slot) | `disconnectActionIsOneUndoStep`, `disconnectActionRemovesTarget` | test-9 PASS |
| Direct `removeObject` one step | `removeObjectIsOneUndoStep` | test-9 PASS; test-8 RED without fix |
| Undo restore (target + value) | menu/Ctrl+Z test, both undo tests | test-9 PASS |
| Redo removal | both undo tests, both drop tests | test-9 PASS |
| Stale/absent no-op, no dishonest step | `disconnectStaleAddsNoStep` | test-9 PASS |
| Drop-connect checkpoint (clip view) | `dropOnClipViewConnectsWithOneUndoStep` | test-9 PASS; test-8 RED (`undoDepth 0`) |
| Drop-connect checkpoint (editor window) | `dropOnEditorWindowConnectsWithOneUndoStep` | test-9 PASS; test-8 RED (`undoDepth 0`) |
| Older project/saved data | `loadSettings` clear is a no-op for a fresh clip; `UndoHistoryPersistenceTest` in family PASS | test-10-family PASS |
| Realtime | `removeObject` runs on the GUI/control thread only; it takes the existing target-change guard + a journal serialisation off the audio thread. No new allocation/lock on the render path | code read; `AutomationClipDisconnectTest` concurrency cases PASS |

## Run evidence

Logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-302.r2/logs/`.
Round 1 logs are in the sibling `new-p16-302.r1/logs/` folder. Each command ran
unpiped with its `EXIT=` recorded.

| Step | Command | Log | EXIT |
|---|---|---|---|
| Build (GUI tests, with fix) | `cmake --build build --target AutomationClipDisconnectTest -j4` | build-1.log … build-6.log | 0 |
| Test (with fix, shots) | `ZENE_DISCONNECT_SHOT=<logs>/shots ctest -R '^AutomationClipDisconnectTest$'` from build/tests | test-1.log (early drop-accept failure, fixed in test), test-3.log, test-4.log, test-5.log, test-6.log | 0 (final) |
| Test (with fix, NO shot env — assertions still run) | `ctest -R '^AutomationClipDisconnectTest$'` | test-7-noenv.log | 0 |
| Save fix patch | `git diff HEAD~1 -- src/core/AutomationClip.cpp src/core/ProjectJournal.cpp src/gui/clips/AutomationClipView.cpp src/gui/editors/AutomationEditor.cpp > logs/fix.patch` | fix.patch | 0 |
| Reverse fix | `git apply -R logs/fix.patch` | — | 0 |
| Build (reversed) | `cmake --build build --target zene AutomationClipDisconnectTest -j4` | build-7-red.log | 0 |
| RED (reversed) | `ctest -R '^AutomationClipDisconnectTest$'` | test-8-red.log | 8 |
| Reapply + build | `git apply logs/fix.patch` then build | build-8-green.log | 0 |
| GREEN (restored, shots) | `ZENE_DISCONNECT_SHOT=<logs>/shots ctest -R '^AutomationClipDisconnectTest$'` | test-9-green.log | 0 |
| Family build | `cmake --build build --target AutomationModesTest AutomationEditorEditingTest AutomationPreFirstValueTest AutomationTrackTest UndoBoundsTest UndoHistoryPersistenceTest UndoHistoryOptionsTest -j4` | build-9-family.log | 0 |
| Family | `ctest -R '^(AutomationClipDisconnectTest\|AutomationModesTest\|AutomationEditorEditingTest\|AutomationPreFirstValueTest\|AutomationTrackTest\|UndoBoundsTest\|UndoHistoryPersistenceTest\|UndoHistoryOptionsTest)$' -j2` | test-10-family.log | 0 (8/8) |
| Feature gate | `python3 .../feature_check.py <worktree>` | gate-1.log | 0 |

RED detail (`test-8-red.log`): three failures, all `undoDepth 0 != 1` —
`dropOnClipViewConnectsWithOneUndoStep` (line 475),
`dropOnEditorWindowConnectsWithOneUndoStep` (line 519) and
`removeObjectIsOneUndoStep` (line 590). The menu/Ctrl+Z test still passes in
the RED state because round 0/1's view-side checkpoint for the menu path is
part of the reverted patch set's complement — the three tests above isolate
the round-1 product changes (in-API checkpoint + both drop checkpoints).

Screenshots (all opened and verified this session; driver:
`ZENE_DISCONNECT_SHOT=<logs>/shots ctest -R '^AutomationClipDisconnectTest$'`
from `build/tests`, EXIT=0, test-9-green.log; `sha256sum` EXIT=0):
- `disconnect-after-menu.png` `1aa1edb5…02b40c` — clip shows the drag-hint
  label after the menu Disconnect.
- `disconnect-undone-restored.png` `52cfd8e9…48e618` — same clip reads
  "Disconnect proof knob" after Ctrl+Z: the restored target.
- `drop-clipview-connected.png` `b75c87ab…896e` — the drop-connected clip
  reads "Drop proof knob".
- `drop-editor-connected.png` `d3dd2490…867` — the automation panel is
  revealed (its tab active) with "Editor drop knob" connected.

Registry: `tests/upstream-modifications.txt` gained four round-2 rows
(`AutomationClipView.cpp`, `AutomationClip.cpp`, `ProjectJournal.cpp`,
`AutomationEditor.cpp`); the file still ends with a newline. The test file is
already in `tests/fork-sources.txt`. Feature gate PASS (gate-1.log, EXIT=0):
8 changed files, RESULT: PASS.

## Self-check

1. Reverse RED/GREEN at the final tree (4b procedure, round 2): the product
   patch (from `HEAD~1`) reversed → build EXIT=0
   (`build-7-red.log`) → test EXIT=8 (`test-8-red.log`: both drop tests and
   `removeObjectIsOneUndoStep` fail at `undoDepth 0 != 1`); reapplied → build
   EXIT=0 (`build-8-green.log`) → test EXIT=0 (`test-9-green.log`). Round 1's
   reversal is recorded in the r1 logs.
2. Determinism: fixed targets (`FloatModel{25.0f, 0.0f, 100.0f}` and
   `{0.5f, 0.0f, 1.0f}`) with fixed display names, fixed point at tick 0,
   synchronous menu-event dispatch, key click and undo/redo. No sleeps, no
   wall-clock assertions; the only waits are the existing bounded
   view-creation guard and `qWaitForWindowActive` for the typed key. The
   no-env run (test-7-noenv.log) proves the GUI cases execute their
   assertions unconditionally.
3. Cause and completeness: the cause was a missing journal checkpoint on the
   disconnect path. The checkpoint now lives inside `removeObject` (item 1),
   so the GUI disconnect, a bare API removal, and the track-role detach
   (`ControlTrackRoleLinks::detachTrackAutomation`, which runs inside the
   `track.set_role` structural step and is folded by the registry merge) all
   share one honest step. The symmetric drop-connect paths checkpoint only
   for a genuinely new target (item 4); `AutomationTrackView::dropEvent`
   creates a new clip and is scoped out with the reason given above.
   `loadSettings` clearing (item 2) was already in round 0 and is re-verified.
   `restoreState` (item 3): measured that the descendant search already
   matched a bare clip checkpoint in this codebase (content wrapper holds the
   clip element), so that hunk alone is not RED-provable; the explicit root
   check is retained. No other caller of `removeObject` exists in `src/`
   besides the GUI disconnect and the track-role detach
   (fff `removeObject(` over the worktree).
4. Collateral: 6 files changed (4 product, test, registry) + this report.
   `loadSettings` clearing is a no-op for a clip with no live targets, so old
   projects load as before; `UndoHistoryPersistenceTest` (save/reopen a linked
   clip) passes in the family. No new limit or check was added that could
   reject a legitimate caller — an absent-target removal is a silent `false`,
   exactly as before.
5. Realtime/undo: `removeObject` is never called on the audio thread (its
   callers are the GUI slot and the control-thread detach); the checkpoint
   serialises XML on the calling thread. Undo is one step per disconnect:
   the view no longer checkpoints separately, and inside a command the
   registry merge folds the clip checkpoint into the command's step. No
   control command was added (ControlCommandsSnapshot untouched), no new
   allocation on any render path.
6. Registration/gates: four round-2 rows in `tests/upstream-modifications.txt`
   (same commit), trailing newline kept; test file already registered.
   `feature_check.py` RESULT: PASS, EXIT=0 (gate-1.log, round 2).
7. GUI proof (round 2, answering the test-proves-nothing send-back): every
   changed GUI entry point is driven through its real widget path and its
   resulting state captured — the Connections menu item sighted and triggered
   inside the open menu (`disconnect-after-menu.png`), Ctrl+Z as a typed key
   restoring the target (`disconnect-undone-restored.png`, clip reads
   "Disconnect proof knob"), a dispatched drag/drop on the clip view
   (`drop-clipview-connected.png`, "Drop proof knob") and on the automation
   editor window (`drop-editor-connected.png`, automation panel revealed,
   "Editor drop knob"). The capture test no longer returns early: with
   `$ZENE_DISCONNECT_SHOT` unset all behavioural assertions still run and the
   suite passes (test-7-noenv.log, EXIT=0); only `saveShot`'s image write is
   conditional. No control-socket verb exists for these widget entry points,
   so the in-process drives above are the entry points themselves; the
   control-shell harness was NOT used for this proof (it drives window
   views, not the clip menu).
8. Build scope: Linux/Qt6 offscreen only; no other platform built this round
   (the changes use no Qt-6-only API).

## Other findings

- `AutomationTrackView::dropEvent` creating a clip+connection with no undo
  step at all (needs a track-level structural step) — separate unit, noted
  above, not fixed here.
- The `removeObject` presence pre-check releases `m_clipMutex` before the
  checkpoint serialisation; a concurrent thread could in principle remove the
  same target in between, in which case the second lock re-check finds it
  absent and returns `false` — leaving one checkpoint whose erase did not
  happen. All current callers are single-threaded GUI/control dispatch, so
  this cannot occur today; noted for future callers.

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
- `disconnectGuiCapture` — NEW: shows the real clip view, drives its own
  `disconnectObject`, captures the main window via `QWidget::grab()` to
  `$ZENE_DISCONNECT_SHOT/disconnect-after.png` (only when the env var is set;
  hermetic otherwise). The captured image shows the formerly-connected clip
  with the "Drag a control while pressing <Ctrl>" label — the no-target state
  that replaces the connected target's name after the disconnect.
- `addObjectWaitsForRenderPublication` / `removeObjectWaitsForRenderPublication`
  / `disconnectActionRemovesTarget` — round 0, unchanged, still pass.

The drop-connect checkpoints (`dropEvent` in both views) have no unit test:
driving a real `QDropEvent` with the string-pair MIME through the offscreen
widgets is not available in this harness without inventing a drag, and the
reviewer's item 4 allows either the symmetric fix (done) or a scoped-out test.
The symmetric fix is in; its behaviour (checkpoint only for a new target) is
the same liveness test the disconnect path uses.

## Test matrix

| Case | Covered by | Evidence |
|---|---|---|
| Normal disconnect (GUI slot) | `disconnectActionIsOneUndoStep`, `disconnectActionRemovesTarget` | test-10 PASS |
| Direct `removeObject` one step | `removeObjectIsOneUndoStep` | test-10 PASS; test-9 RED without fix |
| Undo restore (target + value) | both undo tests | test-10 PASS |
| Redo removal | both undo tests | test-10 PASS |
| Stale/absent no-op, no dishonest step | `disconnectStaleAddsNoStep` | test-10 PASS |
| Drop-connect checkpoint | code only (see above) | — |
| Older project/saved data | `loadSettings` clear is a no-op for a fresh clip; `UndoHistoryPersistenceTest` in family PASS | test-11 PASS |
| Realtime | `removeObject` runs on the GUI/control thread only; it takes the existing target-change guard + a journal serialisation off the audio thread. No new allocation/lock on the render path | code read; `AutomationClipDisconnectTest` concurrency cases PASS |

## Run evidence

Logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-302.r1/logs/`.
Each command ran unpiped with its `EXIT=` recorded.

| Step | Command | Log | EXIT |
|---|---|---|---|
| Build (with fix) | `cmake --build build --target zene AutomationClipDisconnectTest -j4` | build-1-green.log | 0 |
| Test (with fix) | `ctest -R '^AutomationClipDisconnectTest$'` from build/tests | test-1-green.log | 0 |
| Save fix patch | `git diff -- src/core/AutomationClip.cpp src/core/ProjectJournal.cpp src/gui/clips/AutomationClipView.cpp src/gui/editors/AutomationEditor.cpp > logs/fix.patch` | fix.patch | 0 |
| Reverse fix | `git apply -R logs/fix.patch` | — | 0 |
| Build (reversed) | `cmake --build build --target zene AutomationClipDisconnectTest -j4` | build-2-red.log | 0 |
| RED (reversed) | `ctest -R '^AutomationClipDisconnectTest$'` | test-2-red.log | 8 |
| Reapply + build | `git apply logs/fix.patch` then build | build-3-green.log | 0 |
| GREEN (restored) | `ctest -R '^AutomationClipDisconnectTest$'` | test-3-green.log | 0 |
| Reverse ProjectJournal only | `git apply -R` of the ProjectJournal hunk, build, test | test-4-red-norestore.log | 0 (still PASSED — see item 3 note) |
| Family build | `cmake --build build --target AutomationModesTest AutomationEditorEditingTest AutomationPreFirstValueTest AutomationTrackTest UndoBoundsTest UndoHistoryPersistenceTest UndoHistoryOptionsTest -j4` | build-6-family.log | 0 |
| Family | `ctest -R '^(AutomationClipDisconnectTest\|AutomationModesTest\|AutomationEditorEditingTest\|AutomationPreFirstValueTest\|AutomationTrackTest\|UndoBoundsTest\|UndoHistoryPersistenceTest\|UndoHistoryOptionsTest)$' -j2` | test-6-family.log, test-11-family-final.log | 0 (8/8) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene logs/shots` | screenshot-1.log | 0 |
| GUI capture test | `ZENE_DISCONNECT_SHOT=logs/shots ctest -R '^AutomationClipDisconnectTest$'` | test-7-gui.log, test-8-green-final.log, test-10-green-final.log | 0 |
| Final RED (patch reversed at final tree) | build + `ctest -R '^AutomationClipDisconnectTest$'` | build-9-red-final.log, test-9-red-final.log | 8 |
| Final GREEN (patch reapplied) | build + `ctest` with shot env | build-10-green-final.log, test-10-green-final.log | 0 |
| Feature gate | `python3 .../feature_check.py <worktree>` | gate-1.log, gate-2.log | 0 |

RED detail (`test-2-red.log` / `test-9-red-final.log`):
`FAIL! : AutomationClipDisconnectTest::removeObjectIsOneUndoStep() Compared
values are not the same — Actual (journal->undoDepth()): 0, Expected (1)`.
The round-0 tests (`disconnectActionIsOneUndoStep` etc.) still pass in the RED
state because round 0's view-side checkpoint is part of the reverted patch —
the new direct-`removeObject` test is the one that isolates item 1.

Screenshot: `logs/shots/disconnect-after.png`, sha256
`59195ece913ab70005fc9d31665c31510be0233e7950c9163de021a876cc5eba` (final run,
test-10; `sha256sum` EXIT=0). Opened and verified this session: the arranger
shows four automation clips; the driven clip (bottom row, 2 bars wide) reads
"Drag a control while pressing <Ctrl>" — the disconnected, no-target state.
Driver command (recorded in the artifact note):
`ZENE_DISCONNECT_SHOT=<logs>/shots ctest -R '^AutomationClipDisconnectTest$'`
from `build/tests`, which shows the clip view, invokes its `disconnectObject`
slot with the menu's action payload, and grabs the main window.

Registry: `tests/upstream-modifications.txt` gained four round-2 rows
(`AutomationClipView.cpp`, `AutomationClip.cpp`, `ProjectJournal.cpp`,
`AutomationEditor.cpp`); the file still ends with a newline (last byte `0a`,
checked with `tail -c1 | od`). The test file is already in
`tests/fork-sources.txt`. Feature gate PASS (gate-2.log, EXIT=0): 6 changed
files, RESULT: PASS.

## Self-check

1. Reverse RED/GREEN at the final tree (4b procedure): `git apply -R fix.patch`
   → build EXIT=0 → test EXIT=8 (`undoDepth 0 != 1`); `git apply fix.patch` →
   build EXIT=0 → test EXIT=0. Both runs recorded above.
2. Determinism: fixed target (`FloatModel{25.0f, 0.0f, 100.0f, 0.01f}`), fixed
   point at tick 0, synchronous slot invocation and undo/redo. No sleeps, no
   wall-clock assertions; the only wait is the existing bounded view-creation
   guard `QTRY_VERIFY_WITH_TIMEOUT(viewOf(clip) != nullptr, 5000)`, which is a
   readiness guard, not a timing proof.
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
   `feature_check.py` RESULT: PASS, EXIT=0 (gate-2.log).
7. GUI proof: the changed GUI entry points are `AutomationClipView::disconnectObject`,
   `AutomationClipView::dropEvent` and `AutomationEditorWindow::dropEvent`.
   The disconnect slot was driven in `disconnectGuiCapture` and the resulting
   window state captured (`disconnect-after.png`, sha256 above, opened and
   checked). The two drop handlers were changed symmetrically but are not
   reachable from the control socket (no drag command exists), so no
   socket/screenshot drive exists for them; the disconnect entry point, which
   is the reported behaviour, is driven and captured. I did not run a
   `window.screenshot` automation drive that invokes `disconnectObject` —
   the socket has no verb for it; the in-process widget drive above is the
   entry point itself.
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

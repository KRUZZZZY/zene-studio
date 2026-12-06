FIXED

Cluster new-p9-9: the clip context menu could be deleted while its stack frame was using it.

## Bug and fix

`ClipView::contextMenuEvent` built a stack `QMenu` parented to the clip view and
called `exec()`, which runs a nested event loop. Deleting the view during that loop
(a project load) destroyed the parented stack menu underneath `exec()`.

- `src/gui/clips/ClipView.cpp:1172` — the main menu is now an unparented stack
  `QMenu` (`parentWidget() == nullptr`), so parent destruction cannot delete it.
- `src/gui/clips/ClipView.cpp:1173-1174` — `const QPointer<ClipView> guard(this)`
  plus `connect(this, &QObject::destroyed, &contextMenu, &QMenu::close)`, so
  deleting the view/clip ends `exec()` instead of orphaning it. After `exec()`
  returns at `src/gui/clips/ClipView.cpp:1243`, the `!guard` check returns without
  touching the (possibly dead) view.
- `src/gui/clips/ClipView.cpp:1230` — the stack colour submenu parented to the view
  is replaced by the owning overload
  `auto* colorMenu = contextMenu.addMenu(icon, tr("Clip color"))`: a heap child of
  the menu, deleted exactly once at scope exit, keeping its `this`-receiver slots
  (Change/Reset/Pick random).
- `src/gui/clips/ClipView.cpp` (contextMenuEvent) — every context-less `[this]`
  lambda in `QMenu::addAction` (Remove, Cut, Copy, Paste, Mute) became
  `addAction(...)` + `connect(action, &QAction::triggered, this, [this]{...})`, so
  the connection dies with the view instead of firing into a deleted `this`.
- `src/gui/clips/MidiClipView.cpp:310-319,341-344` — the same conversion for the
  `[this]` lambdas in `MidiClipView::constructContextMenu` (Merge Selection,
  Clear notes out of bounds, and the Make Unique sibling). Action order is
  unchanged: no action is added, removed or reordered, so the subclasses that
  insert at `actions()[0..3]` still land where they did.

Sibling check: `PatternClipView::constructContextMenu`
(`src/gui/clips/PatternClipView.cpp:63`), `AutomationClipView::constructContextMenu`
(`src/gui/clips/AutomationClipView.cpp:170`) and
`SampleClipView::constructContextMenu` (`src/gui/clips/SampleClipView.cpp:114`)
were read: all their menu connections already use a `this` receiver
(`SLOT(...)` / member-pointer connects / clip receivers); none had a context-less
`[this]` lambda to convert.

## Regression test

`ArrangerTimelineTest::aClipContextMenuSurvivesItsViewBeingDeleted`
(`tests/src/gui/ArrangerTimelineTest.cpp:307` declaration,
`:445` definition), in the already-registered file, using its existing
`guitest::startGui`/`clipAt`/`viewOf` harness. It creates a clip, sends it a
`QContextMenuEvent`, and from a `QTimer::singleShot(0)` firing inside the menu's
nested loop it records whether the open menu is the view's child, then deletes
the view. It asserts the menu opened, was not parented to the view, the view is
gone (`QPointer` null, `viewOf(clip) == nullptr`) and `sendEvent` returned with
no abort. An env-gated capture (`NEW_P9_9_PROOF_PNG`, inert in a normal ctest
run, following the `GUI_1201_PROOF_PNG` precedent in the same file) saves the
open menu for the screenshot evidence below.

## Evidence: commands and EXIT codes

All logs are in the run log folder as numbered files (`build-N.log`, `test-N.log`).

RED (test written first, product unchanged):

- `cmake --build build --target ArrangerTimelineTest -j4` EXIT=0 (`build-1.log`)
- `ctest -R '^ArrangerTimelineTest$' --output-on-failure` (from `build/tests`)
  EXIT=8 (`test-1-red.log`): `double free or corruption (out)`, `Received signal 6
  (SIGABRT)` in `aClipContextMenuSurvivesItsViewBeingDeleted`.

GREEN (with the fix):

- `cmake --build build --target ArrangerTimelineTest zene -j4` EXIT=0 (`build-2.log`)
- `ctest -R '^ArrangerTimelineTest$' --output-on-failure` EXIT=0 (`test-2-green.log`)

4b revert/restore proof (with the final test file):

- `git diff -- src/gui/clips/ClipView.cpp src/gui/clips/MidiClipView.cpp > .../logs/fix.patch` EXIT=0,
  `git apply -R .../logs/fix.patch` EXIT=0
- `cmake --build build --target ArrangerTimelineTest -j4` EXIT=0 (`build-7-red2.log`)
- `timeout 120 ./ArrangerTimelineTest aClipContextMenuSurvivesItsViewBeingDeleted`
  EXIT=124 (`test-9-red-final.log`): `double free or corruption (out)`,
  `Received signal 6 (SIGABRT)` — the harness's crash dump then hangs, which the
  120 s timeout kills. The earlier full-suite ctest run above shows the same abort
  to ctest's own timeout, EXIT=8.
- `git apply .../logs/fix.patch` EXIT=0
- `cmake --build build --target ArrangerTimelineTest zene -j4` EXIT=0 (`build-8-green-final.log`)
- `ctest -R '^ArrangerTimelineTest$' --output-on-failure` EXIT=0 (`test-10-green-final.log`)

Related menu families (the converted lambdas are exercised by ClipMuteRepaintTest's
own context-menu path):

- `cmake --build build --target MidiClipStepMenuTest ClipMuteRepaintTest SampleClipContextMenuTest -j4` EXIT=0 (`build-5-related.log`)
- `ctest -R '^(ClipMuteRepaintTest|SampleClipContextMenuTest|MidiClipStepMenuTest)$' --output-on-failure` EXIT=0 (`test-6-related.log`)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT=0 (`feature-check-1.log`): every gate PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length).

GUI screenshot evidence:

- `cmake --build build --target ArrangerTimelineTest -j4` EXIT=0 (`build-6-shot.log`)
- `NEW_P9_9_PROOF_PNG=<logdir>/clip-context-menu.png timeout 120 ./ArrangerTimelineTest aClipContextMenuSurvivesItsViewBeingDeleted`
  EXIT=0 (`test-7-shot.log`); the image was opened and checked: it shows the open
  clip context menu with the converted items in their original order (Open in
  piano-roll … Delete, Cut, Copy, Paste, Mute/unmute, Clip color submenu,
  Enable auto-resize, Clear all notes, Clear notes out of bounds, Reset name,
  Change name, Add steps, Remove steps, Clone Steps).
  `clip-context-menu.png` sha256
  `bbff702efb90c7a18f653e10f2519e9b19349eb7bddff155f094f881b6952d61` (32,565 bytes).

## Self-check

- ? The regression test FAILS with the product change reverted and PASSES with it:
  reverted — `test-9-red-final.log` EXIT=124 with SIGABRT double-free (and the
  pre-fix full-suite `test-1-red.log` EXIT=8, same abort); restored — `test-10-green-final.log`
  EXIT=0, and `test-8-green-final.log` EXIT=0 for the full ArrangerTimelineTest suite.
- ? The test is deterministic (no wall-clock timing, sleeps or races): the only
  synchronisation seam is `QTimer::singleShot(0)` scheduled before the
  `QContextMenuEvent` is sent, so it can only fire inside the menu's nested
  `exec()` loop, after the menu is shown; the deletion then happens exactly there.
  No sleeps, no timestamps, no polling. The env-gated PNG capture is inert unless
  `NEW_P9_9_PROOF_PNG` is set.
- ? The fix is at the cause and complete: the cause was menu ownership by the view
  plus context-less connections. The main menu is unparented with a
  `destroyed -> close` guard (`ClipView.cpp:1172-1174`), the colour submenu uses
  the owning `addMenu` overload (`ClipView.cpp:1230`), and every context-less
  `[this]` lambda in `ClipView::contextMenuEvent` and
  `MidiClipView::constructContextMenu` (including the Make Unique sibling at
  `MidiClipView.cpp:341`) is now receiver-context. The three other
  `constructContextMenu` overrides (Pattern/Automation/Sample) were read and
  already use `this` receivers. Action creation order is unchanged, so subclass
  insertions at `actions()[0..3]` are unaffected; the screenshot shows the
  resulting order.
- ? No collateral damage: no project/save format, limit or check changed — the
  change is purely object lifetime/connection context in two menu builders, so old
  projects load exactly as before. The full ArrangerTimelineTest suite passes
  (`test-10-green-final.log` EXIT=0) and so do the related context-menu families
  (`test-6-related.log` EXIT=0). No new control commands, nothing on the audio thread.
- ? ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict is FIXED;
  the pre-fix code at `ClipView.cpp` `QMenu contextMenu(this)` / `QMenu colorMenu`
  parented the menus to the view, and the red runs above show the double-free it caused.

Pre-commit submit check: `submit-check-1.log` EXIT=1 with FAILs only for the not-yet-committed
tree/report (expected at that point); the post-commit re-run is recorded in the session log.

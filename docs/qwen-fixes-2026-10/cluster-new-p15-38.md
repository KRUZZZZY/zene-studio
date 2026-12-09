FIXED

## Finding

`ControllerRackView::deleteController()` stored the controller in a raw pointer, then called
`QMessageBox::exec()`. The modal loop can run queued actions that remove that controller, after which
confirming the dialog passed the dangling pointer to `Song::removeController()` — deleting a
replacement controller allocated at the same address, or invoking undefined behaviour on the stale
pointer value.

## Evidence and decision: REAL

- Pre-fix code (`src/gui/ControllerRackView.cpp:121-141` on this branch before the fix):
  `Controller * c = _view->getController();`, then when `c->connectionCount() > 0` it called
  `msgBox.exec()`, and afterwards unconditionally called `song->removeController( c )` with the raw
  pointer captured before the dialog.
- `Song::removeController(Controller*)` (`src/core/Song.cpp:3219-3231`) locates the controller by
  pointer value in `m_controllers`, emits `controllerRemoved`, and deletes it. A stale pointer value
  therefore does nothing only while no live controller occupies that address; a replacement at the
  same address is found and deleted. The regression test below demonstrates exactly that deletion on
  the unfixed code.
- Reachability of the intervening removal: `QMessageBox::exec()` pumps a nested event loop, and
  queued/external actions do run in it (the test drives one with `QTimer::singleShot(0, …)`, which
  fires inside the modal loop). `Song::removeController()` is also called from
  `plugins/PeakControllerEffect/PeakControllerEffect.cpp:91` and `Song::removeAllControllers()`
  (`src/core/Song.cpp:2823-2831`), so removal does not depend on this dialog remaining the only actor.
- The existing deferred-removal guard at `src/gui/ControllerRackView.cpp:178-185` (a `QPointer` on
  the view, checked against `m_controllerViews` before calling `deleteController`) protects entry to
  `deleteController()`, but not the span across the modal dialog inside it. That is the gap fixed here.

## Fix

`src/gui/ControllerRackView.cpp:123-161` (`deleteController`):

- Returns immediately on a null view.
- Holds the controller in a `QPointer<Controller>` (`:132`) across `msgBox.exec()` (`:142`).
- After the dialog, returns if the guarded pointer is null (`:148-151`) — the controller was removed
  while the box was up.
- Rechecks that the still-live controller is present in the current song's `controllers()` list
  (`:153-159`) before calling `song->removeController(controller.data())` (`:160`).

Behaviour is otherwise unchanged: no dialog when `connectionCount() == 0`, cancel still returns
early, a confirmed still-present controller is still removed exactly once by the same
`Song::removeController()` call.

Siblings checked, deliberately unchanged:

- The only caller of `deleteController` is the deferred lambda at
  `src/gui/ControllerRackView.cpp:178-185`, which already guards the view; the new guard inside
  `deleteController` covers the later span that caller cannot cover.
- `EffectRackView::deletePlugin()` (`src/gui/EffectRackView.cpp:147-155`) is the closest sibling but
  has no modal event loop between capturing its pointer and using it, so it does not have this defect
  and was not touched.

## Regression test

`tests/src/gui/RackDeferredLifetimeTest.cpp` (existing file for this area; three new slots):

- `aControllerRemovedDuringItsConfirmDialogLeavesItsReplacementAlone` (`:211`) — the bug. A connected
  `AddressProbeController` (`:102`, an `LfoController` allocated from one fixed static slot instead
  of the heap) asks for deletion; inside the dialog's nested loop a `QTimer::singleShot(0, …)` handler
  removes it through `Song::removeController()`, placement-constructs the replacement at exactly the
  dead controller's address, adds it to the song, and clicks OK. Confirming must leave the
  replacement (and its rack view) in place. On the unfixed code the confirming `removeController`
  finds the replacement by the stale address and deletes it: the slot fails at
  `'replacementGuard != nullptr' returned FALSE`.
- `aConnectedControllerConfirmedInItsDialogIsRemoved` (`:257`) — normal path: a connected controller
  that is still present is removed when OK is clicked.
- `aConnectedControllerRejectedInItsDialogStays` (`:288`) — cancel path: the controller stays.

The test is deterministic and allocator-independent: the replacement address is forced by
construction in the probe's static slot (placement new at the slot address), not by hoping the heap
reuses a freed chunk. The modal-loop interleaving is forced by `QTimer::singleShot(0, …)` queued
before `deleteController()` is entered, which fires inside `QMessageBox::exec()`'s nested loop; no
sleeps, no wall-clock timing, no threads. OK/Cancel are driven by clicking the real
`QMessageBox` buttons (`clickMessageBoxButton`, `tests/src/gui/RackDeferredLifetimeTest.cpp:137`), because `QDialog::accept()` returns
`Accepted`, not `QMessageBox::Ok`, and the product code compares against `QMessageBox::Ok`.

An earlier heap-reuse version of the ABA arrangement was abandoned during development: it depended
on glibc tcache/unsorted-bin behaviour after `Song::removeController()`'s `setModified()` emit, and
failed its own precondition (`test-red-2.log`, EXIT=8, `reusedAddress returned FALSE`). The static
slot probe replaced it; no product code was involved in that change.

## Commands run and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-38.r1/logs`. The banned
`LMMS_PLUGIN_DIR` was never set by me; the test file's own `LMMS_TEST_PLUGIN_DIR` handling is
unchanged. The `amplifier` plugin target was built because this build tree had no
`libamplifier` module and the pre-existing effect cases in this test file need it
(first run without it: `test-red-1.log`, effect slots fail with "Plugin not found").

| Step | Command | EXIT (log) |
| --- | --- | --- |
| RED build (test only, product unfixed) | `cmake --build build --target RackDeferredLifetimeTest amplifier -j4` | 0 (`build-red-5.log`; `build-red-2.log` EXIT=2 was a missing `<QAbstractButton>` include in the test, fixed test-side) |
| RED run | `ctest -R '^RackDeferredLifetimeTest$' --output-on-failure` (from `build/tests`) | 8 (`test-red-3.log`: 8 passed, 1 failed — `aControllerRemovedDuringItsConfirmDialogLeavesItsReplacementAlone`, `replacementGuard != nullptr` FALSE) |
| GREEN build | `cmake --build build --target RackDeferredLifetimeTest amplifier zene -j4` | 0 (`build-green-1.log`) |
| GREEN run | `ctest -R '^RackDeferredLifetimeTest$' --output-on-failure` (from `build/tests`) | 0 (`test-green-1.log`: 100% tests passed out of 1) |
| 4b revert | `git diff -- src/gui/ControllerRackView.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | 0 |
| 4b rebuild (reverted) | `cmake --build build --target RackDeferredLifetimeTest amplifier zene -j4` | 0 (`build-revert-1.log`) |
| 4b RED run (reverted) | `ctest -R '^RackDeferredLifetimeTest$' --output-on-failure` (from `build/tests`) | 8 (`test-revert-1.log`: 8 passed, 1 failed, same slot and assertion as RED above) |
| 4b restore | `git apply …/logs/fix.patch` | 0 |
| 4b rebuild (restored) | `cmake --build build --target RackDeferredLifetimeTest amplifier zene -j4` | 0 (`build-restore-1.log`) |
| 4b GREEN run (restored) | `ctest -R '^RackDeferredLifetimeTest$' --output-on-failure` (from `build/tests`) | 0 (`test-restore-1.log`: 100% tests passed out of 1) |
| Family build | `cmake --build build --target MidiControllerMenuTest EffectRackAddTest RackMenuTest RackTest ControllerTemplateMenuTest LfoControllerUserWaveTest -j4` | 0 (`build-family-1.log`) |
| Family run | `ctest -R '^(RackDeferredLifetimeTest\|MidiControllerMenuTest\|EffectRackAddTest\|RackMenuTest\|RackTest\|ControllerTemplateMenuTest\|LfoControllerUserWaveTest)$' --output-on-failure` (from `build/tests`) | 0 (`test-family-1.log`: 100% tests passed out of 7) |
| Screenshots | `ZENE_CONTROLLER_DELETE_DIALOG_PNG=…/controller-delete-dialog.png ZENE_CONTROLLER_RACK_PNG=…/controller-rack-after.png ctest -R '^RackDeferredLifetimeTest$' -V --output-on-failure` (from `build/tests`) | 0 (`test-green-shot-2.log`: Totals 9 passed, 0 failed, 0 skipped) |
| GUI harness | `python3 tests/control-shell.py build/zene …/logs/ui-harness` | 0 (`gui-harness-2.log`: `PASS: shell control-surface driver (every check held)`; three `window.screenshot` PNGs in `ui-harness/`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-38` | 0 (`gates-1.log`: all 8 rows PASS, `RESULT: PASS`) |

Screenshots (the very dialog/rack the test drives, grabbed via `QWidget::grab()` when the
environment variables above are set; opened and inspected this session):

| Picture | sha256 | What it shows |
| --- | --- | --- |
| `controller-delete-dialog.png` | `98457111ee10344e4546616667bb70fc35d9672795b9199e44bb5c9805dbcf48` | The real Confirm Delete `QMessageBox` ("Confirm delete? There are existing connection(s) associated with this controller. There is no way to undo.") with OK focused, captured inside its modal loop by the regression handler. |
| `controller-rack-after.png` | `d3594dec548f11590c5c39dfd7e7afd3bbf008cfcdc125ace25a872ddacee01a` | The Controller Rack after the dialog was confirmed: the replacement "LFO Controller / Controller 1" is still present. On the unfixed code this controller is deleted by the confirming call and the rack is empty. |

Why the pictures came from the test's own widgets rather than a control-socket `window.screenshot`:
no registered command opens this modal confirmation (`deleteController` is reached only from the
controller view's removal action), and `window.screenshot` can only capture the main/active window;
adding a command for a bug fix is out of scope (it would move the
`ControlCommandsSnapshot` canary). The GUI harness was still run on the rebuilt `zene`
(`gui-harness-2.log`, EXIT=0), producing its three `window.screenshot` PNGs.

## Files

- `src/gui/ControllerRackView.cpp` — the fix. Inherited file, already registered in
  `tests/upstream-modifications.txt`; this commit appends a `cluster new-p15-38` entry there.
- `tests/src/gui/RackDeferredLifetimeTest.cpp` — three regression slots plus the `AddressProbeController`
  probe and dialog-button helpers. Already listed in `tests/fork-sources.txt:3372`; no new file, so
  no list change is needed for it.
- `tests/upstream-modifications.txt` — one appended line for the product change, ending with a newline.
- `docs/qwen-fixes-2026-10/cluster-new-p15-38.md` — this report.

No new product file, no new control command, no header change (only the `.cpp` changed; `zene` and
the test were rebuilt after it), nothing on the audio thread.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted with `git apply -R …/logs/fix.patch` (EXIT=0), rebuilt (EXIT=0, `build-revert-1.log`),
  ran `ctest -R '^RackDeferredLifetimeTest$'` from `build/tests`: EXIT=8 (`test-revert-1.log`,
  8 passed / 1 failed, failing slot `aControllerRemovedDuringItsConfirmDialogLeavesItsReplacementAlone`
  at `'replacementGuard != nullptr' returned FALSE`). Restored with `git apply …/logs/fix.patch`
  (EXIT=0), rebuilt (EXIT=0, `build-restore-1.log`), reran: EXIT=0 (`test-restore-1.log`, 100% passed).
  The original RED before the fix was also EXIT=8 (`test-red-3.log`) with the same assertion.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** The interleaving is forced by `QTimer::singleShot(0, …)` queued before entering
  `deleteController()`, which fires inside the `QMessageBox::exec()` nested loop (the established
  idiom in `tests/src/gui/TrackRenderMenuTest.cpp:98`). The ABA address reuse is forced by
  construction: `AddressProbeController` allocates from one fixed static slot and the replacement is
  placement-constructed at that same address, so no heap allocator behaviour is involved. Buttons are
  clicked synchronously (`clickMessageBoxButton`, `tests/src/gui/RackDeferredLifetimeTest.cpp:137`). No `sleep`, no `QTest::qWait`, no threads.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** Cause: the raw pointer held across `exec()` in `deleteController`
  (`src/gui/ControllerRackView.cpp`, pre-fix `:121-141`). The only caller is the deferred lambda at
  `:178-185`, which already `QPointer`-guards the view before entry and is unchanged; the new guard
  covers the modal span. The closest sibling, `EffectRackView::deletePlugin()`
  (`src/gui/EffectRackView.cpp:147-155`), has no modal loop and does not share the defect. Family
  run: 7/7 passed (`test-family-1.log`, EXIT=0), including `MidiControllerMenuTest`,
  `EffectRackAddTest`, `RackMenuTest`, `RackTest`, `ControllerTemplateMenuTest` and
  `LfoControllerUserWaveTest`.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** No serialisation, save/load,
  or `Song` behaviour changed; `deleteController` still calls the same
  `Song::removeController()` exactly once for a live controller still in the song. The only new
  checks are "guarded pointer is null" and "controller is in `song->controllers()`", which can only
  stop the removal of a controller that has already been removed (or replaced at the same address);
  no legitimate caller is affected because the deferred caller already required the view to be a
  live rack member. No limit was added. GUI-thread only: no allocation, lock, or logging was added
  to any realtime/audio path, and no control command was added.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it.** Not applicable — verdict is FIXED/REAL, with evidence above
  (`src/gui/ControllerRackView.cpp` pre-fix `:121-141`, `src/core/Song.cpp:3219-3231`, and the RED
  run proving the replacement deletion).
- **Gates.** `feature_check.py` EXIT=0 (`gates-1.log`): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and
  file-length PASS ("no new item in your files"). No skip was added to any test; no existing test,
  gate, or ratchet was weakened.

## Other findings

- `ControllerView::renameController()` (`src/gui/ControllerView.cpp:123-140`) has the same shape:
  it calls the modal `QInputDialog::getText()` and then uses the captured `Controller*` and member
  widgets (`m_controllerDlg`, `m_nameLabel`). If a queued action removed the controller during that
  dialog, the post-dialog code would touch dead objects. Not part of this finding (the finding names
  only `deleteController`), so it was left unchanged here; it is a candidate for an identical
  `QPointer` guard in a follow-up.

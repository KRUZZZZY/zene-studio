FIXED

# Cluster new-p9-225 — removing a control could destroy the button during its own mouse event

## Verdict and reachability

REAL (latent in this tree, fixed at the cause). `LinkedModelGroupView::addControl`
(`src/gui/LinkedModelGroupViews.cpp`) connected the remove button's `clicked`
signal with `Qt::DirectConnection` to a lambda that synchronously called
`LinkedModelGroup::removeControl(controlModel)` and `delete controlModel`.
`removeControl` emits `modelRemoved` (`src/core/LinkedModelGroups.cpp:121`,
`eraseRegisteredModel`); a subscriber that removes the view row
(`LinkedModelGroupView::removeControl`, `src/gui/LinkedModelGroupViews.cpp`)
deletes the box widget that is the button's parent (`delete wdg` in
`removeControl`) while `QAbstractButton` is still unwinding the click/mouse
event. The RED run below proves the button (and the model) are already gone
when `QPushButton::click()` returns on the unfixed code.

Reachability: the only production `addControl` caller is
`src/gui/Lv2ViewBase.cpp:119-123`, which passes `removable=false`, so the
remove button is never built for LV2 today, and no production code connects
`modelRemoved` to the view (`rg modelRemoved src include` finds only the
emitter at `src/core/LinkedModelGroups.cpp:121` and the declaration at
`include/LinkedModelGroups.h:115`; the same was recorded for new-p9-224 and
new-p10-210). The defect is therefore latent: any caller that passes
`removable=true` and wires `modelRemoved` to the view row (the handling the
in-code comment "(will also remove it from the UI)" assumes) destroys the
sender mid-event. The fix removes that class of failure at the button, which
is the entry point the finding names.

## The fix (`src/gui/LinkedModelGroupViews.cpp`)

- The `clicked` slot now only captures a `QPointer<AutomatableModel>` and
  posts the removal with `QMetaObject::invokeMethod(this, ..., Qt::QueuedConnection)`.
  The queued body (runs after the click/mouse event has unwound) does exactly
  what the old slot did, in the same order: `m_model->removeControl(model)`
  (emits `modelRemoved`, whose subscriber may now safely delete the row),
  then `delete model`.
- The queued call is bound to the view (`this`): if the view is destroyed
  before it runs, Qt drops it instead of dereferencing a dead view. The
  `QPointer` guard covers the model being destroyed by other means in the
  meantime (the deferred body returns without touching it).
- `LinkedModelGroupView::removeControl` itself is unchanged (synchronous
  layout-item + widget deletion, as fixed by new-p9-226/new-p10-210): it is
  now only reached from outside the button's event (from the queued body via
  `modelRemoved`, or from direct callers), never from inside `clicked`.
  Qt docs (`QObject::deleteLater`, qobject.html): deferred deletion happens
  "when control returns to the event loop" — the queued invocation has the
  same property. This matches the existing deferred-removal pattern in
  `src/gui/ControllerRackView.cpp:178-185` (queued removal guarded by a
  `QPointer`).

Callers and siblings checked: `addControl` — one production caller
(`Lv2ViewBase.cpp:119`, signature unchanged, `removable=false` unaffected);
`LinkedModelGroup::removeControl` — this button and tests
(`tests/src/core/AutomatableModelTest.cpp:272`, `LinkedModelGroupsTest.cpp`)
— behaviour unchanged, still emits `modelRemoved` then the caller deletes;
`LinkedModelGroup::eraseRegisteredModel` destroyed-callback — unchanged;
`modelChanged`/`removeControl` (view) — unchanged. No header change
(`include/LinkedModelGroupViews.h` untouched; `<QPointer>` added in the .cpp),
no control command added, nothing on the audio thread (GUI-thread click path
only; the posted call allocates a queued meta-call on the GUI thread, as the
old direct call allocated `toStdString()` there too).

## Regression test

`tests/src/gui/LinkedModelGroupViewLifetimeTest.cpp`,
`clickingRemoveDoesNotDestroyTheButtonDuringTheClick`: builds a real
`LinkedModelGroup` + `FloatModel` (Engine started in `initTestCase`, as
`AutomatableModelTest` does — the first RED build without it segfaulted in
the `AutomatableModel` constructor at `Engine::audioEngine()->framesPerPeriod()`,
`src/core/AutomatableModel.cpp:153`, which is a test-setup fault, fixed by
adding the init), adds a removable control, connects `modelRemoved` to the
view row removal, clicks the button, and asserts: button and model still
alive, model still in the group, layout item still present immediately after
`click()` returns; after `QCoreApplication::processEvents()` the button and
model are gone, the group is empty and the layout item is cleared.

Test matrix: normal path (deferred removal completes: covered); failure path
(synchronous destruction during the click: RED below); exhaustion (repeated
clicks before the loop turns post two queued calls — the second finds the
`QPointer` null or the entry already erased by `eraseRegisteredModel`'s
identity check, `src/core/LinkedModelGroups.cpp:118-119`, and does nothing;
not separately slotted); reconfiguration (view destroyed before the queued
call runs: Qt drops the call bound to `this`; model then lives/dies with its
group owner as before); audio thread (n/a, GUI only); platforms (offscreen
QtTest, no platform code).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-225.r1/logs`
(`LOG` below). `-j4` throughout; ctest run from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| Baseline build | `cmake --build build --target LinkedModelGroupViewLifetimeTest -j4` | 0 | `build-baseline-1.log` |
| Baseline test | `ctest -R '^LinkedModelGroupViewLifetimeTest$' --output-on-failure` | 0 | `test-baseline-1.log` |
| RED build (test added, no fix; Engine init added after first attempt) | `cmake --build build --target LinkedModelGroupViewLifetimeTest -j4` | 0 | `build-red-2.log` |
| RED test (unfixed) | `ctest -R '^LinkedModelGroupViewLifetimeTest$' --output-on-failure` | 8 — `FAIL! clickingRemoveDoesNotDestroyTheButtonDuringTheClick() '!watchedButton.isNull()' returned FALSE (remove button destroyed during its own clicked signal) Loc: LinkedModelGroupViewLifetimeTest.cpp(264)`, 5 passed 1 failed | `test-red-2.log` |
| 4b save patch | `git diff -- src/gui/LinkedModelGroupViews.cpp > $LOG/fix.patch` | 0 | `fix.patch` |
| 4b revert product only | `git apply -R $LOG/fix.patch` | 0 | `4b-revert.log` |
| 4b rebuild unfixed | `cmake --build build --target LinkedModelGroupViewLifetimeTest -j4` | 0 | `build-4b-unfixed.log` |
| 4b test unfixed (must FAIL) | `ctest -R '^LinkedModelGroupViewLifetimeTest$' --output-on-failure` | 8 | `test-4b-unfixed.log` |
| 4b re-apply | `git apply $LOG/fix.patch` | 0 | `4b-reapply.log` |
| 4b rebuild fixed (+`zene`) | `cmake --build build --target LinkedModelGroupViewLifetimeTest zene -j4` | 0 | `build-4b-fixed.log` |
| 4b test fixed (must PASS) | `ctest -R '^LinkedModelGroupViewLifetimeTest$' --output-on-failure` | 0 | `test-4b-fixed.log`; also `test-green-1.log` EXIT=0 |
| Siblings build | `cmake --build build --target Lv2ViewBaseLifetimeTest AutomatableModelTest LinkedModelGroupsTest -j4` | 0 | `build-siblings-1.log` |
| Siblings test | `ctest -R 'Lv2ViewBaseLifetimeTest\|AutomatableModelTest\|LinkedModelGroupsTest' --output-on-failure` | 0 (3/3) | `test-siblings-1.log` |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene $LOG/shots` | 0 — every check held, three view screenshots rendered | `gui-harness-1.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD` | 0 (all 8 PASS) | `gates-1.log` (2 files), re-run after ledger+report as `gates-2.log` |

GUI evidence note: the harness screenshot (`$LOG/shots/shell-arrange.png`,
sha256 `69850c4fe96656c3b344f05583349d85e631f5e618faed29327ee38616892821`,
viewed this session: main arrange shell) proves the rebuilt app runs and
renders under the control socket. It cannot show the changed entry point:
the remove button exists only for `removable=true`, which no production
caller passes (`Lv2ViewBase.cpp:123` passes `false`), so there is no socket
path that builds it. The driven interaction for this fix is the widget-level
click in the regression test above (`QPushButton::click()` on the real
button in a real `LinkedModelGroupView`); a shell screenshot would show a
state the fix does not change, which the brief forbids capturing as evidence.

## Files committed

- `src/gui/LinkedModelGroupViews.cpp` (deferred removal; `<QPointer>` include)
- `tests/src/gui/LinkedModelGroupViewLifetimeTest.cpp` (new slot + Engine init + includes)
- `tests/upstream-modifications.txt` (two ledger lines, this cluster, both files)
- `docs/qwen-fixes-2026-10/cluster-new-p9-225.md` (this report)

No new files, no control commands, no canary/snapshot changes. Ledger lines
appended at the end of `tests/upstream-modifications.txt` (file ends with a
newline).

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES with it.**
   Yes: RED on the original code EXIT=8 (`test-red-2.log`, FAIL at
   `LinkedModelGroupViewLifetimeTest.cpp(264)`); 4b pair with the saved
   `fix.patch` — reverse-applied EXIT=8 (`test-4b-unfixed.log`), re-applied
   EXIT=0 (`test-4b-fixed.log`). Commands and EXIT codes in the table above.
2. **Deterministic.** Yes. No clock, sleep, timer or thread: the click is
   `QPushButton::click()` (direct `clicked` emission), the assertion point is
   immediately after it returns, and the deferral seam is the Qt event queue
   drained explicitly with `QCoreApplication::processEvents()` — the same
   seam `ControllerRackView`'s deferred removal uses. Injected values are the
   fixed `FloatModel(0,0,1,0.1)` and fixed ids/display strings.
3. **Fix at the cause and complete.** The cause is synchronous model removal
   + deletion inside the sender's own `clicked`/mouse event. Every caller and
   sibling was checked (see "Callers and siblings" above): the sole
   production `addControl` caller, both `removeControl`s (group and view),
   the destroyed-model callback, and `modelChanged`. The view's
   `removeControl` keeps its synchronous contract for non-button callers; the
   button path no longer reaches it mid-event. `Control` is not a `QObject`,
   so no `QPointer<Control>` guard is possible — the guard is on the model
   (a `QObject`) and the queued call is bound to the view.
4. **No collateral damage.** Saved data, project format and undo are
   untouched (GUI lifetime only; no persistence code, no command). No limit
   or check was added. The only caller-visible change is timing: the row
   disappears on the next event-loop turn instead of inside the click —
   one frame later, which is the fix. The three pre-existing slots and the
   sibling families pass (`test-siblings-1.log` EXIT=0, 3/3; full
   `LinkedModelGroupViewLifetimeTest` EXIT=0).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict is
   FIXED (RED above shows the defect on this branch).

## Other findings (not fixed here)

- `LinkedModelGroupView::addControl` still silently drops a duplicate control
  id (`m_widgets.emplace` refuses the second; noted in new-p9-224). Separate
  finding, unchanged.
- No production subscriber connects `modelRemoved` to the view, so a
  `removable=true` control's row is removed only if a future caller wires it;
  that wiring gap (new-p10-210) is unchanged by this fix.

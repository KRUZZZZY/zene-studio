FALSE-POSITIVE

# cluster new-p21-133 - the Delay XY pad's raw `FloatModel*` (finding "BUG 5", `plugins/Delay/DelayControlsDialog.h/cpp`)

The finding is conditional: the pad "stores raw `FloatModel*` and accesses them in paint/mouse after the
effect/controls may be destroyed **if the editor dialog outlives its device**". The pointers are raw
(`plugins/Delay/DelayControlsDialog.cpp:84-92`, used at `:97-110` and `:139-156`), but the condition is never
reached in this product: the dialog is created, owned and destroyed by the device's own view
(`src/gui/EffectView.cpp:130-136`, `:150-153`), and every path that destroys the device destroys that view - and
with it the dialog and the pad - first. Measured, not assumed: `DelayControlsDialogTeardownTest` opens the real
dialog on a real rack and records the order on four paths; the record is `dialog,device` on the three removal
paths and `dialog` alone when the view itself goes, and the run exits 0 (round 2: `test-01-green.log`,
`test-04-green-restored-all.log`, `test-06-green-restored-all.log`; round 1: `test-03-direct.log`). The finding's fix ("guard models or close
dialog on device destruction") describes what the product already does.

## The code that makes the condition unreachable

The dialog is not a free-floating window: `EffectView` builds it as the device's controls view and hands it to a
sub-window it then owns.

- `src/gui/EffectView.cpp:130` - `m_controlView = effect()->controls()->createView();` (the `DelayControlsDialog`,
  whose constructor creates the `XyPad`: `plugins/Delay/DelayControlsDialog.cpp:76`).
- `src/gui/EffectView.cpp:133` - `m_subWindow = getGUI()->mainWindow()->addWindowedWidget(m_controlView);`
  (`src/gui/MainWindow.cpp:789-809`: the widget becomes the sub-window's child).
- `src/gui/EffectView.cpp:150-153` - `~EffectView() { delete m_subWindow; }` - the sub-window takes the dialog,
  and the pad in it, down with the view.

The models the pad points at belong to the device and die with it, never before it:
`plugins/Delay/DelayEffect.h:52` (`DelayControls m_delayControls;` by value) and
`plugins/Delay/DelayControls.h:72-76` (the six models are members of those controls). So "the dialog goes first"
is also "the models are still alive whenever the pad can paint or drag".

Every removal path deletes the view before the device:

1. **The agent's removal** (`plugin.unload`, and the undo step of `plugin.load`):
   `src/core/ControlCommandsPlugin.cpp:383-387` -> `control::detachEffect()` (`src/core/ControlStructuralSupport.cpp:680-686`)
   -> `EffectChain::removeEffect()`. That function ends with `emit dataChanged();`
   (`src/core/EffectChain.cpp:345`), and `ModelView` connects a model's `dataChanged()` to its view's `update()`
   slot (`src/gui/ModelView.cpp:93`; `EffectRackView::update` is that slot, `include/EffectRackView.h`). The rack's
   `update()` deletes any view whose effect has left the list (`src/gui/EffectRackView.cpp:232`), which deletes the
   sub-window and the dialog. Only afterwards does the command call `effect->deleteLater()`
   (`src/core/ControlCommandsPlugin.cpp:387`).
2. **The rack's own "Remove this plugin"**: `src/gui/EffectRackView.cpp:147-155` - `delete view;` (line 151) runs
   *before* `fxChain()->removeEffect( e )` (line 152) and `e->deleteLater()` (line 153).
3. **A chain cleared under its devices** - a track or channel going, a preset replacing the chain, the project
   closing: `src/core/EffectChain.cpp:543-572` emits `aboutToClear()` (line 554) *before* it deletes the first
   device; the rack is connected to it (`src/gui/EffectRackView.cpp:293`) and `clearViews()` deletes every view
   (`:95-103`). `~EffectChain()` calls the same `clear()` (`:150-153`), and `EffectChain::loadSettings()` starts
   with `clear()` too (`:203`), so a channel's chain going and a preset load are the same door.

Only one product caller creates an effect's control dialog (`EffectView`); `src/core`,
`plugins/*/*Controls.cpp` and the control commands never call `createView()`, and nothing else keeps a
`DelayControlsDialog` alive. The pad's own null-model guard from cluster new-p15-51
(`DelayControlsDialog.h:79-81`, `DelayControlsDialog.cpp:99`, `:141`) is the defensive half that already existed.

## The measurement

`tests/src/plugins/DelayControlsDialogTeardownTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`, `tests/upstream-modifications.txt`). It builds the Delay
plugin's own sources into the test (the `DelayControlsTest` shape), starts the real `GuiApplication`, puts a real
`DelayEffect` on a mixer channel's insert chain, builds an `EffectRackView`, opens the dialog through the view's own
`editControls()` (what the view's Controls button is connected to, `src/gui/EffectView.cpp:127-128`), asserts the
dialog is shown and holds an `XyPad`, then records `dialog` / `device` from `QObject::destroyed` and drives the
removal. Four cases - the three paths above plus "the view goes" - each assert the record is
`QStringList{"dialog", "device"}` (or `{"dialog"}` for the view case, with the device still on its chain).

Commands, from the worktree and `build/tests` (`EXIT=` is the unpiped shell exit code):

| Command | Log | Exit |
| --- | --- | --- |
| `cmake --build build --target cmake_check_build_system` | `build-05-reconfigure.log` | 0 |
| `cmake --build build --target DelayControlsDialogTeardownTest DelayControlsTest -j4` | `build-06-test.log` | 0 |
| `ctest -R '^(DelayControlsDialogTeardownTest\|DelayControlsTest)$' --output-on-failure` | `test-02-both.log` | 0 (2/2) |
| `./DelayControlsDialogTeardownTest` (binary, `QT_QPA_PLATFORM=offscreen`) | `test-03-direct.log` | 0 (`Totals: 6 passed, 0 failed, 0 skipped`) |
| `cmake --build build --target XyPadPairTest EffectEditorTeardownTest -j4` | `build-09-neighbours.log` | 0 |
| `ctest -R '^(DelayControlsDialogTeardownTest\|DelayControlsTest\|XyPadPairTest\|EffectEditorTeardownTest)$'` | `test-06-family.log` | 0 (4/4) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-02-feature-check.log` | 0 (all eight gates PASS) |

Round 2 (the rework) re-ran the green baseline and both controls on the same branch, all in
`new-p21-133.r2/logs`:

| Command | Log | Exit |
| --- | --- | --- |
| `cmake --build build --target DelayControlsDialogTeardownTest -j4` | `build-01-green.log` | 0 |
| `./DelayControlsDialogTeardownTest` (committed tree) | `test-01-green.log` | 0 (6 passed) |
| `cmake --build ...` with control B applied | `build-02-controlB.log` | 0 |
| `./DelayControlsDialogTeardownTest theAgentsUnloadClosesTheDialogBeforeTheDevice` with control B applied | `test-02-red-assertion.log` | **1** (assertion) |
| `cmake --build ...` after `git checkout -- src/gui/EffectView.cpp` | `build-03-restored.log` | 0 |
| the same case, restored | `test-03-green-restored-case.log` | 0 |
| the whole binary, restored | `test-04-green-restored-all.log` | 0 (6 passed) |
| `cmake --build ...` with control A applied | `build-04-controlA.log` | 0 |
| the same case with control A applied | `test-05-controlA-red.log` | **139** (SIGSEGV) |
| `cmake --build ...` after `git checkout -- src/core/EffectChain.cpp` | `build-05-restored.log` | 0 |
| the whole binary, restored | `test-06-green-restored-all.log` | 0 (6 passed) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-01-feature-check.log`, `gate-03-feature-check-final.log` | 0 (all eight gates PASS) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-133` | `gate-04-submit-check-final.log` | 0 (`RESULT: PASS - submit`, no FAIL row) |

On this unmodified tree the test passes, which is the result the claim predicts (the dialog never outlives the
device). Before any test existed, a single-case probe of the `plugin.unload` path also passed on the unmodified
tree (`test-01-probe.log`, exit 0) - the "reproduce it first" step of the procedure.

## Negative control: the test is not vacuous

Two controls were run in round 2 (`new-p21-133.r2/logs`). Each patch is kept in that folder and each was reverted
with `git checkout --`; the final tree is the branch's own, with no product line changed.

**Control B - the finding's premise, asserted.** `~EffectView` was made not to delete its sub-window
(`control-B-dialog-outlives-view.patch` removes `delete m_subWindow;`, `src/gui/EffectView.cpp:152`), so the Controls
dialog is left alive over a device that goes. The test then fails on its own assertion, not on a crash:

- `cmake --build build --target DelayControlsDialogTeardownTest -j4` -> `build-02-controlB.log`, `BUILD_EXIT=0`.
- `./DelayControlsDialogTeardownTest theAgentsUnloadClosesTheDialogBeforeTheDevice` -> `test-02-red-assertion.log`,
  **`TEST_EXIT=1`**: `FAIL!  : ... '!alive' returned FALSE. (the dialog outlived its device: device)`,
  `Loc: [tests/src/plugins/DelayControlsDialogTeardownTest.cpp(180)]`.
- Restored (`git checkout -- src/gui/EffectView.cpp`, `CHECKOUT_EXIT=0`), rebuilt (`build-03-restored.log`,
  `BUILD_EXIT=0`) and rerun: the same case **`TEST_EXIT=0`** (`test-03-green-restored-case.log`), the whole binary
  **`TEST_EXIT=0`**, 6 passed (`test-04-green-restored-all.log`).

**Control A - the product mechanism, removed.** The `emit dataChanged();` at `src/core/EffectChain.cpp:345` was
deleted (`control-A-rack-not-told.patch`), so a rack is never told that a device left its chain and the view, the
dialog and the pad stay over the device.

- `cmake --build build --target DelayControlsDialogTeardownTest -j4` -> `build-04-controlA.log`, `BUILD_EXIT=0`.
- `./DelayControlsDialogTeardownTest theAgentsUnloadClosesTheDialogBeforeTheDevice` -> `test-05-controlA-red.log`,
  **`TEST_EXIT=139`**: `Received signal 11 (SIGSEGV), code SEGV_MAPERR` - the guard's own case touching the dead
  device.
- Restored (`CHECKOUT_EXIT=0`), rebuilt (`build-05-restored.log`, `BUILD_EXIT=0`), whole binary rerun:
  `test-06-green-restored-all.log`, **`TEST_EXIT=0`**, 6 passed.

So the product's protection is exactly the teardown order above, and the test fails - by assertion when the dialog
outlives its view, by crash when the rack is not told - as soon as the precondition appears.

## Test matrix

| Case | Path driven | Assertion | Result |
| --- | --- | --- | --- |
| normal path | `plugin.unload` on `ch-<n>`/`fx-<n>` with the dialog open | dialog destroyed before the device; dialog pointer null | PASS (`test-03-direct.log`) |
| sibling removal | `EffectView::deletePlugin()` (the rack's context-menu slot), queued as the rack really does it | same record; chain empty | PASS |
| reconfiguration | `EffectChain::clear()` (channel/track going, preset, project close) | same record; chain empty | PASS |
| ownership | the device's view deleted with the dialog open | dialog gone, device still on the chain | PASS |
| failure / exhaustion | a pad with a missing or null model is inert | existing `XyPadPairTest::delayXyPadWithMissingModelIsInert` | PASS (`test-06-family.log`) |
| audio thread | no audio-path code touched; `plugin.unload` and `clear()` are control-thread model edits (unchanged) | no new allocation/lock on the render path | by inspection (no product diff) |
| platform | `QTEST_MAIN` + `QT_QPA_PLATFORM=offscreen`; only `QPointer`, `sendPostedEvents` and `processEvents` (Qt 4-era API) | builds and runs where the Delay plugin builds | PASS (this box, Qt 6.12) |

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Round-2 pair, run on the committed test with one product line removed and then restored (the claim is
FALSE-POSITIVE, so there is no fix of mine to revert: the "change" is the line that prevents the finding's
precondition). Red: `control-B-dialog-outlives-view.patch` applied (`delete m_subWindow;` removed from
`~EffectView`), rebuilt (`build-02-controlB.log`, `BUILD_EXIT=0`), run -> `test-02-red-assertion.log`,
**`TEST_EXIT=1`**, the assertion at `DelayControlsDialogTeardownTest.cpp:180` ("the dialog outlived its device:
device"). Green: patch reverted (`CHECKOUT_EXIT=0`), rebuilt (`build-03-restored.log`, `BUILD_EXIT=0`), same case ->
`test-03-green-restored-case.log`, **`TEST_EXIT=0`**; the whole binary -> `test-04-green-restored-all.log`,
**`TEST_EXIT=0`**, 6 passed. The second control (the rack not told) is the same pair at **`TEST_EXIT=139`**
(`test-05-controlA-red.log`) and **`0`** (`test-06-green-restored-all.log`). On the unmodified tree the test passes,
which is the claim's own prediction; the mechanical control `qwen/negctl.py` will therefore report `no-product` for
this branch - there is nothing of mine to revert.

**? The test is deterministic: no wall-clock timing, sleeps or races.**
No `QTest::qWait`, `QTimer`, `sleep` or timestamp appears in the test. The event loop is advanced explicitly by
`runEvents()` (`QCoreApplication::sendPostedEvents()`, then `sendPostedEvents(nullptr, QEvent::DeferredDelete)`,
then `processEvents()`) - the same helper `EffectEditorTeardownTest` uses. The order under test comes from direct
signal delivery (`destroyed`, `aboutToClear`, `dataChanged`) and from the rack's deliberate `Qt::QueuedConnection`
removal, both of which are deterministic in one thread.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
No fix was made, so nothing needed changing. Every caller that can destroy the device was walked instead - the
three removal doors in the evidence list above, plus `EffectChain::loadSettings()` (preset replace, starts with
`clear()`, `src/core/EffectChain.cpp:203`) and `~EffectChain()` (channel going, `:150-153`) - and each one destroys
the view before the device. The single creator of the dialog (`EffectView`) is the single owner. The pad's other
sibling, the main window's `XyPadDialog`/`XyPadArea` (`src/gui/XyPad.cpp`), is a different class with no
`FloatModel*` of a plugin device and is untouched.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers.**
No product line changed - `git diff` over the branch touches only `tests/`, `docs/` and the scope manifests, so
loading, saving, rendering, undo and the command surface are byte-for-byte what they were. The only added artefact
that runs in the tree is one CTest executable; it writes nothing and touches no saved data. The manifests are
append-only: `tests/all-sources.txt` gained one entry in its sorted place and still reproduces (`feature_check`
row `all-sources-reproduce` PASS, exit 0), and `tests/fork-sources.txt` / `tests/upstream-modifications.txt` gained
one commented entry each.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
The evidence section above: `src/gui/EffectView.cpp:130-136` and `:150-153` (the view creates and deletes the
dialog), `src/core/EffectChain.cpp:345` + `src/gui/ModelView.cpp:93` + `src/gui/EffectRackView.cpp:232` (the agent's
removal deletes the view first), `src/gui/EffectRackView.cpp:151-153` (the rack's own removal deletes the view
first), `src/core/EffectChain.cpp:554` + `src/gui/EffectRackView.cpp:293`/`:95-103` (a cleared chain drops the views
before the devices), and the measured record - `dialog,device` on the three removal paths and `dialog` alone
when the view goes (`test-03-direct.log`). The models the pad points at are members of the device
(`plugins/Delay/DelayEffect.h:52`, `plugins/Delay/DelayControls.h:72-76`), so they cannot die before it.

## Other findings

- **The invariant rests on one line.** `EffectChain::removeEffect()`'s `emit dataChanged();`
  (`src/core/EffectChain.cpp:345`) is what makes a rack drop the view of a device removed from outside the rack;
  without it the negative control above crashes in this very dialog (exit 139). The new test now fails if that line
  or the rack's `update()` orphan deletion (`src/gui/EffectRackView.cpp:232`) is removed - worth knowing before
  anyone "optimises" that emit away.
- **The device's view itself is the weaker link, not the dialog.** `EffectView` keeps a raw `Effect*` through
  `PluginView`, and `Effect::effectChain()` is nulled on removal (`src/core/EffectChain.cpp:333`) while the rack
  holds the view until its `update()` runs. That path is protected by the same `dataChanged()` and is outside this
  finding's scope (the pad), so it was not changed here; it is the same class of risk and would be the natural
  follow-up if the patrol wants a general rule (views of externally removed models).
- Not fixed here, by scope: other plugins' control dialogs (`plugins/*/*ControlDialog.cpp`) hold their device's
  models the same way and rely on the same view-owns-dialog teardown; they would benefit from the same guard test if
  the family is ever restructured. `plugins/LOMM/LOMMControls.h:55-57` additionally keeps its own `m_view` pointer to
  a dialog the `EffectView` deletes - the inverse of this finding, not investigated here.

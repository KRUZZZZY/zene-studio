FIXED

cluster new-p15-96: the layer window is destroyed during instrument teardown

The finding is real. `LayerRackPanel::openLayer` hung the window's lifetime off the hosted instrument
with a direct `destroyed` connection whose slot was `delete window` (old line 158): removing the layer
deleted the instrument from `InstrumentLayers::removeLayer`, and the instrument's destructor then deleted
the window - and with it the plugin view the instrument had built - *inside* that destructor. The fix
retires the window from the event loop instead. The regression test fails on the old code and passes on the
new one; both runs are below, with their exit codes.

## The defect, at the lines that carry it

- `src/gui/LayerRackPanel.cpp:139` `openLayer` - the window is a plain top-level `QWidget` whose only child
  is `instrument->createView(window)` (`:155`). The old `:158` was
  `connect(instrument, &QObject::destroyed, window, [guarded] { delete guarded.data(); });`
  so the slot ran while `~Instrument` was on the stack.
- Every removal ends there: `rack.layer_remove` -> `InstrumentLayers::removeLayer`
  (`src/core/InstrumentLayers.cpp:262`) -> `delete track` (`:277`); the rack's own `clear()`
  (`:299`) and an add's rollback (`:228`) use the same delete. `~InstrumentTrack` destroys `m_instrument`,
  whose `~QObject` emits `destroyed`.
- The view really can still be using the instrument's own state when its teardown runs; two views in this
  tree do exactly that:
  - `plugins/CarlaBase/Carla.cpp:668-672` - `~CarlaInstrumentView` calls `toggleUI(false)`, which calls
    `fDescriptor->ui_show(fHandle, false)` (`:686-698`) with the Carla handle the destroyed instrument owned.
  - `plugins/Vestige/Vestige.cpp:1130-1148` - `~ManageVestigeInstrumentView` reads **and writes** the
    instrument's own members (`m_vi->knobFModel`, `m_vi->m_scrollArea`).
- The model pointer alone is not the hazard, and I measured that rather than assuming it: a `QPointer` is
  already null inside `QObject::destroyed` (Qt 6.12 probe, output `inside destroyed: qpointer-null=1` in
  `logs/qpointer-probe.log`), so `~ModelView` (`src/gui/ModelView.cpp:42-48`, `m_model` is the `QPointer`
  at `include/ModelView.h:82`) does not read a dead model. The hazard is a view that keeps the instrument's
  own handles - which the two views above do - and the defect is the *time* the view is torn down: inside
  the instrument's destructor. That is the finding's own second fix option ("defer window cleanup safely"),
  and it is the option that stays inside the GUI file the finding names.

## The fix

`src/gui/LayerRackPanel.cpp:156-169`: the connection now retires the window from the event loop.

```cpp
const QPointer<QWidget> guarded = window;
connect(instrument, &QObject::destroyed, window, [guarded] {
    if (guarded != nullptr)
    {
        guarded->hide();
        guarded->deleteLater();
    }
});
```

Nothing in the instrument's destructor runs view teardown any more; the window is hidden at once (the layer
is gone from the rack in the same click) and deleted on the next turn of the event loop, after
`~Instrument` has returned. The pattern is the tree's own: `VcaStripView` retires its strip from a model's
`destroyed` with `hide(); deleteLater();` (`src/gui/VcaStripView.cpp:95-98`, whose comment records the
SIGSEGV that a synchronous teardown caused there), and `ClipEffectsDialog` uses `close()`
(`src/gui/ClipEffectsDialog.cpp:121`). `LayerRackPanel` was the only one of those that deleted
synchronously. The sibling `run()`/`refresh()` paths, `showLayerRack` and the sockets are untouched: the
handler is on the instrument, so the row's Remove, `rack.layer_remove` from the socket and the undo of an
add all reach it through the one delete.

`hide()` rather than `close()` on purpose: the window keeps `WA_DeleteOnClose` for the user's own close, but
`close()` on the last visible window of a process can post `quit()` (`QWidgetPrivate::close_helper` ->
`maybeLastWindowClosed`), and this window is closed from a slot of another object's destructor.

## Regression test

`tests/src/gui/InstrumentSetupUiTest.cpp:559` `theLayerWindowIsRetiredAfterTheInstrumentIsGone` - the
existing file for the layer rack surface, driving the panel's own **Open** and **Remove** buttons:

- the layer is inserted from the rack's own track XML with an `<instrument>` added
  (`layerXmlWithInstrument`, `:293`, the shape `insertLayer` - the undo of a removal - reads), because this
  build has no instrument module for Add Layer...'s picker to list; a build without that module loads the
  missing-device placeholder, whose view is the same real `InstrumentView` the window holds
  (`include/DummyInstrument.h:76`). The window and its view exist either way, which is what the case is
  about;
- the probe is connected to the hosted instrument's `destroyed` **after** the panel's own handler (the seam;
  no timer, no sleep), and records whether the window and the view still exist at that moment;
- assertion 1-2: both are still alive when the instrument's destructor reaches its `destroyed` signal;
- assertion 3-4: after `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` (one turn of
  the loop, the same deterministic synchronisation hook `VcaStripView`'s fix relies on) both are gone, so
  the window does not outlive the layer;
- the existing `layerRackMixesOpensAndRemovesALayer` (`:477`) made the same immediate assumption
  (`opened.isNull()` right after the click); it now lets the deferred deletes run before that assertion
  (`:532`). The assertion keeps its force - the window must not outlive the layer - and the test is not
  weakened otherwise. That case is skipped in this build (no `tripleoscillator` module), so its amended line
  is the one thing here I could not execute; the case that can run is the new one.

## Commands and their exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-96.r1/logs`. Builds and tests are unpiped;
each log's last line carries the `EXIT=` of the command.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build, baseline | `cmake --build build --target InstrumentSetupUiTest -j4` | 0 | `build-1.log` |
| test, baseline (old code, no new test) | `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | 0 | `test-baseline.log` |
| build, RED | `cmake --build build --target InstrumentSetupUiTest -j4` | 0 | `build-red.log` |
| test, RED: **FAIL** `'windowAliveInTheTeardown' returned FALSE. (the layer window was deleted inside the instrument's destructor)` | `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | **8** | `test-red.log` |
| build, GREEN | `cmake --build build --target InstrumentSetupUiTest -j4` | 0 | `build-green.log` |
| test, GREEN (single case) `Totals: 3 passed, 0 failed, 0 skipped` | `ZENE_UI_SHOT_DIR=<logs>/shots ./InstrumentSetupUiTest theLayerWindowIsRetiredAfterTheInstrumentIsGone` | 0 | `test-green.log` |
| test, GREEN family (`Layers` family: the whole `InstrumentSetupUiTest` binary) | `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | 0 | `test-green-family.log` |
| 4b: product hunk out | `git diff -- src/gui/LayerRackPanel.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 4b: revert | `git apply -R logs/fix.patch` | 0 | - |
| 4b: rebuild without the fix | `cmake --build build --target InstrumentSetupUiTest -j4` | 0 | `build-red2.log` |
| 4b: test without the fix: **FAIL** `'windowAliveInTheTeardown' returned FALSE` | `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | **8** | `test-red2.log` |
| 4b: restore | `git apply logs/fix.patch` | 0 | - |
| 4b: rebuild with the fix | `cmake --build build --target InstrumentSetupUiTest -j4` | 0 | `build-green3.log` |
| 4b: test with the fix | `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | 0 | `test-green3.log` |
| the application | `cmake --build build --target zene -j4` | 0 | `build-zene.log` |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check.log` |

The gates table (`feature-check.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no
new item in your files), file-length PASS (no new item in your files); `RESULT: PASS`.

## GUI evidence (change under `src/gui`)

The changed entry point is the rack's **Open** button and the **Remove** button beside it, driven through
`LayerRackPanel`'s real widgets by `QTest::mouseClick` in the test above (not by calling `openLayer` or the
command). The driver command is the GREEN single-case run in the table, with `ZENE_UI_SHOT_DIR` set; the
test captures with the product's own `window.screenshot` (`window=active`) and falls back to the widget's
`grab()` when the offscreen platform has no active window (`tests/src/gui/InstrumentSetupUiTest.cpp:243`).

| Shot | sha256 | Shows |
| --- | --- | --- |
| `shots/new-p15-96-layer-rack-with-layer.png` | `bcdc88744c443b335399819d4f73f47f86e7b183444c8306cd19f8acf63118e1` | the rack after **Open**: `layer-0 (the track's own)` and `layer-1: dummy` with its Level, **Open** and **Remove** controls |
| `shots/new-p15-96-layer-window-retired.png` | `78f382b90f5c516b328746dba46d452039cce0b6472a314509e0961b6df29747` | the rack after **Remove**: `layer-1`'s row and window are gone, status `rack.layer_remove: done` |

Both pictures were opened and checked before they were named here. The layer window itself renders blank
in this build (the missing-device placeholder has no knobs of its own); the pair above is the interaction
and the state it leaves, which is what the fix changes. The window's existence is asserted by the test.

## Test matrix

| Case | Covered by |
| --- | --- |
| normal path (Open, then Remove from the row) | new case: window and view alive in the teardown, gone after the loop turn |
| the other path into the same delete (socket `rack.layer_remove`, undo of an add, rack `clear()`) | same handler - the connection is on the instrument, and `removeLayer`'s `delete track` (`InstrumentLayers.cpp:277`) is the one delete all of them use |
| failure path (window already closed/deleted when the instrument goes) | the `QPointer` guard: `deleteLater()` on a window the user already closed, no second delete; Qt removes a posted `DeferredDelete` with the object |
| exhaustion / reconfiguration | no limit or shared state added: each window keeps its own connection (the receiver is the window), so several open windows and several rack panels on one track are independent |
| audio thread | none touched: the handler runs on the GUI thread from `~QObject`; no allocation, lock, wait or log was added to any render path, and no `src/core` file changed |
| portability | `QPointer`, `QObject::destroyed`, `QWidget::hide/deleteLater`, `QCoreApplication::sendPostedEvents` - all Qt 5.15-compatible; no Qt-6-only API |

## Prevention

The pattern to watch is "a widget is deleted from another object's `destroyed` handler". After this change
no `src/gui` file does that synchronously: `VcaStripView` and `LayerRackPanel` hide and `deleteLater`,
`ClipEffectsDialog` closes. A narrow follow-up (not added here, since it would need a static rule with
exceptions) is a check that flags a `delete`/`reset()` inside a lambda connected to `QObject::destroyed`
whose receiver is not the emitter. The views that keep raw instrument handles
(`CarlaInstrumentView::fHandle`, `ManageVestigeInstrumentView::m_vi`) are the deeper cause on the plugin
side; a pre-removal notification in `InstrumentLayers` would let every view let go before the instrument
dies, and that is a design change for its own unit, listed below rather than smuggled in here.

## Other findings (not fixed here)

1. `plugins/CarlaBase/Carla.cpp:668-672` and `plugins/Vestige/Vestige.cpp:1130-1148`: these views call into
   the instrument (or write its members) from their destructors. Deferring the teardown moves their use
   after `~Instrument` returns instead of into the middle of it, which is not the same as safe - a view that
   runs its own teardown must do it while the instrument is alive. That needs the pre-removal notification
   described above; it is not reachable on this box (no Carla/VST host built here), so I did not guess at it.
2. `InstrumentView::instrumentTrackWindow()` (`src/gui/instrument/InstrumentView.cpp:79-83`) calls
   `parentWidget()->parentWidget()` without a null check on the first. Every view LMMS itself creates is
   parented, so it is not reachable today, but a `PluginView` created with no parent would crash there.

## Self-check

- **RED/GREEN reversal.** The product hunk is only `src/gui/LayerRackPanel.cpp`. Reverted with
  `git apply -R logs/fix.patch` (EXIT=0), rebuilt (`build-red2.log`, EXIT=0) and the test FAILED
  (`test-red2.log`, EXIT=8, `'windowAliveInTheTeardown' returned FALSE`). Restored with
  `git apply logs/fix.patch` (EXIT=0), rebuilt (`build-green3.log`, EXIT=0) and it PASSED
  (`test-green3.log`, EXIT=0). The same pair is also in `test-red.log` (EXIT=8) and `test-green.log`
  (EXIT=0) from the first RED/GREEN cycle.
- **Deterministic.** No wall clock, no sleep, no thread. The seam is Qt's own signal: the probe is the next
  slot on the same `QObject::destroyed` emission, so "was the window still there at that instant" is
  answered by Qt's connection order; the second half is driven by `sendPostedEvents(nullptr,
  QEvent::DeferredDelete)`, which runs exactly the deletes `deleteLater()` posted.
- **Cause and completeness.** The handler is on the hosted instrument, which every removal path deletes
  through `InstrumentLayers::removeLayer`'s `delete track` (`src/core/InstrumentLayers.cpp:277`; also
  `:228` rollback and `:299` clear). I checked every other `QObject::destroyed` user in `src/gui`
  (`ClipEffectsDialog.cpp:121`, `VcaStripView.cpp:95`, `MixerOverlays.cpp:100`, `TakeWaveform.cpp:59`):
  none of them deletes the receiver synchronously, so none needed the same change. No header changed, so no
  other target needed a rebuild beyond `lmmsobjs`, the test and `zene`, all rebuilt here.
- **No collateral damage.** No save/load, command, model or journal code is touched: a project loads and
  saves exactly as before, and the only behaviour that changed is *when* the layer window is deleted (on
  the next loop turn, hidden at once). No limit or check was added. Undo is untouched: `rack.layer_remove`
  keeps its one recorded step, and the test asserts the layer count returns to 0 the same way the old test
  did. The one existing assertion I touched still requires the window to be gone; it just lets the deferred
  delete run first.
- **ALREADY-FIXED/FALSE-POSITIVE.** Not claimed: the defect reproduced on this branch - RED run above, on
  the code as it was at `8e48d6bd35`.
- **Unverified.** (1) This build has no instrument modules, so `layerRackMixesOpensAndRemovesALayer`, whose
  assertion I had to amend, is skipped here; its amended line has not been executed (the new case, which
  does run, exercises the same deferred path). (2) The Qt measurement of `QPointer` inside `destroyed` is
  from Qt 6.12 on this box; the fix does not depend on that ordering, since nothing is torn down in the
  handler any more. (3) No local ThreadSanitizer run: there is no new concurrency - the handler is
  GUI-thread only.

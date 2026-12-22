FIXED

Cluster `new-p15-96`, finding BUG 8: "The layer window is destroyed during instrument teardown"
(`src/gui/LayerRackPanel.cpp`, historical line 158). Verdict: **REAL**, and round 2 replaces round 1's
fix, which the review sent back for three reasons (all addressed below).

## The defect, in the code

`LayerRackPanel::openLayer()` built a toplevel window for a layer's instrument and let the window go
with the layer by connecting it to the instrument's `QObject::destroyed`:

```cpp
connect(instrument, &QObject::destroyed, window, [guarded] { delete guarded.data(); });   // branch base
```

(round 1 replaced that lambda with `hide()` + `deleteLater()`, which the review sent back; see below.)

`QObject::destroyed` is emitted from `~QObject`, i.e. only after `~Instrument` and the whole
`~CarlaInstrument` / `~VestigeInstrument` chain have run. The window owns the instrument's plug-in view,
and those views use the instrument (not just a model pointer) in their own destructors:

- `plugins/CarlaBase/Carla.h:341` - `CarlaInstrumentView` keeps its own `NativePluginHandle fHandle`, a
  copy of the handle the instrument owns.
- `plugins/CarlaBase/Carla.cpp:668-672` - `~CarlaInstrumentView()` calls `toggleUI(false)`, and
  `plugins/CarlaBase/Carla.cpp:684-699` calls `fDescriptor->ui_show(fHandle, visible)`.
- `plugins/CarlaBase/Carla.cpp:258-268` - `~CarlaInstrument` already ran `deactivate`/`cleanup` on that
  handle and parked it (`fHandle = nullptr`) before `destroyed` reaches the window, so the view hands a
  dead handle back to the plug-in and asks it to hide its UI.
- `plugins/Vestige/Vestige.cpp:1130-1148` - `~ManageVestigeInstrumentView()` dereferences and writes
  `m_vi` (the `VestigeInstrument` that is already destroyed at that point).

Round 1's `hide() + deleteLater()` did not make that safe: it moved the same view destructor to the next
loop turn, still after `~Instrument` had returned, so the handle and `m_vi` were still gone. The
reverted-code RED run below shows exactly that failure.

## The fix (round 2)

`src/gui/LayerRackPanel.cpp:164`:

```cpp
const QPointer<QWidget> guarded = window;
connect(instrument, &Instrument::aboutToBeDestroyed, window, [guarded] { delete guarded.data(); });
```

`Instrument::aboutToBeDestroyed` (`include/Instrument.h:294-296`, "Emitted before Instrument's state is
torn down") is the tree's existing teardown seam, and the owner emits it **before** it deletes the
instrument: `InstrumentTrack::destroyInstrument()` (`src/tracks/InstrumentTrack.cpp:252-257`, `emit` at
`:255`, `delete m_instrument` at `:256`). So the window and its view are destroyed while the instrument
and every handle it owns are still alive - the order the finding asks for - instead of after it.

Deleting the window from that slot stays clear of the two cases Qt's own `~QObject` note warns about
(<https://doc.qt.io/qt-6/qobject.html#dtor.QObject>): the window is not `QObject`'s child (it is a
parentless toplevel), it is not handling an event when it is deleted (the removal comes from the rack
button or from the control command), and both the instrument and the window live on the GUI thread, so
the delete is not cross-thread. The sender outlives the emission by one statement
(`src/tracks/InstrumentTrack.cpp:255-256`), and the green run below exercises the delete on Qt 6.12.

Completeness (every path into that delete):

- `InstrumentTrack`'s destructor (`src/tracks/InstrumentTrack.cpp:236`) calls `destroyInstrument()`, and
  `destroyInstrument()` is the only place that deletes the instrument (7 call sites; also the instrument
  replacement paths around `:1343`, `:1378`, `:1408`, `:1415`, `:1496`, `:1517`).
- Every layer-removal path reaches it through the same `delete track`: `rack.layer_remove` ->
  `InstrumentLayers::removeLayer` -> `delete track` (`src/core/InstrumentLayers.cpp:262-277`), the
  add-rollback (`:228`) and `clear()` (`:299`).
- `~Instrument` emits the same signal as a backstop (`src/core/Instrument.cpp:77-79`, `emit` at `:79`), so a direct
  `delete` of an instrument would still retire the window rather than leave it orphaned.
- Sibling precedent for the same seam: `src/core/ModulationLayerPublisher.cpp:241-245` retires its
  per-voice target from `Instrument::aboutToBeDestroyed`.
- The window's own close path (`WA_DeleteOnClose`, `src/gui/LayerRackPanel.cpp:149`) is unchanged: closing
  it still retires it, and if a close is pending when the instrument goes, the handler deletes it first
  and Qt drops the queued `deleteLater` with the object (`~QObject` removes its posted events); the
  `QPointer` also keeps a second delete from reaching a dead window.
- No header changed, so no declaration/definition pair and no extra includer rebuild was needed beyond
  `lmmsobjs`, the test and `zene` (all rebuilt; `build-green3.log`, `build-zene.log`, EXIT=0).
- Sibling `QObject::destroyed` users in `src/gui` (`ClipEffectsDialog.cpp:121`, `VcaStripView.cpp:95`,
  `MixerOverlays.cpp:100`, `TakeWaveform.cpp:59`) were checked in round 1: none of them deletes a
  receiver synchronously and none of them tears down a plug-in view, so none of them carries this defect.

## The regression test

`tests/src/gui/InstrumentSetupUiTest.cpp:636`
`theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid()` - it drives the real widgets: the panel's
Open button opens the layer window, then both removal paths are driven (`removeButton(1)` and the
`rack.layer_remove` command the socket uses), and the case fails unless, for each path:

1. the window is gone (`window.isNull()`), and
2. the view's destructor ran (`g_probeViewTornDown`), and
3. it ran while the instrument was still alive (`g_probeViewSawLiveInstrument`), and
4. the view still had its model (`g_probeViewSawItsModel`).

The proof instrument is a real `Instrument` subclass (`InstrumentLifetimeProbe`,
`tests/src/gui/InstrumentSetupUiTest.cpp:304-314`) installed with `InstrumentTrack::setInstrumentForTest`,
so the delete under test is the product's own `delete m_instrument`, not the missing-module placeholder.
Its view (`InstrumentLifetimeProbeView`, `:272-301`, destructor at `:285`) is a `PluginView` that records the three facts in its
destructor - the same moment the Carla and VeSTige views use their instrument - and reads them without
dereferencing the instrument, so a wrong order is a failed assertion, never a crash.

Determinism: no wall clock, no sleep, no thread, no `processEvents` wait. The seam is the Qt signal
itself - a direct-connection emission from `destroyInstrument()` - so the ordering is fixed by the
product's control flow.

Test matrix:

| Path | Covered by |
| --- | --- |
| normal: Open, then remove the row | `removeButton(1)` -> `teardownFault().isEmpty()` (`:656`) |
| second path into the same delete: the socket command | `rack.layer_remove` -> same assertions (`:672`) |
| add-rollback / `clear()` | same `delete track` (`src/core/InstrumentLayers.cpp:228`, `:299`); not driven separately because it is the identical call site `removeLayer` uses |
| failure mode | reverted product code: RED runs below report the two distinct wrong orders |
| exhaustion / limits | none added: no allocation, limit or check was introduced; the "no instrument to open" refusal (`src/gui/LayerRackPanel.cpp:144-148`) is untouched |
| audio thread | no audio-thread code touched: the handler runs on the GUI thread from the button or the control command, the signal already existed, no lock/wait/allocation added |
| platforms | Qt 5 and Qt 6: `QObject::connect` with a context object + lambda, `QPointer`, an existing signal; nothing Qt-6-only |
| existing cases | the whole target passes: `ctest -R '^InstrumentSetupUiTest$'` EXIT=0 (`test-green3.log`) |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-96.r2/logs`.

Round-2 RED against round-1 code (deferred deletion) - it must fail:

| command (run in the worktree) | log | EXIT |
| --- | --- | --- |
| `cmake --build build --target InstrumentSetupUiTest -j4` then `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | `build-red.log`, `test-red.log` | 0, **8** |

FAIL line (`test-red.log:78`):
`FAIL! : InstrumentSetupUiTest::theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid() 'teardownFault().isEmpty()' returned FALSE. (the layer's instrument view was never torn down)`
- i.e. round 1's deferred window was still alive with a dead instrument behind it. That is the review's
first point, reproduced.

GREEN with this round's fix:

| command | log | EXIT |
| --- | --- | --- |
| `cmake --build build --target InstrumentSetupUiTest -j4` / `cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` | `build-green.log`, `test-green.log` | 0, 0 |
| the same pair after the last test edit, with `ZENE_UI_SHOT_DIR=<logs>/shots` | `build-green2.log`, `test-green2.log` | 0, 0 |

4b - the test catches the bug (product hunk reverted to the branch base `8e48d6bd35`):

```text
git diff 8e48d6bd35 -- src/gui/LayerRackPanel.cpp > <logs>/fix.patch      EXIT=0
git apply -R <logs>/fix.patch                                             EXIT=0
cmake --build build --target InstrumentSetupUiTest -j4                    EXIT=0   (build-red2.log)
cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure  EXIT=8   (test-red2.log)
git apply <logs>/fix.patch                                                EXIT=0
cmake --build build --target InstrumentSetupUiTest -j4                    EXIT=0   (build-green3.log)
cd build/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure  EXIT=0   (test-green3.log)
cmake --build build --target zene -j4                                     EXIT=0   (build-zene.log)
```

FAIL line of the reverted run (`test-red2.log:78`):
`FAIL! : InstrumentSetupUiTest::theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid() 'teardownFault().isEmpty()' returned FALSE. (the view was torn down after the instrument's destructor had run)`

The same revert/restore pair was then repeated to capture the paired screenshots (below), running the
single case directly so QtTest's own code is visible:

```text
git apply -R <logs>/fix.patch                    EXIT=0
cmake --build build --target InstrumentSetupUiTest -j4   EXIT=0   (build-red3.log)
cd build/tests && ZENE_UI_SHOT_DIR=<logs>/shots-red \
  ./InstrumentSetupUiTest theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid
                                                 EXIT=1   (test-red3.log, FAIL as above)
git apply <logs>/fix.patch                       EXIT=0
cmake --build build --target InstrumentSetupUiTest -j4   EXIT=0   (build-green4.log)
cd build/tests && ZENE_UI_SHOT_DIR=<logs>/shots \
  ./InstrumentSetupUiTest theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid
                                                 EXIT=0   (test-green4.log, "Totals: 3 passed, 0 failed, 0 skipped")
```

Final tree state after the cycles: `git diff --stat -- src/gui/LayerRackPanel.cpp` = 8 insertions, 13
deletions; `git status --porcelain` = the two files above.

Gates (`feature_check.py`, unpiped EXIT=0):

```text
feature-check kads-new-p15-96 (base 8e48d6bd3, 4 changed files; logs in .../logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Visual proof of the changed behaviour

One driver, two product states, and the first two frames are byte-identical (`8a24552d...`), so the
difference is exactly the teardown order and nothing else:

| file | sha256 | what it shows |
| --- | --- | --- |
| `<logs>/shots/new-p15-96-window-open.png` (green) and `<logs>/shots-red/new-p15-96-window-open.png` (reverted) | `8a24552dd3e4c56106490e32e9c6d348c83a1b5d1b134b49ed1f642750bc5250` (both) | the layer window right after `QTest::mouseClick(panel.openButton(1))`: the instrument's own view is open in it |
| `<logs>/shots-red/new-p15-96-view-teardown.png` | `bbaaad064fcf06bede8b2265143983cc61e7da01dfc68909ec64256f221f8d4d` | **reverted code**: "view torn down: instrument already destroyed? yes; model still valid? no" |
| `<logs>/shots/new-p15-96-view-teardown.png` | `d78194c73087ac0f1324ac5568abd0a8f09aed87fdab828018871ec0cb911b70` | **fixed code**: "view torn down: instrument already destroyed? no; model still valid? yes" |
| `<logs>/shots/new-p15-96-rack-after-remove.png` | `78f382b90f5c516b328746dba46d452039cce0b6472a314509e0961b6df29747` | after the row's Remove: layer-1's row and its window are gone, status `rack.layer_remove: done` |
| `<logs>/shots/new-p15-96-rack-after-socket-remove.png` | `78f382b90f5c516b328746dba46d452039cce0b6472a314509e0961b6df29747` | after `rack.layer_remove` from the socket: the same result through the second path |

The teardown frames are the view's own last paint, taken inside its destructor by the probe, so they show
the state the finding is about rather than a rack screenshot that would look the same either way.

## Other findings (not fixed here)

1. `plugins/CarlaBase/Carla.cpp:668-699` and `plugins/Vestige/Vestige.cpp:1130-1148` use their instrument
   from the view's destructor, so any code that destroys such a view after its instrument is unsafe. The
   seam that makes it safe now exists (`Instrument::aboutToBeDestroyed`), and this panel uses it; a
   narrower follow-up would have `InstrumentView` subclasses refuse to work on a dead instrument (e.g. a
   guarded handle) instead of relying on every host to order the teardown. That is a plugin-side change,
   outside this cluster, and this box builds neither Carla nor the VST host, so I did not guess at it.
2. `src/gui/instrument/InstrumentView.cpp:79-83` calls `parentWidget()->parentWidget()` without a null
   check on the first. Every view LMMS itself creates is parented, so it is not reachable today, but a
   `PluginView` created with no parent would crash there.

## Self-check

Answers to the five ASK items of `submit_check.py`, then the round-1 review points. The completion check
was run twice with the same result (`logs/submit-check.log`, `logs/submit-check2.log`, unpiped EXIT=0):

```text
PRE-SUBMIT CHECK for new-p15-96
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p15-96.md
  PASS  tests added or changed - tests/src/gui/InstrumentSetupUiTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `test-red2.log` EXIT=8, `test-red3.log` EXIT=1 (direct run), and round 1's code in
   `test-red.log` EXIT=8. Restored: `test-green3.log` EXIT=0, `test-green4.log` EXIT=0. The exact
   commands and their EXIT codes are in "Commands and EXIT codes" above; `git apply -R` and `git apply`
   both exited 0.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses)."** The seam is the product's own signal: the case asserts the three facts the probe
   view records in its destructor, and the destructor runs from the direct-connection emission in
   `InstrumentTrack::destroyInstrument()` (`src/tracks/InstrumentTrack.cpp:255-256`). No sleep, timer,
   thread, `processEvents` wait or clock is involved.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent."** The connection is on the signal the owner emits immediately before
   `delete m_instrument`; all seven `destroyInstrument()` call sites and every layer-removal path
   (`removeLayer`, add-rollback, `clear()`, instrument replacement) go through it, and `~Instrument`
   emits the same signal as a backstop. The four other `QObject::destroyed` users in `src/gui` were
   checked: none deletes a receiver synchronously or tears down a plug-in view.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** No save/load, project, journal,
   command, model or undo code is touched; no limit or check was added. The layer and its mix round-trip
   through `saveAndReload` in the neighbouring case, `rack.layer_remove` still records one undo step, and
   the panel's "no instrument to open" refusal is unchanged.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** Not applicable: the verdict is FIXED. The defect reproduces on the branch base
   `8e48d6bd35` (`src/gui/LayerRackPanel.cpp:158` there deletes the window from `QObject::destroyed`),
   which the RED runs above show.

Round-1 review points:

- **RED is a real failure of the defect, not of the harness.** Reverting only the product file
  (`src/gui/LayerRackPanel.cpp`) turns the case red twice over: against round 1's deferred deletion it
  reports "the layer's instrument view was never torn down" (`test-red.log:78`), and against the branch
  base it reports "the view was torn down after the instrument's destructor had run"
  (`test-red2.log:78`, `test-red3.log`). Restoring the hunk turns it green (`test-green3.log`,
  `test-green4.log`, both EXIT=0). Every EXIT code above was read from the log's last line in this
  session.
- **Round-1 review point 1 (`ui_show` with a cleaned-up handle) is fixed at the cause.** The window is no
  longer deleted after the instrument: it is deleted from `aboutToBeDestroyed`, which
  `destroyInstrument()` emits before `delete m_instrument` (`src/tracks/InstrumentTrack.cpp:255-256`), so
  `~CarlaInstrumentView`'s `toggleUI(false)` (`Carla.cpp:668-672`, `:684-699`) runs while
  `~CarlaInstrument` has not touched the handle yet (`Carla.cpp:258-268`), and `m_vi` is alive for
  `~ManageVestigeInstrumentView` (`Vestige.cpp:1130-1148`).
- **Round-1 review point 2 (test proves only that the placeholder survived) is fixed.** The case asserts
  the view ran, ran before the instrument's destructor, and still had its model; the instrument is a
  probe `Instrument` installed with `setInstrumentForTest`, not the missing-device placeholder, and both
  removal paths are driven.
- **Round-1 review point 3 (screenshots) is fixed.** The captures are now taken after the Open click
  (the window itself), at the teardown moment (the view's own state), and after each removal; they come
  in a red/green pair with byte-identical setup frames, and I opened both teardown images and read the
  text above before naming them here.
- **Determinism.** Qt signal ordering and probe flags only: no sleep, no timer, no thread, no
  `sendPostedEvents`, no wall clock.
- **Cause and completeness.** One connection, on the signal the owner emits immediately before the
  delete; every removal path (`removeLayer`, add-rollback, `clear()`, instrument replacement) goes through
  `destroyInstrument()`; the instrument's own destructor emits the same signal as a backstop. Sibling
  `destroyed` users in `src/gui` were checked and do not delete a receiver synchronously.
- **No collateral damage.** No save/load, project, journal, command or undo code is touched: the layer and
  mix round-trip exactly as before, `rack.layer_remove` still records one step, and no limit or check was
  added. The only behaviour that changed is *when* the window dies: before the instrument's teardown
  instead of after it.
- **Realtime, undo, commands.** Nothing new on the audio thread (GUI thread only, no lock, wait,
  allocation or log); no control command was added, so the `ControlCommandsSnapshot` canary is untouched.
- **Not ALREADY-FIXED / not FALSE-POSITIVE.** The defect reproduces on this branch: the RED runs above were
  built from `src/gui/LayerRackPanel.cpp` as it stands at the branch base `8e48d6bd35`.
- **Unverified.** (1) No ThreadSanitizer run on this box - there is no new concurrency to test; the
  handler runs on the GUI thread. (2) This build has no instrument modules, so
  `layerRackMixesOpensAndRemovesALayer` and three other cases are skipped by their own pre-existing
  guards (`test-red2.log` lists the four skips of the same 13-case target); the new case does not depend
  on them. (3) Neither Carla nor the
  VST host is built here, so the Carla/VeSTige destructors were read, not executed; the probe view models
  the same dependency (uses the instrument in its destructor).

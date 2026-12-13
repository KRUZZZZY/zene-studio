FIXED

# cluster new-p15-220: Rebinding the tempo-sync editor leaves a mutating connection to the old model

## Verdict: REAL

Pre-fix evidence (seen this session):

- `src/gui/widgets/TempoSyncBarModelEditor.cpp:78-79` (pre-fix): every `modelChanged()`
  call connected `syncModeChanged` and `sliderMoved(float) -> disableSync()` to the current
  model, with no disconnect of the previous model anywhere in the function.
- `src/gui/ModelView.cpp:53-64`: `ModelView::setModel()` does call
  `m_model->disconnect(widget())` on the old model before `modelChanged()`. That removes
  connections where the old model is the *sender* to the widget (so `syncModeChanged` was
  already dropped on rebind, and `updateDescAndIcon()` at
  `src/gui/widgets/TempoSyncBarModelEditor.cpp:170-173` additionally guards a null model).
  It does **not** remove `sliderMoved`, whose sender is the editor widget and whose receiver
  is the old model — so a still-alive old model kept receiving `disableSync()`.
- Sibling with the identical pattern: `src/gui/widgets/TempoSyncKnob.cpp:96-98` (pre-fix)
  connected the same two signals in `modelChanged()` with no disconnect.

Reproduction (RED, before any product change): the two new regression tests below failed
with the old model losing its sync (`first.syncMode()` actual `0` (None) where
`QuarterNote` (4) was expected, `tests/src/gui/KnobKeyboardTest.cpp(355)` and `(390)`).

## Fix

Smallest change at the cause, in both widgets (the finding named the bar editor; the knob
is the same code path and is kept consistent):

- `include/TempoSyncBarModelEditor.h:89` / `include/TempoSyncKnob.h:106`: add
  `QPointer<TempoSyncKnobModel> m_boundModel;` — the model `modelChanged()` last bound. A
  `QPointer` is already null if that model was destroyed, in which case Qt has removed its
  connections with it and no disconnect is needed.
- `src/gui/widgets/TempoSyncBarModelEditor.cpp:70-75` and
  `src/gui/widgets/TempoSyncKnob.cpp:92-97`: at the top of `modelChanged()`, before the
  null-model early return, disconnect both bound connections from the previous model
  (`syncModeChanged -> updateDescAndIcon` and `sliderMoved(float) -> disableSync()`, the
  latter via the same SIGNAL/SLOT spelling as the existing connect, Qt 5/MSVC-compatible),
  then clear `m_boundModel`.
- `src/gui/widgets/TempoSyncBarModelEditor.cpp:92` /
  `src/gui/widgets/TempoSyncKnob.cpp:110`: after connecting to the new model, record it in
  `m_boundModel`. Re-setting the same model therefore disconnects then reconnects exactly
  once (no duplicate `sliderMoved` deliveries).

Callers checked: `modelChanged()` is only reached through `ModelView::setModel()`
(`src/gui/ModelView.cpp:73`, default `isOldModelValid=true`) and, for the bar editor, the
constructor's explicit call (`src/gui/widgets/TempoSyncBarModelEditor.cpp:50`, where
`m_boundModel` is still null). No other caller connects `sliderMoved` to `disableSync()`
(fff search for `sliderMoved` / `disableSync`): besides these two widgets there are none.
No control command, persistence format, undo path or audio-thread code is touched; the
disconnect/connect work is GUI-thread only and runs only on model change, not per period.
Registration: entries appended in `tests/upstream-modifications.txt` (lines 6552-6556) for
both `.cpp`s, both headers, and the test file; the file still ends with a newline.

## Regression tests (existing file `tests/src/gui/KnobKeyboardTest.cpp`)

- `aReboundTempoSyncBarModelEditorDoesNotDisableSyncOnItsOldModel` (line 337): normal path
  first (bound model loses sync on a real Right-arrow key step, which emits `sliderMoved`);
  then rebind A->B, both synced to QuarterNote, key step disables B only and A keeps
  QuarterNote; then detach (`setModel(nullptr)`) and a directly invoked `sliderMoved`
  leaves the detached model synced.
- `aReboundTempoSyncKnobDoesNotDisableSyncOnItsOldModel` (line 373): the same three phases
  for the sibling `TempoSyncKnob`.

Deterministic: no clock, sleeps, timers or threads. The slider movement is a real
`QTest::keyClick(&editor, Qt::Key_Right)` into the widget (handled at
`src/gui/widgets/FloatModelEditorBase.cpp:428-439`, which emits `sliderMoved`); the
detach phase invokes the `sliderMoved(float)` signal directly via
`QMetaObject::invokeMethod(..., Qt::DirectConnection, Q_ARG(float, 42.f))` because after
detach the widget's own key/wheel handlers correctly refuse to emit it
(`FloatModelEditorBase.cpp:425`). Assertions read `syncMode()` immediately after the
synchronous (direct-connection) signal delivery.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-220.r1/logs)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target KnobKeyboardTest -j4` (test written, product untouched) | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | **8** | `test-1-red.log` — `Totals: 46 passed, 2 failed` (both new `aRebound*` slots, actual `0` vs expected `4`) |
| 3 | `cmake --build build --target zene KnobKeyboardTest -j4` (fix applied) | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 0 | `test-2-green.log` — `100% tests passed out of 1` |
| 5 | `cmake --build build --target CarlaKnobCleanupTest -j4`, then `cd build/tests && ctest -R 'Knob\|TempoSync' --output-on-failure` | 0 | `build-3-family.log`, `test-3-family.log` — 4/4 passed (KnobKeyboardTest, KnobAccessibleTargetSizingTest, KnobAccessibleNullItemTest, CarlaKnobCleanupTest) |
| 6 | 4b RED: `git diff -- include/TempoSyncBarModelEditor.h include/TempoSyncKnob.h src/gui/widgets/TempoSyncBarModelEditor.cpp src/gui/widgets/TempoSyncKnob.cpp > logs/fix.patch` (EXIT 0) `&& git apply -R logs/fix.patch` (EXIT 0), rebuild `KnobKeyboardTest` (EXIT 0, `build-4-red4b.log`), `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | **8** | `test-5-red4b.log` — `Totals: 46 passed, 2 failed` (same two slots) |
| 7 | 4b GREEN: `git apply logs/fix.patch` (EXIT 0), `cmake --build build --target zene KnobKeyboardTest -j4` (EXIT 0, `build-5-green4b.log`), `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | 0 | `test-6-green4b.log` — `100% tests passed out of 1` |
| 8 | Screenshot: `ZENE_PROOF_SCREENSHOT=<logs>/tempo-sync-bar-editor.png QT_QPA_PLATFORM=offscreen ./KnobKeyboardTest aReboundTempoSyncBarModelEditorDoesNotDisableSyncOnItsOldModel` (from `build/tests`, after the 4b GREEN rebuild) | 0 | `test-7-screenshot.log`; PNG sha256 `d74080d3b76553cbcd98c30358c732fac0f9d9e0d1759206c400bd4c52941d59` (584 bytes) |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1-feature-check.log` — 8/8 PASS |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-220` (pre-commit run, `submit-1.log`) | 1 | expected FAILs only: nothing committed yet, clean tree, this report missing, tests-not-committed |
| 11 | Same submit check re-run on the committed tree (commit `9236361772`, `submit-2.log`) | 0 | `RESULT: PASS - submit` — all items PASS; the five ASK items are answered in the Self-check below |

Screenshot honesty note: the PNG is `QWidget::grab()` of the driven
`TempoSyncBarModelEditor` itself (label "Time") taken inside the regression test right
after the rebinding key step, when `ZENE_PROOF_SCREENSHOT` is set. This widget does not
paint sync state (its sync description travels via the `syncDescriptionChanged` signal,
`src/gui/widgets/TempoSyncBarModelEditor.cpp:184`), so the picture shows the driven widget
and its label, while the changed state — the old model's `syncMode()` — is model-internal
and is what the test asserts. I opened the PNG and checked it shows that widget; it does
not by itself prove the syncMode assertion.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes, proven twice: before the fix (`test-1-red.log` EXIT 8, `Totals: 46 passed, 2 failed`,
failures at `KnobKeyboardTest.cpp(355)` and `(390)`: actual `0` vs expected `4`) and again
in the 4b cycle with only the product files reversed via `fix.patch` (`test-5-red4b.log`
EXIT 8, same totals); with the patch re-applied EXIT 0 (`test-2-green.log`,
`test-6-green4b.log`, `100% tests passed`). The reversed build still compiles because the
tests use only pre-existing API (`setModel`, `syncMode()`, `sliderMoved`, key events) — a
behavioural failure, not a build failure. Commands and exits are rows 1-7 above.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
Yes. No `QTest::qWait`, no sleep, no timer, no thread. Movement is driven by a real
Right-arrow key click on the widget (`QTest::keyClick`, emitted at
`FloatModelEditorBase.cpp:439`) and, for the detached phase, by directly invoking the
`sliderMoved(float)` signal with the fixed injected value `42.f` through
`QMetaObject::invokeMethod` with `Qt::DirectConnection`, so `disableSync()` runs
synchronously inside the test thread before the assertions read `syncMode()`.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
Cause: the reverse-direction `sliderMoved -> disableSync()` connection was never dropped
on rebind/detach, and `ModelView::setModel()`'s `m_model->disconnect(widget())`
(`src/gui/ModelView.cpp:63`) cannot drop it because there the old model is the receiver,
not the sender. Callers of `modelChanged()`: only `ModelView::setModel()`
(`ModelView.cpp:73`) and the bar editor constructor (`TempoSyncBarModelEditor.cpp:50`,
`m_boundModel` still null there). Sibling with the identical pattern, `TempoSyncKnob`
(`src/gui/widgets/TempoSyncKnob.cpp:96-98` pre-fix), is fixed the same way and covered by
its own regression slot. fff searches for `sliderMoved` and `disableSync` show no other
widget connecting `sliderMoved` to `disableSync()`. Detach is handled because the
disconnect block runs before the null-model early return in both widgets; a destroyed
previous model needs nothing (its `QPointer` is null and Qt removed its connections).
Re-setting the same model now disconnects before reconnecting, so no duplicate delivery.
No control commands were added (ControlCommandsSnapshot canary untouched).

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
No persistence, save/load, project-format, undo or command code is touched — the diff is
two GUI widgets' `modelChanged()` plus one tracking member in each header, so old projects
load and save exactly as before. No limit, refusal or new check was added anywhere; the
only behaviour change is that `sliderMoved` no longer reaches a model the editor is not
bound to, which is the reported bug. Bound-model behaviour is unchanged (the normal-path
assertions in both new tests, and all 46 pre-existing `KnobKeyboardTest` slots plus the
3-test Knob family, still pass). Realtime: nothing runs on the audio thread; the added
work is two disconnects on model change on the GUI thread.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable — verdict is FIXED (REAL). Evidence above: pre-fix
`src/gui/widgets/TempoSyncBarModelEditor.cpp:78-79` connected without disconnecting, and
the RED runs show the old model losing sync (`0` vs expected `4`).

## Other findings

None. (The detached `TempoSyncKnob::updateDescAndIcon()` null dereference reachable via a
stale `syncModeChanged` was already prevented by `ModelView::setModel()`'s disconnect and
is covered by the existing `aTempoSyncKnobStopsAfterWarningAboutADetachedModel` test; this
fix additionally drops that connection explicitly on rebind/detach.)

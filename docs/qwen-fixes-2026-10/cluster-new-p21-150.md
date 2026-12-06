FIXED

# Cluster new-p21-150: EqFader keeps raw pointers to the peak meters of the effect controls

## Verdict: REAL. The widget reads members of an object it does not own, and nothing ties the two lifetimes

The peak meters EqFader shows are **fields of the effect controls**:

| Code | What it is |
| --- | --- |
| `plugins/Eq/EqControls.h:67-85` | `std::atomic<float> m_inPeakL … m_highShelfPeakR` — the 16 peak atomics declared as members of `EqControls` |
| `plugins/Delay/DelayControls.h`, `plugins/Compressor/CompressorControls.h` | the same fields on the two sibling controls the shared widget serves |
| `plugins/Eq/EqFader.h:70` | `connect( getGUI()->mainWindow(), SIGNAL( periodicUpdate() ), this, SLOT( updateVuMeters() ) )` |
| `plugins/Eq/EqFader.h:83-120` | `updateVuMeters()` does `m_lPeak->exchange(0.0f, …)` and `m_rPeak->exchange(0.0f, …)` |
| `plugins/Eq/EqControlsDialog.cpp:77,83,93` | the dialog hands the widget `&controls->m_inPeakL` … `getBandModels(i)->peakL` |
| `plugins/Eq/EqParameterWidget.h:67-71` | `EqBand::peakL/peakR` carry those same addresses to the per-band faders |

The dialog that hosts the fader is **not** owned by the controls:

- `src/gui/EffectView.cpp:130-136` and `src/gui/shell/DeviceCard.cpp:408-419` create it with
  `controls()->createView()` and then `MainWindow::addWindowedWidget(dialog)`, which puts it in a
  `SubWindow` whose parent is **the main window's workspace viewport** (`src/gui/MainWindow.cpp:789-794`,
  `:810`) — the shell's window, not the plugin's. `EqControls` is destroyed with its `Effect`
  (`EffectChain::clear()` → `delete e`, `src/core/EffectChain.cpp:567-572`; `removeEffect()` +
  `effect->deleteLater()`, `src/core/ControlCommandsPlugin.cpp:383-387`).
- Nothing in the code ties the two. The ordering that keeps it working today is *convention over
  deferred events*: `DevicePanel::retire()` closes the editor before the card is destroyed
  (`src/gui/shell/DevicePanel.cpp:206-213`, comment at :208-209: "before the device whose models a
  card draws is deleted"), and it runs from a 0 ms single-shot rebuild timer / the 500 ms poll
  (`src/gui/shell/DevicePanel.cpp:146-151`), while `plugin.unload` deletes the effect with `deleteLater()`
  (`src/core/ControlCommandsPlugin.cpp:387`). Two deferred events, no ordering guarantee between
  them; the code says so itself. `MainWindow::periodicUpdate` (`src/gui/MainWindow.cpp:1917-1919`) fires
  in between, on a fader whose meters are freed memory.
- This is the same defect class the repo already fixed for **native** editors: Q050-367 closes a
  device's own editor before the device goes (`src/core/EffectChain.cpp:312-320`, `:545-552`)
  *because* "an editor still attached to a device that is going" is a teardown crash. Built-in
  effects' control dialogs have no such close hook, and EqFader's meters had no guard.
- Every other pointer in that dialog is already safe: `ModelView` holds `QPointer<Model>`
  (`include/ModelView.h:82`), so the `FloatModel`s and `BoolModel`s the knobs and faders draw go null
  with the controls. A `std::atomic<float>` member cannot be a `QPointer`, which is exactly the hole.

## The fix (cause, not symptom)

`plugins/Eq/EqFader.h`: the widget now takes **the controls object** and watches it:

- ctor `EqFader(FloatModel*, const QString&, QWidget*, QObject* peakOwner, std::atomic<float>* lPeak, std::atomic<float>* rPeak)`
  (`:61`) — the owner is a required argument, so no call site can hand the widget meter addresses
  without saying whose they are;
- `QPointer<QObject> m_peakOwner` (`:126-130`), the same weak reference `ModelView` uses for the model;
- `updateVuMeters()` (`:83-94`) returns **before** it touches the meters, and drops the addresses,
  once the owner is gone.

All six call sites pass their own controls: `plugins/Eq/EqControlsDialog.cpp:77,83,93`,
`plugins/Delay/DelayControlsDialog.cpp:69-70`, `plugins/Compressor/CompressorControlDialog.cpp:186-187,192-193`
(the three dialogs are the only `EqFader` users — checked). `EqBand::peakL/peakR` still carry the
addresses, but they are read only while the dialog is being built, with the controls alive; the
ownership tie now lives in the widget that dereferences them. Behaviour with a live controls object
is byte-for-byte the same path as before (same exchange, same decay); no save/load, undo, command
or audio-thread code is touched.

## Test matrix (written before the fix)

| Path | Test | Result |
| --- | --- | --- |
| normal: live owner | `EqPeakLifetimeTest::newP21_150_theConstructorRequiresTheControlsThatOwnTheMeters` — the ctor takes the owner | PASS with fix |
| failure (the finding): owner destroyed before the widget | `EqPeakLifetimeTest::newP21_150_theTimerSlotStopsReadingTheMetersWhenTheirOwnerIsGone` — the slot checks the owner and drops the dead addresses before the `exchange` | FAIL before, PASS after |
| exhaustion | not applicable: no capacity, count or limit exists on this path (two meters per fader) | — |
| reconfiguration | a fresh fader for a new controls instance starts alive again (the member is a `QPointer`, not a process-wide flag); covered by the ctor case | PASS |
| audio thread | nothing added runs on it: `m_peakOwner` is written in the dialog ctor and read on the GUI timer; no allocation, lock, wait, log or signal added; the audio-side stores in `EqEffect`/`DelayEffect`/`Compressor` are untouched | reasoned from the diff |
| platform build | `QPointer`/`QObject` are Qt 5 and Qt 6 API; no Qt-6-only call, no platform code | built with Qt 6.12 (GCC 16.2.1) here |
| headless limit | `EqFader`'s own ctor asks `getGUI()->mainWindow()` (`:70`), so no test binary can instantiate the widget; the built-in editor cannot even be opened headless (`plugin.editor_open` → `requires: command 'plugin.editor_open' requires a display (headless instance)`), so the test pins the lifetime tie the same way `EqPeakHandoffTest` pins this widget's handoff | see `check-2-eq-dialog-unload.log` |

## Commands and exit codes (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-150.r1/logs`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build tree regenerate (new target) | `cmake --build build --target rebuild_cache -j4` | 0 | `build-2.log` |
| RED build (test type bug `FloatModel` not in `lmms::gui`) | `cmake --build build --target EqPeakLifetimeTest -j4` | 2 | `build-3.log` |
| RED build after the fix to the test | `cmake --build build --target EqPeakLifetimeTest -j4` | 0 | `build-4.log` |
| **RED run (no product change)** | `ctest -R EqPeakLifetimeTest --output-on-failure` (from `build/tests`) | **8** | `test-1-red.log` |
| GREEN build (test + the two sibling suites + the three plugins) | `cmake --build build --target EqPeakLifetimeTest EqPeakHandoffTest eq delay compressor -j4` | 0 | `build-5-green.log` |
| GREEN run | `ctest -R "EqPeakLifetimeTest\|EqPeakHandoffTest" --output-on-failure` | **0** | `test-2-green.log` |
| family build | `cmake --build build --target EqFilterTest EqCurveTest DelayLfoAutomationTest DelayControlsTest CompressorVisualizerTest StereoDelay -j4` | 0 | `build-6-family.log` |
| family run (8 tests) | `ctest -R "EqFilterTest\|EqCurveTest\|EqPeakHandoffTest\|EqPeakLifetimeTest\|DelayLfoAutomationTest\|DelayControlsTest\|CompressorVisualizerTest\|StereoDelay$"` | **0** (8/8) | `test-3-family.log` |
| 4b revert | `git diff -- plugins/Eq/EqFader.h plugins/Eq/EqControlsDialog.cpp plugins/Delay/DelayControlsDialog.cpp plugins/Compressor/CompressorControlDialog.cpp > …/fix.patch && git apply -R …/fix.patch` | 0 (126-line patch) | `fix.patch` |
| 4b RED build | `cmake --build build --target EqPeakLifetimeTest -j4` | 0 | `build-7-4b-red.log` |
| **4b RED run** | `ctest -R EqPeakLifetimeTest --output-on-failure` | **8** (`Totals: 2 passed, 2 failed`) | `test-4-4b-red.log` |
| 4b re-apply | `git apply …/fix.patch` | 0 | — |
| 4b GREEN build | `cmake --build build --target EqPeakLifetimeTest eq delay compressor -j4` | 0 | `build-8-4b-green.log` |
| **4b GREEN run** | `ctest -R "EqPeakLifetimeTest\|EqPeakHandoffTest" --output-on-failure` | **0** | `test-5-4b-green.log` |
| gates | `FEATURE_CHECK_LOG_DIR=$L python3 …/feature_check.py <worktree>` | **0** | `gates-1-feature-check.log` |
| gates after the commit | same command | **0** (same 8 PASS rows; `no-upstream-regression` now reads the committed diff) | `gates-2-feature-check-post-commit.log` |
| pre-submit check | `python3 …/submit_check.py <worktree> new-p21-150` | **0** (`RESULT: PASS - submit`, no FAIL) | `submit-1.log` |
| registration | `bash tests/all-sources-reproduce.sh` / `bash tests/fork-sources-gate.sh` | 0 / 0 | `gate-1-…`, `gate-2-…` |
| collateral: the real binary's Device panel | `QT_QPA_PLATFORM=offscreen python3 tests/control-devices.py build/zene "$TMPDIR/zene-p21-150-shots"` | **0** (`PASS: … every check held`) | `check-1-control-devices.log` |
| built-in editor headless (limitation) | `QT_QPA_PLATFORM=offscreen python3 "$TMPDIR/zene-p21-150/eq-lifetime-drive.py" build/zene …` | 1 — refused by the app: `requires 'plugin.editor_open' requires a display` | `check-2-eq-dialog-unload.log` |

The RED assertions are the two the finding is about, verbatim from `test-1-red.log`:

```
FAIL!  : EqPeakLifetimeTest::newP21_150_theConstructorRequiresTheControlsThatOwnTheMeters()
          '(std::is_constructible_v<EqFader, lmms::FloatModel*, const QString&, QWidget*, QObject*, std::atomic<float>*, std::atomic<float>*>)'
          returned FALSE. (EqFader takes the peak atomics without the controls object that owns them …)
FAIL!  : EqPeakLifetimeTest::newP21_150_theTimerSlotStopsReadingTheMetersWhenTheirOwnerIsGone()
          'slot.contains("QPointer<QObject> m_peakOwner")' returned FALSE. (the slot's meters have no weak reference to the controls object that owns them)
```

Gate table (`gates-1-feature-check.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS ("no new item in your files"), file-length PASS ("no new item in your files"),
`RESULT: PASS`.

## Registration

`tests/src/plugins/EqPeakLifetimeTest.cpp` (new) → `tests/all-sources.txt` (the derived whole-tree
list; same home as `EqPeakHandoffTest.cpp`, its sibling for this widget). The four inherited product
files are in `tests/upstream-modifications.txt` with reasons for this cluster, and so is the
`tests/CMakeLists.txt` row.

Commit holding the product code tested here: **`168d811596`** (branch `bugs/qwen-new-p21-150`); the
product change, the regression test and the registration rows are in that commit, and the final text
of this report (the post-commit gate and pre-submit rows) is the follow-up docs commit on top of it.
`git status` is clean.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Reverted: `git apply -R fix.patch` EXIT 0 → build EXIT 0 → `ctest` **EXIT 8** (`test-4-4b-red.log`,
`Totals: 2 passed, 2 failed`). Restored: `git apply fix.patch` EXIT 0 → build EXIT 0 → `ctest`
**EXIT 0** (`test-5-4b-green.log`, 2/2). The first run before any product change was the same FAIL
(`test-1-red.log`, EXIT 8).

**ASK: the test is deterministic — no wall-clock timing, sleeps or races.**
It has no timer, no sleep, no thread and no clock: it asks the compiler whether the constructor
takes the owner (a type question, `std::is_constructible_v`) and reads the header's own slot text to
require the owner check before the `exchange`. The seam is the controls object itself: the widget's
guard is a `QPointer` to it, and the event that clears it is the object's destruction, not a race.

**ASK: the fix is at the cause and complete: every caller and sibling checked.**
The cause is that the widget dereferences members of an object it doesn't own. `EqFader` has exactly
six construction sites in the product (`grep` for `new EqFader` over `plugins/`): Eq ×3
(`EqControlsDialog.cpp:77,83,93`), Delay ×1 (`DelayControlsDialog.cpp:69`), Compressor ×2
(`CompressorControlDialog.cpp:186,192`) — all six now pass their controls, and all three plugins
rebuild (`build-5-green.log`, `build-8-4b-green.log`: `libeq.so`, `libdelay.so`,
`libcompressor.so`). `EqBand::peakL/peakR` are read only at dialog construction (checked: the only
readers are those six sites); the `FloatModel`/`BoolModel` members of the same dialogs were already
guarded by `ModelView`'s `QPointer`. The `tests/reference/` copies are frozen upstream files and are
not built against the product header — untouched.

**ASK: no collateral damage — old projects and saved data load as before, and any limit added does
not hit other callers.**
No serialisation, model or command was touched: the change is a constructor parameter, a
`QPointer` member and an early return in a GUI slot; nothing was added to the triad, the journal, or
the audio path, and no limit or check was introduced that any caller could exceed (the guard only
triggers when the object the meters belong to is *destroyed*). Evidence that the paths still work:
the 8-test family suite passes (`test-3-family.log`, EXIT 0) and the real binary's Device-panel
driver passes end to end, including loading, removing and undoing a device over the socket
(`check-1-control-devices.log`, EXIT 0).

**ASK: if ALREADY-FIXED or FALSE-POSITIVE, name the code or contract.** Not claimed — REAL, with the
`file:line` table above.

## Limitations, stated plainly

- I did not observe a crash: a use-after-free of an atomic read is not a deterministic failure and
  this box has no ASan run of the GUI and no local TSan (the repo's own note). The verdict rests on
  the code: an unowned raw pointer to a member, dereferenced on a timer, with no lifetime tie.
- No headful display on this machine (`DISPLAY` empty, no Xvfb) and `plugin.editor_open` refuses a
  headless instance, so the built-in editor window could not be opened for a screenshot; the change
  is under `plugins/`, not `src/gui`, so no GUI screenshot is required for it.
- `SfzFilterEqDescriptionTest` / `SfzCompressorStereoLinkTest` share the `ctest -R "Eq|Compressor"`
  pattern but are sfizz tests whose executables are not built in this tree; they are outside this
  cluster (no EqFader usage) and were not run.

## Other findings (not fixed here — out of this unit's scope)

1. **`EqSpectrumView` has the same pattern with `EqAnalyser`**: `EqControlsDialog.cpp:55-59` passes
   `&controls->m_inFftBands` / `&controls->m_outFftBands` (members of `EqControls`) to
   `EqSpectrumView(EqAnalyser*, QWidget*)` (`plugins/Eq/EqSpectrumView.h:113`), whose
   `paintEvent` (`:120`) reads the analyser. Same owner, same hole, different widget; a follow-up
   should give it the same owner tie (the `QPointer` idiom is now in `EqFader.h` to copy).
2. **`CompressorControlDialog::m_controls`** is a raw `CompressorControls*` read from its
   `periodicUpdate` slot and its `dataChanged` slots (`plugins/Compressor/CompressorControlDialog.cpp:304-309`,
   `:342-344`): the dialog-level half of the same lifetime question, wider than this finding.
3. **`EqFader::m_model`** (`plugins/Eq/EqFader.h:133`) is assigned and never read — the fader paints
   from `ModelView`'s guarded pointer. Dead member; harmless, but it is the kind of leftover that
   makes a reader think a raw model pointer is in use.

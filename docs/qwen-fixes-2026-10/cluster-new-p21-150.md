FIXED

# Cluster new-p21-150: EqFader keeps raw pointers to the peak meters of the effect controls

Round 2. The reviewer's finding is accepted in full: round 1's regression checked a
constructor signature and header strings and never drove the widget. It is replaced by a
behavioural test that builds a **live EqFader**, ticks it (the same private slot
`MainWindow::periodicUpdate` is connected to), **destroys the object that owns the meters
while the fader stays alive**, and ticks it again. The product guard was reshaped so that
this is possible and so that reversing the product change leaves a test that still compiles
and fails *behaviourally* (evidence in "4b" below).

## Verdict: REAL. The widget reads members of an object it does not own, and nothing tied the two lifetimes

| Code | What it is |
| --- | --- |
| `plugins/Eq/EqControls.h:70-85` | the 16 peak meters, declared as `std::atomic<float>` **fields of `EqControls`** |
| `plugins/Delay/DelayControls.h`, `plugins/Compressor/CompressorControls.h` | the same fields on the two sibling controls the shared widget serves |
| `plugins/Eq/EqFader.h:57-58, 106-107` (before, at `8e48d6bd35`) | the widget stores `m_lPeak`/`m_rPeak` = those addresses |
| `plugins/Eq/EqFader.h:59, 72-100` (before) | the connect to `periodicUpdate`, and `updateVuMeters()` doing `m_lPeak->exchange(0.0f, …)` on the timer |
| `plugins/Eq/EqControlsDialog.cpp:77,83,93` | the Eq dialog hands it `&controls->m_inPeakL` … `getBandModels(i)->peakL` |
| `plugins/Eq/EqParameterWidget.h:67-71` | `EqBand::peakL/peakR` carry the same addresses to the per-band faders |

The dialog is **not** owned by the controls: `src/gui/EffectView.cpp:130-136` and
`src/gui/shell/DeviceCard.cpp:408-419` create it with `controls()->createView()` and then
`MainWindow::addWindowedWidget(dialog)`, which parents the `SubWindow` to the **main window's
workspace viewport** (`src/gui/MainWindow.cpp:789-794`, `:810`). `EqControls` dies with its
`Effect` (`EffectChain::clear()` → `delete e`, `src/core/EffectChain.cpp:567-572`;
`removeEffect()` + `effect->deleteLater()`, `src/core/ControlCommandsPlugin.cpp:383-387`).
The ordering that saves it today is convention over deferred events — `DevicePanel::retire()`
closes the editor before the card dies (`src/gui/shell/DevicePanel.cpp:206-213`, comment at
:208: "before the device whose models a card draws is deleted"), driven by a 0 ms rebuild
timer and a 500 ms poll (`:146-151`) — with no guarantee against `deleteLater()`. Q050-367
already fixed the same class for *native* editors (`EffectChain.cpp:312-320`, `:545-552`);
built-in control dialogs have no such hook, and the fader's meters had no guard.
Every other pointer in that dialog is already safe: `ModelView` holds `QPointer<Model>`
(`include/ModelView.h:82`). A `std::atomic<float>` member cannot be a `QPointer` — that hole
is this finding.

## The fix (cause, not symptom)

`plugins/Eq/EqFader.h`, two small changes, two commits:

1. **`4483fd81e8` — the seam.** The timer connect now tolerates a build without the GUI
   application (`:72-78`), exactly as `SimpleTextFloat` does at
   `src/gui/widgets/SimpleTextFloat.cpp:39-43`. Without it no test can construct the widget
   at all (the old line `getGUI()->mainWindow()` is a null dereference headlessly, and the
   whole-patch reversal run below confirms it: `SEGV_MAPERR` at `0x10` inside the
   constructor). The inherited **five-argument constructor is kept**, so no Eq/Delay/
   Compressor call site changes.
2. **the lifetime guard** (`:63-65`, `:91-100`, `:135-140`). The widget takes a
   `QPointer<QObject> m_peakOwner` **from the model's parent** — every controls class parents
   the models it builds an EqFader from to itself (`Model::Model(Model* parent) : QObject(parent)`,
   `src/core/Model.cpp:30-31`, and `EqControls.cpp:38-40`, `DelayControls.cpp:36-40`,
   `CompressorControls.cpp:37-50`), which makes `model->parent()` the object whose fields the
   meters are. The slot checks it **before** touching the meters and drops their addresses
   (`:98-102`). Behaviour with a live owner is unchanged (same exchange, same decay); no
   save/load, undo, command or audio-path code is touched. An explicitly-passed owner (round
   1's constructor argument) was rejected because it makes a both-tree behavioural test
   impossible: reversing it removes the argument the test constructs the widget with, so the
   RED could only be a build failure.

## The regression test: a live fader, a destroyed owner, a second tick

`tests/src/plugins/EqPeakLifetimeTest.cpp` — the owner is a `Model` holding the two atomics
**and the fader's model** as members, which is the production shape (`EqControls` is a
`Model` too, and parents its models to itself), so the fader derives its owner exactly as it
does in the plugin. The tick is `QMetaObject::invokeMethod(&fader, "updateVuMeters")` — the
real private slot, the one the timer is connected to, not a helper or a copy.

| Case | Asserts |
| --- | --- |
| `aTickShowsAndClearsTheMetersOfALiveOwner` | 0.5 / 0.25 in the meters → `getPeak_L/R()` are 0.5 / 0.25 and the meters are cleared in the same step; a quiet tick decays the line to `0.5/1.07`, `0.25/1.07` |
| `aTickAfterTheOwnerIsDestroyedReadsNothing` (**the finding**) | after `owner.reset()` with the fader alive, three further ticks leave `getPeak_L/R()` exactly where they were: nothing read, nothing published |
| `aSecondOwnersFaderStillShowsItsMeters` | a second device's fader still shows its own meters (reconfiguration, no latched state) |

Deterministic: no timer, sleep, thread or clock. The seam is the widget's own slot; the
assertions read `Fader::getPeak_L/R()`, which `Fader::setPeak` writes as a straight copy
(`src/gui/widgets/Fader.cpp:495-527`) — the hold/decay timer that *is* wall-clock only
touches the separate persistent line, which no assertion reads.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-150.r2/logs`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| take the round-1 product hunks back out (new design) | `git apply -R …/new-p21-150.r1/logs/fix.patch` | 0 | `revert-r1-product.log` |
| build (first try: the test owner was a `QObject`, `FloatModel` wants a `Model*`) | `cmake --build build --target EqPeakLifetimeTest EqPeakHandoffTest eq delay compressor -j4` | 2 | `build-1-green.log` |
| build after fixing the test's owner type | `cmake --build build --target EqPeakLifetimeTest -j4` | 0 | `build-2-green.log` |
| GREEN run (fader + the existing handoff test) | `ctest -R "EqPeakLifetimeTest\|EqPeakHandoffTest" --output-on-failure` (from `build/tests`) | **0** (2/2) | `test-1-green.log` |
| **4b: patch to reverse** | `git diff -- plugins/Eq/EqFader.h > …/fix.patch` | 0 (64 lines) | `fix.patch` |
| **4b: revert** | `git apply -R …/fix.patch` | 0 | — |
| **4b: RED build** | `cmake --build build --target EqPeakLifetimeTest -j4` | 0 | `build-4-4b-red.log` |
| **4b: RED run** | `ctest -R EqPeakLifetimeTest --output-on-failure` | **8** | `test-3-4b-red.log` |
| 4b: re-apply | `git apply …/fix.patch` | 0 | — |
| 4b: GREEN build | `cmake --build build --target EqPeakLifetimeTest EqPeakHandoffTest eq delay compressor -j4` | 0 | `build-5-4b-green.log` |
| **4b: GREEN run** | `ctest -R "EqPeakLifetimeTest\|EqPeakHandoffTest" --output-on-failure` | **0** (2/2) | `test-4-4b-green.log` |
| family build | `cmake --build build --target EqFilterTest EqCurveTest DelayLfoAutomationTest DelayControlsTest CompressorVisualizerTest StereoDelay -j4` | 0 | `build-6-family.log` |
| family run (8 tests) | `ctest -R "EqFilterTest\|EqCurveTest\|EqPeakHandoffTest\|EqPeakLifetimeTest\|DelayLfoAutomationTest\|DelayControlsTest\|CompressorVisualizerTest\|StereoDelay$"` | **0** (8/8) | `test-5-family.log` |
| (also run) reverse the whole product change, seam included | `git diff 8e48d6bd35 -- plugins/ > fix.patch && git apply -R fix.patch`, rebuild, run | build 0; ctest `***Exception: SegFault`, `0% tests passed` | `test-2-4b-red.log` |
| gates (before the commit) | `FEATURE_CHECK_LOG_DIR=$L python3 …/feature_check.py <worktree>` | **0**, `RESULT: PASS` | `gates-1-feature-check.log` |
| gates (after the commit) | same command | **0** (same 8 PASS rows) | `gates-2-post-commit.log` |
| pre-submit check | `python3 …/submit_check.py <worktree> new-p21-150` | **0**, `RESULT: PASS - submit`, no FAIL | `submit-1.log` |

The 4b RED is the behavioural failure the reviewer asked for — the live-owner case passes,
the post-destruction tick does not (`test-3-4b-red.log`):

```
PASS   : EqPeakLifetimeTest::aTickShowsAndClearsTheMetersOfALiveOwner()
FAIL!  : EqPeakLifetimeTest::aTickAfterTheOwnerIsDestroyedReadsNothing() Compared floats are not the same (fuzzy compare)
   Actual   (fader->getPeak_L()): 0.4672897 (0x1.de813p-2)
   Expected (shownLeft)         : 0.5 (0x1p-1)
   Loc: [../../tests/src/plugins/EqPeakLifetimeTest.cpp(141)]
Totals: 4 passed, 1 failed, 0 skipped, 0 blacklisted, 539ms
```

0.4672897 is `0.5 / 1.07`: the unguarded slot exchanged the *freed* meters (they still read
zero), took that as a quiet tick and decayed the peak line. Reversing the whole product
change instead (`test-2-4b-red.log`) crashes earlier, in the constructor, on the missing
GUI seam: `Received signal 11 (SIGSEGV), code SEGV_MAPERR, … accessing address 0x10` at
`faderFor()` — which is why the seam is its own commit and the 4b patch reverses only the
guard.

Gate table (`gates-1-feature-check.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS ("no new item in your files"), file-length PASS ("no new item in your files"),
`RESULT: PASS`, exit 0.

## Registration

`tests/src/plugins/EqPeakLifetimeTest.cpp` (new) → `tests/all-sources.txt` (the derived
whole-tree list, beside `EqPeakHandoffTest.cpp`). `plugins/Eq/EqFader.h` and
`tests/CMakeLists.txt` carry rows with reasons in `tests/upstream-modifications.txt`. The
three dialog files round 1 touched are back to their inherited text, so their round-1 ledger
rows are gone.

Commits on `bugs/qwen-new-p21-150` that hold the tested product code: `4483fd81e8` (the
seam, five-argument constructor kept) and `e8fb0da8d6` (the guard + the behavioural test);
the final text of this report is the docs commit on top of them. `git status` clean.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit
codes).** Reverted (`git apply -R fix.patch` EXIT 0), rebuilt (EXIT 0), `ctest` **EXIT 8**
with the live-owner case PASS and the post-destruction case FAIL on
`0.4672897 != 0.5` (`test-3-4b-red.log`). Restored (`git apply fix.patch` EXIT 0), rebuilt
(EXIT 0), `ctest` **EXIT 0**, 2/2 (`test-4-4b-green.log`).

**ASK: the test is deterministic — no wall-clock timing, sleeps or races.** The tick is
invoked directly on the widget (`QMetaObject::invokeMethod(…, "updateVuMeters",
Qt::DirectConnection)` — the seam is the slot the main window's timer drives); the owner is
destroyed synchronously (`unique_ptr::reset()`); the assertions read the fader's own peak
fields, which the slot writes as straight copies, so `Fader`'s 1.5 s peak-hold timer (which
reads a clock) never enters an assertion.

**ASK: the fix is at the cause and complete — every caller and sibling checked.** The cause is
a raw pointer to a field of another object. The guard is now taken from the widget's own
model (`model->parent()`), so it holds for **all six** `EqFader` construction sites without
any of them changing: Eq ×3 (`EqControlsDialog.cpp:77,83,93`), Delay ×1
(`DelayControlsDialog.cpp:69`), Compressor ×2 (`CompressorControlDialog.cpp:186,192`) — each
passes a model that its controls object parents to itself (`EqControls.cpp:38-40`,
`DelayControls.cpp:36-40`, `CompressorControls.cpp:37-50`), verified. `EqBand::peakL/peakR`
are read only while the dialog is built (the only readers are those six sites). The three
plugins rebuild (`build-5-4b-green.log`: `libeq.so`, `libdelay.so`, `libcompressor.so`) and
`EqPeakHandoffTest` (the accepted regression that pins this widget's read-and-clear text)
passes untouched.

**ASK: no collateral damage — old projects and saved data load as before; no added limit hits
other callers.** No serialisation, model, command or audio-path code changed: the diff is one
header (a `QPointer` member, an `if` around a `connect`, an early return in a GUI slot). There
is no new limit to violate: the guard fires only when the object that owns the meters has been
destroyed. A model with no parent (never produced by the three controls classes) means "no
owner, no meter reads" — no current caller is affected, and the alternative (reading anyway)
is the bug. The 8-test Eq/Delay/Compressor family passes (`test-5-family.log`, EXIT 0).

**ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, name the code or contract that shows
it.** Not claimed — REAL, with the `file:line` table above.

## Limitations, stated plainly

- The 4b RED is a deterministic behavioural failure, but the *mechanism* of the old failure
  (freed-memory contents) is not under test control: it failed here because the freed meters
  still read zero, so the old slot decayed the line. Any other value would have raised it
  instead — the assertion `getPeak_L() == shownLeft` fails for either. The unguarded run does
  write through the dangling pointer (that is the defect); it happened not to crash.
- No headful display on this machine (`DISPLAY` empty, no Xvfb) and `plugin.editor_open`
  refuses a headless instance, so the built-in editor could not be opened for a screenshot.
  The change is under `plugins/`, not `src/gui`, so no GUI screenshot is required.
- Local TSan does not run on this box. The guard is a `QPointer` read on the GUI thread only
  (written in the constructor, read in the timer slot); the audio-thread side is unchanged.
- `SfzFilterEqDescriptionTest` / `SfzCompressorStereoLinkTest` match the family pattern but
  are sfizz tests, not built in this tree and outside this cluster.

## Other findings (not fixed here — out of this unit's scope)

1. **`EqSpectrumView` has the same pattern with `EqAnalyser`**: `EqControlsDialog.cpp:55-59`
   passes `&controls->m_inFftBands` / `&controls->m_outFftBands` (fields of `EqControls`) to
   `EqSpectrumView(EqAnalyser*, QWidget*)` (`plugins/Eq/EqSpectrumView.h:113`), whose
   `paintEvent` (`:120`) reads the analyser. Same owner, same hole, different widget.
2. **`CompressorControlDialog::m_controls`** is a raw `CompressorControls*` read from its
   `periodicUpdate` slot (`plugins/Compressor/CompressorControlDialog.cpp:304-309`,
   `:342-344`) — the dialog-level half of the same lifetime question.
3. **`EqFader::m_model`** (`plugins/Eq/EqFader.h:142`) is assigned and never read; the fader
   paints from `ModelView`'s guarded pointer. Dead member, harmless, misleading.

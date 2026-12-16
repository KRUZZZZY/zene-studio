FALSE-POSITIVE

# Cluster new-p21-149 — EqAnalyser active flag is cleared after the first analysis and (in this slice) never re-armed

## Verdict

FALSE-POSITIVE. The finding is accurate about one half of the mechanism and wrong about the other. `EqAnalyser::analyze()` does clear `m_active` after a completed FFT (`plugins/Eq/EqSpectrumView.cpp:148`), and afterwards `analyze()` returns immediately at `plugins/Eq/EqSpectrumView.cpp:87` until something re-arms it. But something does re-arm it, on every GUI refresh tick, in the very file the finding names: `EqSpectrumView::periodicalUpdate()` calls `m_analyser->setActive( isVisible() )` (`plugins/Eq/EqSpectrumView.cpp:383-388`). That slot is connected to `MainWindow::periodicUpdate()` (`plugins/Eq/EqSpectrumView.cpp:275`), which the main window's 60 fps timer emits (`src/gui/MainWindow.cpp:212`, `:1917-1920`). While the EQ view stays open the analyser is therefore re-armed at ~60 Hz and the spectrum keeps updating; while it is hidden the flag stays false and no FFT runs, which is the intended "only analyse if the view is visible" contract (`plugins/Eq/EqSpectrumView.cpp:86`). The finding's own hedge "(in this slice) never re-armed" is the tell: the slice it read did not include the `periodicalUpdate()` slot at the end of the same file. No product code was changed.

## Evidence (file:line, read this session)

| Item | Evidence |
| --- | --- |
| The clear the finding quotes | `plugins/Eq/EqSpectrumView.cpp:148` — `m_active.store(false, std::memory_order_relaxed);` at the end of a completed analysis, after `publish()` (`:145`) and `m_inProgress.store(false, ...)` (`:147`). |
| Gate at entry | `plugins/Eq/EqSpectrumView.cpp:87` — `if ( m_active.load(std::memory_order_relaxed) )`. With the flag false, `analyze()` is a no-op. Confirmed. |
| The re-arm the finding says is missing | `plugins/Eq/EqSpectrumView.cpp:383-388` — `void EqSpectrumView::periodicalUpdate() { m_periodicalUpdate = true; m_analyser->setActive( isVisible() ); update(); }`. The identical slot exists in the upstream reference copy (`tests/reference/Eq/EqSpectrumView.cpp:299-304`), so this is the inherited intended contract, not a later patch. |
| What drives it | `plugins/Eq/EqSpectrumView.cpp:275` — `connect( getGUI()->mainWindow(), SIGNAL( periodicUpdate() ), this, SLOT( periodicalUpdate() ) );` in the `EqSpectrumView` constructor. |
| Timer behind it | `src/gui/MainWindow.cpp:212` — `m_updateTimer.start( 1000 / 60, this );  // 60 fps` (started once in the `MainWindow` constructor; no `killTimer`/`stop` for it exists anywhere in `src/gui/MainWindow.cpp`). `src/gui/MainWindow.cpp:1917-1920` — `void MainWindow::timerEvent( QTimerEvent * _te) { emit periodicUpdate(); }`. |
| Both analysers get a view | `plugins/Eq/EqControlsDialog.cpp:55` (`m_inFftBands`) and `:59` (`m_outFftBands`) — each constructs an `EqSpectrumView`, so both analysers are re-armed by their own view's timer slot. |
| Audio-thread caller | `plugins/Eq/EqEffect.cpp:186` (`m_inFftBands.analyze(inOut)`) and `:296` (`m_outFftBands.analyze(inOut)`), each gated by `m_analyseInModel`/`m_analyseOutModel`, non-zero energy and `isViewVisible()` (`:184`, `:294`). The GUI never calls `analyze()`; it only sets the atomic flag. |
| `isViewVisible()` (second gate, also correctly maintained) | Set true only when the controls window is shown (`src/gui/EffectView.cpp:166`, `editControls()` show path) and false on hide (`:171`). The only other caller that opens an effect's controls goes through the same slot: `src/gui/EffectRackView.cpp:278` (`effectView->editControls()`). |
| Why the spectrum does not freeze after one analysis | At 44100 Hz a 2048-sample window fills in ~46 ms; the GUI re-arms every ~16.7 ms. Sequence while open and playing: audio thread analyses a full window → clears `m_active` → next timer tick sets it true again (view visible) → next full window is analysed. Between analyses the flag being false only skips re-running the FFT on every audio block; it does not stop the 60 Hz update. |
| Existing test documents the contract | `tests/src/core/AudioAnalysisTest.cpp:378-380` — "The GUI re-arms the analyser on every refresh, the analyser disarms itself after the analysis it ran." then `analyser.setActive(true);` before each `analyze()`. The test encodes exactly the clear/re-arm cycle. |
| Qt visibility semantics | `QWidget::isVisible()` is true when the widget and its ancestors up to the window are shown (Qt 6 docs, `qwidget.html` "visible" property, read this session). The spectrum views are children of the EQ dialog (`plugins/Eq/EqControlsDialog.cpp:55,59`), itself shown/hidden as a window; `isVisible()` therefore tracks the open state the finding describes. |

### Siblings checked

- `plugins/SpectrumAnalyzer/SaSpectrumView.cpp:815-821` `periodicUpdate()` sets `m_processor->setSpectrumActive(isVisible())` on the same `MainWindow::periodicUpdate()` timer — the same gating pattern, correctly wired.
- `plugins/SpectrumAnalyzer/SaWaterfallView.cpp` and `plugins/Vectorscope/VectorView.cpp` connect to the same signal likewise.
- `plugins/Eq/EqFader.h:59` connects `updateVuMeters()` to the same signal; the timer is a shared, long-lived source, not per-view.
- No other `setActive()`/`analyze()` caller exists in `plugins/Eq/` (fff `setActive`, `analyze`, `m_inFftBands`, `m_outFftBands` searches this session): the two `analyze` call sites and the one GUI `setActive` site above are all there is.

### Edge cases walked (no second bug found)

- **Hidden view:** `periodicalUpdate()` sets `m_active=false` and `EqEffect::processImpl` takes the `clear()` branch (`plugins/Eq/EqEffect.cpp:190`, `:301`). No FFT runs while hidden — intended.
- **EQ window closed via its own SubWindow close button** (`src/gui/SubWindow.cpp:108` connects close to `QWidget::close`, which does not run `EffectView::editControls()`, so `isViewVisible()` can stay true): `isVisible()` on the spectrum views is still false while closed, so `periodicalUpdate()` keeps `m_active=false` and `analyze()` stays a no-op regardless of the stale `isViewVisible()`. On reopen the next tick re-arms. The spectrum view's own flag still does its job; the stale `isViewVisible()` only costs a few no-op `analyze()` calls. Not this finding; noted under Other findings.
- **Silence:** `EqEffect` gates on `outSum > 0` (`plugins/Eq/EqEffect.cpp:184,294`) and clears otherwise. Unchanged by this verdict.
- **First analysis after open:** `m_active` is initialised true (`plugins/Eq/EqSpectrumView.cpp:45`), so the first window analyses even before the first tick.

## Why this is FALSE-POSITIVE and not ALREADY-FIXED

ALREADY-FIXED would mean the defect existed on this branch's base and a later commit removed it. The re-arm slot is present in `tests/reference/Eq/EqSpectrumView.cpp:299-304` (the untouched upstream copy) and in the current product file at `:383-388` with the same body; `git log --oneline -15 -- plugins/Eq/EqSpectrumView.cpp` this session shows the recent history is the FFT-window staging (`512199fe47`), the snapshot publish (`a7ab89bfe7`) and older LMMS work — no commit added or removed a re-arm. The behaviour the finding calls a bug (flag cleared, then never re-armed) never occurs on this branch: the flag is cleared *and* re-armed by design. The finding's proposed fix ("re-arm active in the GUI's periodical update") is already the code.

## Commands and exit codes (all run in this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-149.r1/logs`.

| Step | Exact command | EXIT | Observed |
| --- | --- | --- | --- |
| 1 | fff `grep`/`find_files` for `EqAnalyser`, `EqSpectrumView`, `setActive`, `analyze`, `m_inFftBands`, `m_outFftBands`, `periodicalUpdate`, `periodicUpdate`, `isViewVisible`, `getActive` (worktree path) | — | Located all call sites cited above; the only `setActive` site in `plugins/Eq/` is `plugins/Eq/EqSpectrumView.cpp:386`. |
| 2 | `git log --oneline -15 -- plugins/Eq/EqSpectrumView.cpp; echo EXIT=$?` | 0 | History listed; no re-arm change. `git show --stat` on `512199fe47` and `a7ab89bfe7`: EXIT=0. |
| 3 | `cmake --build build --target AudioAnalysisTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `[100%] Built target AudioAnalysisTest`. |
| 4 | from `build/tests`: `./AudioAnalysisTest theAnalyserKeepsTheSamplesThatDoNotFitIntoTheWindow theSpectrumIsPublishedAsAWholeSnapshot antiPhaseStereoHasZeroEnergy > .../logs/test-1-baseline.log 2>&1; echo EXIT=$?` | 0 | All three PASS, `Totals: 5 passed, 0 failed`. The first case drives the exact clear/re-arm cycle (`setActive(true)` per block, `tests/src/core/AudioAnalysisTest.cpp:380`). |
| 5 | from `build/tests`: `ctest -R '^AudioAnalysisTest$' --output-on-failure > .../logs/test-2-family.log 2>&1; echo EXIT=$?` | 0 | `1/1 Test #384: AudioAnalysisTest ... Passed`, `100% tests passed out of 1`. |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS` (all 8 rows PASS) before any edit; re-run before commit recorded in the Self-check. |
| 7 | Qt docs: `qt_documentation_search` + `qt_documentation_read qwidget.html symbol="visible"` | — | Confirms `isVisible()` semantics cited above. |

There is no product change, so there is no RED/GREEN product patch to reverse (procedure step 4b does not apply to a not-real verdict: the submit check's claim-only path covers this — `submit_check.py:147-150`). The existing tests in step 4/5 are the executable form of the contract: `theAnalyserKeepsTheSamplesThatDoNotFitIntoTheWindow` fails the count if the analyser does not re-arm between windows (it asserts exactly `blocks * blockFrames / FFT_BUFFER_SIZE` analyses), and it passes here.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable: FALSE-POSITIVE, no product change exists to revert. The executable evidence is the pre-existing contract test `theAnalyserKeepsTheSamplesThatDoNotFitIntoTheWindow` (`tests/src/core/AudioAnalysisTest.cpp:369-386`), which re-arms via `setActive(true)` (`:380`) exactly as `periodicalUpdate()` does in production and asserts the analysis count; run this session at step 4, EXIT=0 (PASS), and the whole `AudioAnalysisTest` CTest entry at step 5, EXIT=0. If the GUI stopped re-arming, production behaviour would freeze at one spectrum — the finding's symptom — and no existing test drives the real `EqSpectrumView` widget, so I verified the wiring by code instead (timer `:212`, emit `:1919`, connect `:275`, slot `:386`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** The cited tests use one `EqAnalyser` on the test stack with fixed input blocks (300-frame zero blocks; `0.5f` constant and silence), no threads, no sleeps, no clock. `theSpectrumIsPublishedAsAWholeSnapshot` injects its interleaving through `setPublishHook` (`plugins/Eq/EqSpectrumView.h:71-72`). Everything cross-thread in the product is `std::atomic` with relaxed/acquire-release ordering (`plugins/Eq/EqSpectrumView.h:86-96`); local TSan does not run on this box, so the race argument is the design one: the GUI only stores one atomic bool, the audio thread only loads/stores atomics.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** No fix was applied. Callers checked: both `analyze()` sites (`plugins/Eq/EqEffect.cpp:186,296`), both `clear()` sites (`:190,301`), the single GUI `setActive()` site (`plugins/Eq/EqSpectrumView.cpp:386`), both view constructions (`plugins/Eq/EqControlsDialog.cpp:55,59`), and the sibling views on the same timer (`SaSpectrumView`, `SaWaterfallView`, `VectorView`, `EqFader`). All consistent with one contract: the GUI owns the flag, the audio thread may analyse one window per arming.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.** No product file changed (`git status --porcelain` clean before the report commit). `EqAnalyser` is runtime-only state (never serialised; `EqControls::saveSettings`/`loadSettings` have no entry for it), so projects load and render exactly as before. No limit or check was added. Gates re-run after this report was written and before commit: `feature_check.py` EXIT=0, `RESULT: PASS`, all 8 rows PASS (`logs/feature-check-2.log`); `submit_check.py new-p21-149` EXIT=0, `RESULT: PASS - submit`, no FAIL left (`logs/submit-check-1.log`).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `plugins/Eq/EqSpectrumView.cpp:383-388` (the re-arm slot the finding missed), `:275` (its connection), `:86-87` + `:190` of `EqEffect.cpp` (the visible-only contract), `src/gui/MainWindow.cpp:212` and `:1917-1920` (the 60 fps driver). Full table above.
- **Sibling commands / undo / audio thread.** No command added or changed; the `ControlCommandsSnapshot` canary is untouched and no sibling command is affected. Nothing was added on the audio thread; the existing `analyze()` body allocates nothing (preallocated FFT plan/buffers, `fftwf_execute`, atomic stores via `publish()`), locks nothing and logs nothing.

## Other findings

- Closing the EQ window with the SubWindow's own close button (`src/gui/SubWindow.cpp:108`) hides it without clearing `EffectControls::isViewVisible()` (only `EffectView::editControls()` at `src/gui/EffectView.cpp:166,171` touches that flag). Harmless for the spectrum — `EqSpectrumView::isVisible()` still gates `m_active` — but the audio thread then calls `analyze()` into a false flag each block instead of taking the `clear()` branch. Outside this finding; not changed here.
- `EqAnalyser::copySpectrum()` is `const` but mutates `mutable m_lastSpectrum`/`m_lastEnergy` (`plugins/Eq/EqSpectrumView.h:97-100`). Safe for the single GUI reader today; two concurrent readers would race. Already noted in `cluster-new-p15-60.md`; not changed here.

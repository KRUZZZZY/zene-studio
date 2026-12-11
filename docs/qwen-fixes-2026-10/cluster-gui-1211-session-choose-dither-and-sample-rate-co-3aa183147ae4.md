FIXED

# Cluster gui-1211-session-choose-dither-and-sample-rate-co-3aa183147ae4 — Export SRC selection reconfigures and retains the live converter pool

## Decision

**REAL, FIXED.** The sweep's step drove the export dialog's Resampling combo to
Sinc-best and exported a WAV; RSS jumped 106 → 408 MB at export start and sat at
418.7 MB through the whole following step (`a-loudness-report-export`, 16 samples,
never below 418.6 MB). The retained realtime converter pool built for Sinc-best
never went away.

## Root cause (verified in code this session)

Two applications of the same choice, the first one permanent:

1. The dialog's Resampling combo applied its choice **eagerly**, on every change,
   through the `export.set_src_quality` control command
   (`src/gui/ExportQualityControls.cpp` `choiceBox` connected
   `currentIndexChanged` to `ControlRegistry::invoke("export.set_src_quality", …)`).
   That command calls `ExportRenderSettings::setSrcQuality(SincBest)`
   (`src/core/ControlCommandsExport.cpp:243`), whose engine listener
   (`AudioEngine::onSrcQualityChanged`, `src/core/AudioEngine.cpp:402-411`) runs the
   transactional switch over **every** retained converter:
   `applyConverterModeToRetainedStates` (`src/core/AudioEngine.cpp:280-296`) →
   `prepareConverterModeForRetainedStates` (`:299-321`) prepares the realtime
   voice pool, the sample-voice pool, every song instrument and every live play
   handle in the new mode, then adopts by pointer swap.

   The realtime voice pool is the big one: `initializeRealtimeVoiceConverterPool`
   is sized `(playHandleCapacity + 2·MaxNumber + 1) × (1 + CompSlipReaders::MaxReaders)`
   (`src/core/AudioEngine.cpp:142-150`), several thousand `src_new` states. Each
   Sinc-best state carries ~20 KB of filter tables where Linear is near-empty,
   which is the +300 MB the sweep measured. (Cluster 5284 built this pool
   deliberately so the render path never allocates; the cost is the pool's, and
   it is real.)

2. When the export then started, `ProjectRenderer` published the dialog's
   OutputSettings quality (`src/core/ProjectRenderer.cpp:158-159` →
   `ExportRenderSettings::publishRenderSelection`). Because step 1 had already
   set the process-wide selection to Sinc-best, the publication captured
   Sinc-best as the **pre-render** value (`src/core/ExportRenderSettings.cpp:198-200`),
   and `retireRenderSelection` put Sinc-best back when the renderer died
   (`:234-241`). Nothing anywhere switched the pool back to Linear, so the
   expensive pool stayed resident for the rest of the session — exactly the
   observed 419 MB plateau.

The render-only publication/retirement machinery itself was already correct
(cluster 5239): a renderer handed Sinc-best in its OutputSettings *without* the
eager dialog switch publishes it for its lifetime and retires it to the
pre-render quality. The defect was the dialog applying the choice eagerly (and
recording it as the inherited selection) before the render ever started.

## The fix (at the cause, dialog-local)

The Resampling combo no longer applies anything. `src/gui/ExportQualityControls.cpp`
splits the helper: `appliedChoiceBox` keeps the eager command wiring for Dither
(an atomic store, no pool cost), while the Resampling combo is a plain staged
combo whose current value the dialog hands to its render:

- `src/gui/ExportQualityControls.cpp:53-74` — `choiceBox` (staged) and
  `appliedChoiceBox` (eager; Dither only), with the gui-1211 rationale at `:88-93`.
- `include/ExportQualityControls.h:42-47` +
  `src/gui/ExportQualityControls.cpp:103-111` — `exportResamplingCombo(group)`
  returns the staged combo so the dialog can read it.
- `src/gui/modals/ExportProjectDialog.cpp:389-410` —
  `ExportProjectDialog::exportSettings()` writes the staged combo's wire name
  (parsed by `srcQualityFromName`) into the OutputSettings it builds. That
  OutputSettings is what `onStartButtonClicked` hands to `RenderManager` →
  `ProjectRenderer`, which publishes and retires it (cluster 5239 machinery,
  unchanged). The dialog keeps the combo pointer (`include/ExportProjectDialog.h:134-135`).

Behaviour after the fix:

- Choosing Sinc-best in the dialog changes **nothing** process-wide: the live
  pool stays Linear, `export.get_settings` still reports the inherited
  selection, and no undo step is recorded for a dialog-local staging choice.
- Starting the export publishes Sinc-best (pool rebuilt for the render, as
  before), and destroying the renderer retires it back to the pre-render
  quality (Linear by default) — the pool's expensive states are freed, so RSS
  returns to its pre-export level instead of plateauing.
- `export.set_src_quality` (agent/CLI) is untouched: it still sets the
  process-wide selection transactionally, with its undo step, for callers that
  genuinely want a persistent choice. `ProjectRenderer`'s
  publish/retire contract (cluster 5239) is untouched and still covered by
  `ExportWavDitherTest`.

Siblings checked: the Dither combo (same eager wiring, kept — `setDitherMode`
is one atomic store, and the sweep's step chose noise-shaped TPDF alongside;
dither retains its apply-at-once + undo semantics). `OutputSettings` defaults
(`include/OutputSettings.h:82-83`) and the CLI `--src-quality` path
(`src/core/main.cpp:1264-1268`, sets the selection explicitly before rendering —
a command-line invocation that exits after the render, not a resident GUI
session) are unchanged. No control command added or altered
(`ControlCommandsExport.cpp` untouched), so the
ControlCommandsSnapshot canary does not move. No audio-thread change: the pool
switch still happens only on control threads under the engine's change guard
(`AudioEngine.cpp:283`), and the dialog change is widget state only.

## Regression test (RED → GREEN, deterministic)

`tests/src/gui/ExportQualityControlsTest.cpp`:

- `theDialogSetsDitherAndResampling` (rewritten): choosing noise-shaped dither
  + Sinc-best in the dialog asserts (a) dither applies at once and is inherited,
  (b) `dialog.exportSettings().srcQuality() == SincBest`, (c)
  `ExportRenderSettings::srcQuality() == Linear` and a freshly claimed realtime
  voice converter is still `Mode::Linear` — i.e. the live pool was **not**
  reconfigured by the dialog choice.
- `aDialogStagedChoiceAppliesOnlyDuringItsRender` (new): a `ProjectRenderer`
  built from the dialog's staged settings publishes Sinc-best (pool voice
  reports `Mode::SincBest`) and, on destruction, retires to Linear (pool voice
  back to `Mode::Linear`). It also captures the dialog with "Sinc - best"
  staged through the product's own `window.screenshot` command
  (`window=active`, falling back to the dialog's `grab()` offscreen, the
  `ChannelPickDialogTest` pattern) to a stable evidence path
  (`ZENE_EXPORT_DIALOG_SHOT`).

No clocks, sleeps or races: the assertions read the pool's reported mode and the
process-wide selection synchronously around widget/record lifetimes.

## Commands and EXIT codes

All logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-choose-dither-and-sample-rate-co-3aa183147ae4.r2/logs`.
(Round 1's session ended without committing; round 2 re-applied the identical
fix and re-ran every proof below in the r2 log folder.)

| Stage | Command | Exit | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target ExportQualityControlsTest -j4` | 0 | `build-1-baseline.log` |
| RED build (test written first) | `cmake --build build --target ExportQualityControlsTest -j4` | 0 | `build-2-red.log` |
| **RED** | `cd build/tests && LMMS_PLUGIN_DIR= ctest -R '^ExportQualityControlsTest$' --output-on-failure` | **8** | `test-2-red.log`: `Actual (ExportRenderSettings::srcQuality()): 3` vs `Expected (SrcQuality::Linear): 0` in both new assertions |
| GREEN build | `cmake --build build --target ExportQualityControlsTest zene -j4` | 0 | `build-3-green.log` |
| **GREEN** | same ctest | **0** | `test-3-green.log` (1/1) |
| Family (13) | build 12 family targets + `ctest -R '^(ExportQualityControlsTest\|AudioResamplerPoolMemoryTest\|AudioResamplerRatioTest\|PatmanLoadTest\|ExportWavDitherTest\|ExportDitherTest\|ExportNoiseShaperTest\|ExportProjectDialogPresetTest\|ExportProjectDialogReportTest\|ExportChannelsTest\|StemExportTest\|SurroundExportTest\|ExportWavWriteErrorTest)$' --output-on-failure` | 0 | `build-4-family.log`, `test-4-family.log` (13/13) |
| 4b un-fix | `git diff -- src/gui/ExportQualityControls.cpp src/gui/modals/ExportProjectDialog.cpp include/ExportProjectDialog.h include/ExportQualityControls.h > logs/fix.patch` (EXIT 0); `git apply -R logs/fix.patch` (EXIT 0); rebuild (EXIT 0) | 0 | `fix.patch`, `build-5-unfix.log` |
| **4b RED** | `cd build/tests && LMMS_PLUGIN_DIR= ctest -R '^ExportQualityControlsTest$' --output-on-failure` | **8** | `test-5-unfix-red.log` (same two FAILs, Actual 3 vs 0) |
| 4b re-fix | `git apply logs/fix.patch` (EXIT 0); `cmake --build build --target ExportQualityControlsTest zene -j4` (EXIT 0) | 0 | `build-6-refix.log` |
| **4b GREEN** | same ctest | **0** | `test-6-refix-green.log` (1/1) |
| Screenshot capture (evidence) | `cd build/tests && LMMS_PLUGIN_DIR= ZENE_EXPORT_DIALOG_SHOT=…/logs/dialog-staged.png ./ExportQualityControlsTest aDialogStagedChoiceAppliesOnlyDuringItsRender` | 0 | `shot-run.log`; PNG sha256 `cb3d540b2628adeb2e4649de1cba1102d2d92d6407bfbb3705537bd3d4a762a8` — opened and checked: Render quality group shows `Resampling: Sinc - best` |
| Gates | `python3 …/feature_check.py <worktree>` | 0 | `gates-1.log`: all 8 PASS, `RESULT: PASS` |

Registration: `include/ExportProjectDialog.h` and
`src/gui/modals/ExportProjectDialog.cpp` are inherited — gui-1211 reasons
appended to `tests/upstream-modifications.txt` (ends with newline, verified).
`src/gui/ExportQualityControls.cpp` / `include/ExportQualityControls.h` are
fork sources already in `tests/fork-sources.txt`; no new file, so no
fork-sources change. The test file is fork-listed already.

## Self-check

1. **The regression test FAILS without the fix and PASSES with it.** RED before
   the fix: exit 8 (`test-2-red.log`, Actual `3` vs Expected `0`). 4b proof:
   `git apply -R logs/fix.patch` (EXIT 0) → rebuild (EXIT 0) → ctest
   **EXIT=8** (`test-5-unfix-red.log`); `git apply logs/fix.patch` (EXIT 0) →
   rebuild (EXIT 0) → ctest **EXIT=0** (`test-6-refix-green.log`).
2. **Deterministic.** No wall-clock, sleeps or races: the test sets combo
   indices synchronously and reads `ExportRenderSettings::srcQuality()` and a
   claimed pool voice's `mode()` between widget/renderer lifetimes. The
   screenshot capture is evidence only; no assertion depends on pixels beyond
   the file existing.
3. **Cause and completeness.** The eager application was the cause; the fix
   removes it at its only GUI site. Siblings checked: Dither combo (kept
   eager — atomic store, undo semantics preserved); `export.set_src_quality`
   command (unchanged — still the persistent-selection path with undo, used by
   agents/CLI); `ProjectRenderer` publish/retire (unchanged, cluster 5239,
   still guarded by `ExportWavDitherTest`); CLI `--src-quality` (unchanged);
   `OutputSettings` inheritance defaults (unchanged). The retained-state
   families the pool switch covers (realtime pool, sample-voice pool,
   SlicerT/AudioFileProcessor/Patman instrument states — cluster 5284) are not
   touched; they still switch transactionally when a render publishes.
4. **No collateral damage.** With no dialog choice made, `exportSettings()`
   returns exactly the defaults it returned before (inherited selection). A
   dialog choice now affects only that dialog's render, instead of also
   becoming the inherited selection and rebuilding the pool outside any
   render. Old projects/saved data: no serialization changed (the export
   dialog settings are not persisted; the process-wide selection defaults are
   unchanged). No new limit or check rejects any caller.
5. **Realtime / undo / commands.** Nothing added to any audio-thread path; the
   change is widget state plus one enum parse in `exportSettings()` (control
   thread). No control command added or changed (snapshot canary unmoved).
   Undo: the dialog no longer records an `export.set_src_quality` undo step
   for a staging choice — that step's whole effect was the eager pool rebuild
   being removed; `export.set_src_quality` invoked directly still records its
   one honest step. The dialog-undo preset test
   (`ExportProjectDialogPresetTest`) passes in the family run.
6. **GUI evidence.** `dialog-staged.png` (sha256 above) was captured through
   the product's own `window.screenshot` (`src/gui/ControlCommandsShell.cpp`)
   with the dialog driven to Sinc-best staged, and opened this session: the
   Render quality group reads `Resampling: Sinc - best`. The companion
   assertion in the same test proves the live pool stayed Linear at that
   moment, and the publish/retire assertions prove the pool follows only
   during the render.

## Other findings

- The CLI `--src-quality` path (`src/core/main.cpp:1264-1268`) also applies the
  selection eagerly via `ExportRenderSettings::setSrcQuality`, but a CLI
  render process exits after rendering, so no resident pool lingers; left as
  is (outside this finding's GUI scope).
- `ExportRenderSettings::reset()` (`src/core/ExportRenderSettings.cpp:175-185`)
  switches the pool back to Linear through the same listener, so tests and any
  future "reset render settings" affordance already have a way to release the
  pool; the dialog simply no longer needs one.

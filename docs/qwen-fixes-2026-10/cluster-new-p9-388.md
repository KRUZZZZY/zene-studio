FIXED

## Evidence

The finding is real. At base commit `8e48d6bd35`, `src/core/RenderManager.cpp:225` restored the hard-coded override `0` and tail `1` at lines 233–234. The Song uses these settings when determining the next non-marker render's end at `src/core/Song.cpp:1371` and `:1383`. The regression reproduces a caller's override changing from 11 bars to 0.

`src/core/RenderManager.cpp:176` captures the prior override before pinning or clearing it, and `:213` captures the prior tail before applying the stem options. The shared cleanup at `:219` restores each captured value and clears its snapshot. It runs after the existing worker join on abort at `:53` and before the completion signal at `:85`. A renderer refusal advances the same queue at `:290`. A renderer that starts and later reports a write error also goes through the same exhaustion branch after the verdict is read at `:69`.

## Regression matrix

| Path | Evidence |
| --- | --- |
| Aligned completion and queue exhaustion | `stemExportRestoresRenderLength(aligned-completion)` checks a prior override of 11 and a zero tail after the manager signals completion. |
| Unaligned completion and reconfiguration | `unaligned-completion` disables alignment and checks exact restoration with a different prior tail. The existing trimmed-stem test measures the per-track lengths in the output. |
| Abort | `abort` cancels the unaligned batch before delivering the worker's queued completion. It checks both settings after the existing renderer join. |
| Refusal | `renderer-refusal` requests surround against a stereo master, verifies failure, then checks the saved values after the refused renderers drain the queue. |
| Empty queue and deleted queued track | The early return at `src/core/RenderManager.cpp:194` precedes both temporary writes. The existing `deletedQueuedTrackIsSkipped` test exercises queue exhaustion with a deleted track. |
| Sibling render paths | The existing per-track alignment test and subsequent full-project mix test passed. The control command tests exercised the child-process entry point. |
| Realtime and platforms | Snapshots use inline integer storage on the manager thread. The configured Linux build used Qt 6.12. The test uses Qt 5-era event loops and Qt Test APIs. Hosted Qt 5/MSVC/macOS builds and TSan were unverified locally. |

## Commands and exit codes

Build and patch commands ran from the worktree. CTest ran from its `build/tests` directory. The pre-edit test matrix is in `matrix-01.md` in the run log directory.

- `build-01.log` ran `cmake --build build --target help` (EXIT=0).
- `test-01.log` ran `ctest -N -R 'StemExportTest|control-stem-export-verb'` (EXIT=0).
- `test-02-discovery.log` ran `ctest -N -R 'StemExportTest|ControlStemExportVerb'` (EXIT=0).
- `build-02-red.log` ran `cmake --build build --parallel 4 --target zene StemExportTest ControlStemExportTest` (EXIT=0).
- `test-03-red.log` ran `ctest -R '^StemExportTest$' --output-on-failure` (EXIT=8).
- `build-03-red.log` ran `cmake --build build --parallel 4 --target zene StemExportTest` (EXIT=0).
- `test-04-red.log` ran `ctest -R '^StemExportTest$' --output-on-failure` (EXIT=8).
- `build-04-green.log` ran `cmake --build build --parallel 4 --target zene StemExportTest ControlStemExportTest ExportWavWriteErrorTest MasteringTest SurroundExportTest AccessibilityWalkTest ExportChannelsTest ExportProjectDialogPresetTest ExportProjectDialogReportTest ExportQualityControlsTest` (EXIT=0).
- `test-05-green-family.log` ran `ctest -R 'StemExportTest|ControlStemExportVerb' --output-on-failure` (EXIT=0).
- `patch-01-reverse.log` ran `git diff -- include/RenderManager.h src/core/RenderManager.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-388.r1/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-388.r1/logs/fix.patch` (EXIT=0).
- `build-05-reversed.log` ran `cmake --build build --parallel 4 --target zene StemExportTest` (EXIT=0).
- `test-06-reversed.log` ran `ctest -R '^StemExportTest$' --verbose --output-on-failure` (EXIT=8).
- `patch-02-restore.log` ran `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-388.r1/logs/fix.patch` (EXIT=0).
- `build-06-restored.log` ran `cmake --build build --parallel 4 --target zene StemExportTest ControlStemExportTest ExportWavWriteErrorTest MasteringTest SurroundExportTest AccessibilityWalkTest ExportChannelsTest ExportProjectDialogPresetTest ExportProjectDialogReportTest ExportQualityControlsTest` (EXIT=0).
- `test-07-restored.log` ran `ctest -R '^StemExportTest$' --verbose --output-on-failure` (EXIT=0).
- `gates-01.log` ran `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-388.r1/logs/gates-01-details python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-388` (EXIT=0).

The initial red run also hit a write-verdict assertion in the abort row. Cancellation can finish before a WAV buffer is written, so the final abort row asserts the settings and the manager's completion state. The corrected pre-fix run and the product-only reversal both reached the settings assertion in all four rows. `test-06-reversed.log:46` shows `Actual (actualOverride): 0` and `Expected (priorOverride): 11`. The restored run passed all four rows.

## Self-check

1. **Detecting regression.** The product-only reverse command and rebuild exited 0. CTest then exited 8 after four settings assertion failures at `tests/src/core/StemExportTest.cpp:357`. The restore command, rebuild and rerun all exited 0. The green assertions at lines 357–358 check both settings.
2. **Determinism.** The fixture assigns known integer settings and waits for the manager's completion signal. The refusal drains synchronously. The abort runs before event dispatch can advance the batch and uses the existing join. The abort row leaves file-write status outside its assertions because cancellation can occur before the first successful buffer write. [Qt connection types](https://doc.qt.io/qt-6/qt.html#ConnectionType-enum), [QThread wait](https://doc.qt.io/qt-6/qthread.html#wait)
3. **Callers and siblings.** CLI stem, per-track and single-file export dispatch through `src/core/main.cpp:1632`. `render.stems` reaches that CLI in a child process (`src/core/ControlCommandsRenderStems.cpp:17`). The export dialog dispatches per-track and single-file renders at `src/gui/modals/ExportProjectDialog.cpp:561` and aborts at `:580`. Mastering calls the single-file path at `src/core/MasteringJob.cpp:332`. Per-track export shares the override snapshot at `src/core/RenderManager.cpp:168` and keeps the caller's tail. Single-file renders have no temporary length settings to restore. The existing aligned, trimmed, tail, deleted-track and default-mix tests passed in the StemExportTest target.
4. **Collateral damage, realtime and undo.** The product diff changes only RenderManager's in-memory settings lifecycle. Project serialization and Song's render-end calculation are untouched. The snapshots occur before `ProjectRenderer::startProcessing()` and are restored on the manager thread after queue completion or the existing abort join (`src/core/ProjectRenderer.cpp:394`). This adds no per-period work, allocation, locking or waiting. The patch adds no project edit, undo entry or control command.
5. **Verdict evidence.** FIXED. The base cleanup and reproduced assertion failure establish the defect. The restored regression proves the fix.

The post-commit completion check records its command, table and exit code in `submit-01.log`.

## Other findings

The host emitted a hwloc CPU-topology discovery warning during the successful builds.

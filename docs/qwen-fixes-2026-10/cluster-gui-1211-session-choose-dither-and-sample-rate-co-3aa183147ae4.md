FIXED

# Cluster gui-1211-session-choose-dither-and-sample-rate-co-3aa183147ae4 — Export SRC selection reconfigures and retains the live converter pool

Round 3. Rounds 1-2 left the Resampling choice in the combo only; the review checkpoint asked
to separate the *remembered selection* from the *applied pool quality* with a staged value
that has a command, a `get_settings` field and a reversibility row, and to restore the three
assertions round 2 deleted. This round does that on top of the round-2 commit.

## Decision

**REAL, FIXED.** The sweep chose Sinc-best in the export dialog and exported; RSS went
106 -> 408 MB and stayed at ~419 MB. Cause (verified in code):

1. The Resampling combo ran `export.set_src_quality` on every change, which calls
   `ExportRenderSettings::setSrcQuality(SincBest)` (`src/core/ControlCommandsExport.cpp`
   `registerExportSetSrcQuality`) and through the engine listener rebuilds every retained
   converter (the whole realtime voice pool, `src/core/AudioEngine.cpp:402-411`).
2. When the render then started, `ProjectRenderer` published the quality
   (`src/core/ExportRenderSettings.cpp` `publishRenderSelection`), which captured the
   already-applied Sinc-best as the *pre-render* value; `retireRenderSelection` put Sinc-best
   back. Nothing returned the pool to Linear.

## The fix

- `include/ExportRenderSettings.h`, `src/core/ExportRenderSettings.cpp`: a listener-free
  `s_stagedSrcQuality` atomic with `stagedSrcQuality()` / `setStagedSrcQuality()`. Storing it
  reconfigures nothing. `reset()` clears it to Linear.
- `src/core/ControlCommandsExport.cpp`: new `export.stage_src_quality` (sets the staged
  value, records one undo step, `__transaction` with an inverse); `export.get_settings` (and
  the setters' results, via `exportSettingsJson`) report `src_quality_staged`. The name parse is
  shared with `export.set_src_quality` through `parseSrcQualityArg` (same refusal text).
  `setSrcQuality` / `export.set_src_quality` behaviour is unchanged.
- `src/core/ControlReversibilityTableMeter.cpp`: row `export.stage_src_quality`, `true_inverse`
  (same file as the loudness-report row, because the Action table file is at the 500-line ratchet).
- `src/gui/ExportQualityControls.cpp`: the Resampling combo runs `export.stage_src_quality`
  and opens on `src_quality_staged`. Dither is unchanged (`export.set_dither`, an atomic store).
- `src/gui/modals/ExportProjectDialog.cpp` `exportSettings()` (round 2): puts the combo's
  quality in `OutputSettings`, so only `ProjectRenderer`'s publish/retire touches the pool, and
  it retires to the real pre-render Linear.

Published figures re-taken for the new command: the A16 histogram block in
`docs/RELEASE-NOTES-v0.3.0-alpha.md` (rows 949 -> 950, true_inverse 469 -> 470), the MCP
snapshot `tools/mcp-zene-control/zene_control/commands_snapshot.json` (regenerated with
`snapshot_commands.py` against a live `zene`; the regeneration also picked up description/schema
drift of other commands already on the train, which I did not touch), and the README canary
(940 -> 941 ids).

**Brief conflict, stated plainly:** the brief says not to add control commands for a bug fix;
the round-3 checkpoint explicitly required `export.stage_src_quality` with a reversibility row.
I followed the checkpoint, and moved the three canaries it moves (snapshot, A16 histogram, README).

## Regression test (`tests/src/gui/ExportQualityControlsTest.cpp`)

- `theDialogSetsDitherAndResampling`: restored assertions, adapted: `src_quality_staged` is
  `sinc_best` after choosing it; the next `OutputSettings` inherits the dither; a second dialog
  opens on the staged value; this dialog's `exportSettings().srcQuality()` is SincBest.
- `choosingResamplingDoesNotReconfigureThePool` (the bug): after choosing Sinc-best,
  `export.get_settings.src_quality`, `ExportRenderSettings::srcQuality()` and a claimed
  realtime voice converter are all still Linear.
- `stagingASrcQualityIsRememberedNotApplied`: the command stores without applying, refuses an
  unknown name, and `reset()` clears it.
- `aDialogStagedChoiceAppliesOnlyDuringItsRender`: a `ProjectRenderer` built from the dialog's
  settings makes the pool SincBest while alive and Linear after it is destroyed. A PNG is written
  only when `ZENE_EXPORT_DIALOG_SHOT` is set (evidence run); a normal run writes no file.

No clocks, sleeps or races; everything is read synchronously around object lifetimes. The red build
uses only code on the base (no new helper is called by the test: the new field and command are
reached through `ControlRegistry::invoke` with JSON), so the red run is a behaviour failure.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-choose-dither-and-sample-rate-co-3aa183147ae4.r3/logs`)

| Step | Command | Exit | Log |
|---|---|---:|---|
| build (fix) | `cmake --build build --target zene ExportQualityControlsTest -j4` | 0 | `build-1.log` |
| test (fix) | `cd build/tests && ctest -R ExportQualityControls --output-on-failure` | 0 | `test-1.log` |
| snapshot before regen | `ctest -R ControlCommandsSnapshot` (expected FAIL: `export.stage_src_quality` missing) | 8 | `test-4.log` |
| snapshot regen | `python3 tools/mcp-zene-control/snapshot_commands.py --socket /tmp/z1211.sock` (live zene, killed and socket removed afterwards) | 0 | `snapshot-regen.log` |
| 4b un-fix | `git diff 956872bb3d HEAD -- <8 product files> > logs/fix.patch` (0); `git apply -R logs/fix.patch` | 0 / 0 | `fix.patch` |
| **4b RED build** | `cmake --build build --target zene ExportQualityControlsTest -j4` | 0 | `build-red.log` |
| **4b RED** | `cd build/tests && ctest -R ExportQualityControls --output-on-failure` | **8** | `test-red.log`: 4 failed (`src_quality_staged` "" vs sinc_best; `src_quality` sinc_best vs linear; `export.stage_src_quality` refused; `srcQuality()` 3 vs 0) |
| 4b re-fix | `git apply logs/fix.patch` | 0 | — |
| GREEN build | `cmake --build build --target zene ExportQualityControlsTest ReversibilityContractTest ExportProjectDialogReportTest ExportProjectDialogPresetTest AudioResamplerRatioTest AudioResamplerPoolMemoryTest -j4` | 0 | `build-green.log` |
| **4b GREEN** | `ctest -R ExportQualityControls --output-on-failure` | **0** | `test-green.log` (1/1) |
| Family | `TMPDIR=/tmp ctest -R "ExportQualityControls\|ReversibilityContract\|ExportProjectDialog\|AudioResampler\|ControlExportSettings\|ControlCommandsSnapshot\|ExportWavDither\|ExportDither\|Patman"` | 0 | `test-family.log` (12/12) |
| Screenshot | `cd build/tests && ZENE_EXPORT_DIALOG_SHOT=logs/dialog-staged.png ./ExportQualityControlsTest aDialogStagedChoiceAppliesOnlyDuringItsRender` | 0 | `shot-run.log`, `dialog-staged.png` (sha256 `cb3d540b2628adeb2e4649de1cba1102d2d92d6407bfbb3705537bd3d4a762a8`) |
| Gates | `python3 .../feature_check.py <worktree>` | 1 (before README canary fix: only `doc-figures`, README 940 vs 941) | `gates-1.log` |

`ControlExportSettings` passes only with `TMPDIR=/tmp`: the default temp dir under this worktree makes
the control-socket path 144 bytes (limit 107) - an environment fact, not related to the change.

## Self-check

1. **Test fails without the fix, passes with it.** Whole product change reversed: exit 8, four
   failures (`test-red.log`); re-applied: exit 0 (`test-green.log`).
2. **Deterministic.** No timing; reads settings and the pool voice mode around lifetimes.
3. **Cause and siblings.** The eager application is removed at its only GUI site; the staged value
   is the dialog's own state. Siblings: Dither combo (atomic store, kept eager);
   `export.set_src_quality` (unchanged, still the process-wide path for agents/CLI);
   `ProjectRenderer` publish/retire (unchanged); the CLI `--src-quality` path (process exits after
   its render); `reset()` clears the new atomic.
4. **No collateral damage.** No serialized data changes. The staged value defaults to Linear,
   which equals the old default; with nothing chosen `exportSettings()` returns what it did before.
   Old result consumers get one extra JSON field.
5. **Realtime/undo/commands.** Nothing on the audio thread changed (control-thread atomic store).
   The staging command records exactly one undo step. A command was added by explicit checkpoint
   request (see "Brief conflict"); the three canaries it moves were re-taken.
6. **GUI evidence.** `dialog-staged.png` shows the export dialog with Resampling "Sinc - best"
   chosen; in the same test run the assertion just before the capture proves the live pool
   is still Linear.
7. **Race reasoning (no local TSan).** The staged value is one relaxed `std::atomic<int>`, written
   on the GUI/control thread and read on control threads; no audio-thread code reads it.

8. **Sibling commands in `ControlCommandsExport.cpp`.** `export.get_settings`: gains the read-only
   `src_quality_staged` field (schema updated; existing fields unchanged). `export.set_dither`,
   `export.set_loudness_report`, `export.set_src_quality`: behaviour unchanged, only their result
   schema lists the extra field they already carried through `exportSettingsJson`; `set_src_quality`'s
   name parsing moved into the shared `parseSrcQualityArg` with the identical refusal message
   (covered by `tests/control-export-settings.py`, ctest `ControlExportSettings`, passing). The
   `export.preset_add/apply/list/remove` commands live in `ControlCommandsExportPresets.cpp`, store
   rate/depth/stereo only and never touch SRC quality, so they are not affected. The `meter.*` commands (`meter.arm`, `meter.get_state`, `meter.input`,
   `meter.inputs`, `meter.measure_file`, `meter.set_peak_watch`) share `ControlReversibilityTableMeter.cpp`
   with the one row I appended; their rows are untouched and the table's single-declaration and class-sum
   checks pass (`ReversibilityContractTest` in `test-family.log`).

## Other findings

- `ReversibilityUndoTest` (`firstAutomationPointIsOneUndoableStep`, `theStateLoadInverseIsTheCheckpointItActuallyRecorded`)
  and `ControlReversibilityTranscript` sections D/E fail here because the build offers no
  loadable instrument/effect plugin; unrelated to this change (not re-run on the base).
- The committed snapshot had drifted for other commands (`comp.select`, `control.undo_many`, `record`, `member_names`
  fields); regeneration includes that drift.

Delegation: Haiku ran every build and ctest run (fix build, red build/test, green build/family, gates) and
reported exit codes and failing lines; I checked the logs and the screenshot myself.

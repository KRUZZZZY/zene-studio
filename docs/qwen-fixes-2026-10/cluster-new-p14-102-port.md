FIXED

# new-p14-102-port: switching away from surround WAV leaves the loudness option disabled

## Verdict: REAL, fixed

Choosing Surround on the WAV page cleared and disabled the loudness-report checkbox
(`ExportProjectDialog::onChannelModeChanged`, formerly `src/gui/modals/ExportProjectDialog.cpp:376-382`).
That is correct for an effective surround export: `surroundexport::refusal()` refuses a
surround export carrying a loudness report (`src/core/SurroundExport.cpp:136-140`).

But the file-format handler never recomputed that state. `exportSettings()` only reads the
channels combo on the WAV page (`src/gui/modals/ExportProjectDialog.cpp:424-429`), so every
non-WAV export is stereo regardless of the combo's retained Surround choice. Consequences:

- WAV + Surround chosen, then format switched to FLAC/Ogg/MP3: the loudness checkbox stayed
  `setEnabled(false)` forever (channel combo off-page), although the export is stereo and
  the report is available. This is the reported bug.
- Symmetric sibling: format switched back to WAV with Surround still chosen left the box
  enabled (and, if the user had ticked it on the other page, checked), producing settings
  that `onStartButtonClicked()` then refused.

## Fix

One helper now owns the invariant "loudness is unavailable exactly for an effective
surround export (WAV + Surround channel mode)", called from both handlers that can change
that effective state:

- `include/ExportProjectDialog.h:78-83` — declaration and rationale.
- `src/gui/modals/ExportProjectDialog.cpp:386-396` — `updateLoudnessReportAvailability()`:
  clears the checkbox and disables it only when the format is Wave and the channel mode is
  Surround; otherwise enables it. The cleared state is not auto-restored on switch-back,
  matching the pre-existing Surround→Stereo behaviour (a user who deliberately unticked the
  report before choosing Surround does not get it forced back on).
- `src/gui/modals/ExportProjectDialog.cpp:381-384` — `onChannelModeChanged()` delegates to it.
- `src/gui/modals/ExportProjectDialog.cpp:357-360` — `onFileFormatChanged()` calls it after
  rebuilding the format rows.

Siblings checked: `showPresetSettings()` (`src/gui/modals/ExportProjectDialog.cpp:473`)
changes format first and channel mode second through the same combos,
so both handlers converge on the same state for preset application, including a preset that
names FLAC with a retained Surround choice (effective stereo, report enabled — previously
`onChannelModeChanged` alone would have disabled it).

No control commands added, no audio-thread code touched (GUI dialog only), no saved-data or
project format change.

## Regression test

`tests/src/gui/ExportProjectDialogPresetTest.cpp:451`
(`switchingAwayFromSurroundWavReenablesTheLoudnessReport`) drives the dialog's own
`exportChannelsCombo` / `exportFileFormatCombo` widgets on a 5.1 master (set through the
same `mixer.channel_format` command the existing surround-preset slot uses, restored to
stereo afterwards):

1. Stereo WAV: report enabled and checked (default).
2. Channels → Surround: report unchecked and disabled.
3. Format → FLAC: `exportSettings().channelMode()` is Stereo and the report is enabled again
   (the RED failure), tickable, and reaches `exportSettings().loudnessReport()`.
4. Format → WAV with Surround still chosen: report disabled and unchecked again, and
   `exportSettings().loudnessReport()` is false.
5. Channels → Stereo: report enabled again (pre-existing path, guarded).

No sleeps or timing seams: combo changes are synchronous signals, asserted immediately.

Screenshot evidence: the slot grabs the dialog while on the FLAC page with the report
re-enabled and ticked, when `ZENE_EXPORT_SURROUND_FORMAT_PROOF_PNG` is set.
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-102-port.r2/logs/screenshot-surround-format.png`,
sha256 `5e32e8e3500b98a4c12939cf877d4d7a44d792ca6f991f3b16b25225bea22bff`. I opened the PNG:
it shows File format FLAC, Channels combo still reading "Surround 5.1 (6 channels)", and
"Loudness report (EBU R128)" enabled (dark text) and checked — the state the bug prevented.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-102-port.r2/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/build-1-red.log 2>&1` | 0 |
| RED test | `ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/test-1-red.log 2>&1` (from `build/tests`) | 8 — FAIL at `tests/src/gui/ExportProjectDialogPresetTest.cpp:482`: `'report->isEnabled()' returned FALSE. (switching the format away from surround WAV left the loudness report disabled)`; other 7 slots passed |
| GREEN build | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/build-2-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/test-2-green.log 2>&1` | 0 |
| Screenshot run | `ZENE_EXPORT_SURROUND_FORMAT_PROOF_PNG=…/screenshot-surround-format.png ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/test-3-screenshot.log 2>&1` | 0 |
| zene rebuild (header changed) | `cmake --build build --target zene -j4 > …/build-3-zene.log 2>&1` | 0 |
| Family, first attempt | `ctest -R 'ExportProjectDialog\|ExportQualityControls' --output-on-failure > …/test-4-family.log 2>&1` | 8 — `ExportQualityControlsTest` and `ExportProjectDialogReportTest` binaries not yet built ("Not Run"); `ExportProjectDialogPresetTest` passed |
| Family build | `cmake --build build --target ExportProjectDialogReportTest ExportQualityControlsTest -j4 > …/build-4-family.log 2>&1` | 0 |
| Family test | `ctest -R 'ExportProjectDialog\|ExportQualityControls' --output-on-failure > …/test-5-family.log 2>&1` | 0 |
| Negative control: extract patch | `git diff -- include/ExportProjectDialog.h src/gui/modals/ExportProjectDialog.cpp > …/fix.patch` | 0 |
| Negative control: revert product fix | `git apply -R …/fix.patch` | 0 |
| Negative build | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/build-5-negative.log 2>&1` | 0 |
| Negative test | `ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/test-6-negative.log 2>&1` | 8 (fails without the fix, as required) |
| Restore fix | `git apply …/fix.patch` | 0 |
| Restored build | `cmake --build build --target ExportProjectDialogPresetTest zene -j4 > …/build-6-restored.log 2>&1` | 0 |
| Restored test | `ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/test-7-restored.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-102-port > …/feature-check-1.log 2>&1` | 0 — all 8 gates PASS |

No new files were created, so no `fork-sources.txt` / `upstream-modifications.txt` change was
needed (both changed product files and the test file were already registered; the gates above
confirm it).

## Other findings

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).** Without the
  product change: build EXIT 0 (`build-5-negative.log`), ctest EXIT 8 (`test-6-negative.log`,
  same assertion as the original RED run, `test-1-red.log` EXIT 8). With the fix restored
  (`git apply …/fix.patch` EXIT 0, rebuild EXIT 0): ctest EXIT 0 (`test-7-restored.log`;
  also `test-2-green.log` EXIT 0).
- **Deterministic: no wall-clock timing, sleeps or races.** The test drives the dialog's own
  combo boxes (`exportChannelsCombo`, `exportFileFormatCombo`) via `setCurrentIndex`, whose
  `currentIndexChanged` signals run the handlers synchronously, and asserts the widget and
  `exportSettings()` state immediately. No `QTest::qWait`, no timers; the only wait-shaped
  call is `qWaitForWindowExposed` for the screenshot-capable shown dialog, which polls event
  exposure, not a duration. The 5.1 master is set synchronously through
  `mixer.channel_format` and restored to stereo at the end of the slot.
- **Fix at the cause, complete across callers and siblings.** The cause was that only the
  channel-mode handler maintained loudness availability while the file-format handler also
  determines the effective (surround vs stereo) export. Both handlers now call the single
  helper `updateLoudnessReportAvailability()` (`src/gui/modals/ExportProjectDialog.cpp:386`),
  so every path that moves either combo — direct user changes and `showPresetSettings()`
  preset application (`:473`, format first, channels second) — converges on the same state.
  `exportSettings()` was checked and needed no change: it already reads the channels combo
  only for WAV (`:424-429`) and the checkbox state, which the helper now keeps consistent
  with the effective export. `surroundexport::refusal()` remains the safety net at Start.
- **No collateral damage.** The change is confined to widget enabled/checked state inside
  the export dialog: no project or saved-data format changes, no new limits or checks, no
  control commands, no audio-thread code. The whole `ExportProjectDialog` /
  `ExportQualityControls` ctest family passes (EXIT 0, `test-5-family.log`), including the
  preset round-trip, render and silent-report slots. A deliberately unticked loudness
  report stays unticked when switching back from Surround, exactly as the pre-existing
  channel-switch path behaved.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The
  defect was reproduced on this branch before the fix (RED ctest EXIT 8 at
  `tests/src/gui/ExportProjectDialogPresetTest.cpp:482`), so it was neither already fixed
  nor a false positive.

## Other findings (continued)

- In the screenshot captured immediately after switching the format to FLAC, the old
  "Channels" row is still painted (and the compression-level row is not visible). Looking at
  `onFileFormatChanged()` (`src/gui/modals/ExportProjectDialog.cpp:326-332` region):
  `takeRow(1)` deletes the layout items but nothing hides the removed row's widgets, so they
  keep their last geometry. This behaviour is pre-existing and untouched by this diff; I did
  not verify it interactively or fix it here, as it is outside this finding.

FALSE-POSITIVE

# cluster new-p23-94: "Export dialog never sets a default sample rate"

The finding says the constructor never sets a default for the sample-rate combo, "so it stays
at the first supported rate instead of 44100 Hz". The first supported rate *is* 44100 Hz, so
the described defect cannot occur: opening the export dialog with no applied preset already
selects 44100 Hz, by two independent routes.

## Evidence in the code

1. `include/AudioEngine.h:87`

```cpp
constexpr auto SUPPORTED_SAMPLERATES = std::array{44100, 48000, 88200, 96000, 192000};
```

   44100 is element 0. `git log -L87,87:include/AudioEngine.h` shows the table was introduced
   in upstream `1d5f2c0050` ("Add ability to change sample rate in the settings menu (#7719)")
   with 44100 first, so the row's first entry has always been 44100 - there was never a build
   of this branch where "the first supported rate" was something else.

2. `src/gui/modals/ExportProjectDialog.cpp:112-116` fills the rate row in that order:

```cpp
for (const auto& sampleRate : SUPPORTED_SAMPLERATES)
{
    const auto str = tr("%1 %2").arg(QString::number(sampleRate), "Hz");
    m_sampleRateComboBox->addItem(str, sampleRate);
}
```

   Unlike the file-format row, which is deliberately cleared to "no item" because its default
   comes from the destination's extension (`ExportProjectDialog.cpp:248`,
   `m_fileFormatComboBox->setCurrentIndex(-1);`), the rate row is never cleared, so the first
   item added becomes the current one (index 0, data 44100).

3. `src/gui/modals/ExportProjectDialog.cpp:424-425` is the second route:

```cpp
const int rateIndex = m_sampleRateComboBox->findData(settings.value(QStringLiteral("sample_rate")).toInt());
if (rateIndex >= 0) { m_sampleRateComboBox->setCurrentIndex(rateIndex); }
```

   `rebuildPresetList()` feeds this from `export.preset_list`. With nothing applied,
   `src/core/ControlCommandsExportPresets.cpp:99-107` reports
   `ControlExportPresetSettings::effective()`, i.e. a default `ControlExportPreset`, whose
   `sampleRate = 44100` (`include/ControlExportPresetSupport.h:80`). So even a reordered
   `SUPPORTED_SAMPLERATES` would leave the dialog on 44100 while no preset is applied, and if
   the registry could not answer (`listed.ok` false, no `showPresetSettings` call) the row's
   own order still yields 44100.

The proposed fix, `m_sampleRateComboBox->setCurrentIndex(std::max(0,
m_sampleRateComboBox->findData(44100)))`, would be a no-op: `findData(44100)` is 0 and the row
is already there. Adding it would change no behaviour and no output.

## Test: the contract, and proof that the test is not vacuous

`tests/src/gui/ExportProjectDialogPresetTest.cpp`, slot `aDefaultSampleRateIs44100Hz()`: clears
the applied preset (`export.preset_apply` with no name), opens the dialog, and asserts both the
rate row's data and `exportSettings().getSampleRate()` are 44100. It passes on the shipped tree -
which is the falsification: the finding's "when" (open with no applied preset) produces 44100,
not the first-entry-is-something-else behaviour it describes.

So the assertion cannot be a `QVERIFY(true)`-style tautology, I ran a negative control: a
two-hunk injection that makes the dialog behave as the finding describes ("no default of its
own": `m_sampleRateComboBox->setCurrentIndex(1);` after the defaults block and the rate line of
`showPresetSettings()` disabled). With that injection the test fails (`Actual 48000`,
`Expected 44100`, exit 1); with the injection reverted it passes (exit 0). The injection was
reverted with `git checkout -- src/gui/modals/ExportProjectDialog.cpp` and never committed, so
the product code is byte-for-byte the branch's.

Test matrix (step 3 of the procedure):

| Path | What it does | Result |
|---|---|---|
| normal: no applied preset | row order 44100 + effective preset settings 44100 | `aDefaultSampleRateIs44100Hz` PASS (log 4) |
| reconfiguration: preset applied | `showPresetSettings()` moves the row to the preset's rate | `aPresetSavedFromTheDialogReopensSelectsAndRendersAtItsSettings` PASS, WAV header 48000 (log 5) |
| failure: `export.preset_list` not ok | no `showPresetSettings`; row keeps its own order | read from `ExportProjectDialog.cpp:389-410` (`if (listed.ok)` guards the call); not driven by a test (the registry is ready in the suite) |
| exhaustion / limits | fixed 5-entry table, nothing to exhaust | not applicable |
| audio thread | no audio-path file is touched; the dialog is GUI-thread only | no change to review |
| platforms | test uses `QComboBox::currentData` and `QCOMPARE(int, int)` only | no Qt-6-only call added |

## Commands, with the exit codes they returned

All output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-94.r1/logs/`
(`build-*.log`, `test-*.log`, `feature-check-1.log`, and `commands.txt`).

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ExportProjectDialogPresetTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R ExportProjectDialogPresetTest --output-on-failure` | 0 | `test-1.log` |
| 3 | `cd build/tests && ./ExportProjectDialogPresetTest aDefaultSampleRateIs44100Hz` | 0 | `test-2-default-rate.log` |
| 4 | same build command, negative control injected | 0 | `build-2-negative-control.log` |
| 5 | same single-slot run, negative control injected | **1** (`Actual 48000`, `Expected 44100`) | `test-3-negative-control.log` |
| 6 | `git checkout -- src/gui/modals/ExportProjectDialog.cpp` | 0 | - |
| 7 | same build command, restored | 0 | `build-3-restored.log` |
| 8 | same single-slot run, restored | 0 | `test-4-restored.log` |
| 9 | `cd build/tests && ctest -R ExportProjectDialogPresetTest --output-on-failure` | 0 | `test-5-suite.log` |
| 10 | `python3 .../qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8 rows PASS) | `feature-check-1.log` |

The negative-control log (5) is the only non-zero exit, and it is expected: it is the run where
the dialog was made to hold 48000 Hz. Nothing in this commit changes product behaviour.

## What changed

- `tests/src/gui/ExportProjectDialogPresetTest.cpp`: the `aDefaultSampleRateIs44100Hz()` slot
  above. It pins the contract the finding names, including the fact that the rate row is filled
  from `SUPPORTED_SAMPLERATES` in order - a reordered table would move the default of a dialog
  that has no explicit one, and this test would then fail.
- This report.

No product file changed, so there is nothing to register in `tests/fork-sources.txt` or
`tests/upstream-modifications.txt`; the test file was already registered and in
`tests/fork-sources.txt` (gate `fork-sources` PASS).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** There is no product change to revert: the verdict is FALSE-POSITIVE. The test I
  added therefore passes on the branch as it stands (logs 2, 3, 8: exit 0) - that is the
  evidence, not a claim that it catches a shipped defect. To show the assertion is not vacuous
  I did the reverse move the procedure asks for in step 4b: I injected the behaviour the finding
  describes, rebuilt, and the test failed with `Actual 48000, Expected 44100` (log 5, exit 1);
  reverting the injection restored exit 0 (logs 7, 8).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It constructs the
  dialog, reads two values, and asserts them. The preset state is set explicitly by the slot
  itself (`export.preset_apply` with no name) instead of relying on the order Qt happens to run
  the slots in, so it does not depend on the other tests.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix was needed.
  The two ways the rate can be set are the row order (`ExportProjectDialog.cpp:112-116`) and
  `showPresetSettings()` (`:424-425`); both were read, and both give 44100 with no preset
  applied. The `Mode::ExportTracks` constructor path is the same constructor (only
  `fillChannelModes()` branches on the mode), so it opens on the same rate. `export.preset_add`
  saves `m_sampleRateComboBox->currentData()` (`:483`), i.e. the same value the row shows.
- **No collateral damage.** Nothing in `src/`, `include/` or `plugins/` changed: projects, saved
  presets and renders behave exactly as before. No limit or check was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.**
  `include/AudioEngine.h:87` (44100 is `SUPPORTED_SAMPLERATES[0]`),
  `src/gui/modals/ExportProjectDialog.cpp:112-116` (row filled in that order, never reset),
  `:424-425` with `include/ControlExportPresetSupport.h:80` (the preset path also lands on
  44100), and the run in `test-2-default-rate.log`/`test-4-restored.log` (exit 0).

## Other findings

- The picker's first entry promises `Default Settings (44100 Hz, 16-bit, joint stereo)`
  (`src/gui/modals/ExportProjectDialog.cpp:394`) while the dialog's own defaults are 44100 Hz,
  24-bit integer, stereo (`:59-60`, applied at `:257-259`). The rate in that label is right;
  the depth and stereo mode in it are not what "Default Settings" selects. Out of scope for
  this cluster (not the sample rate), and changing it would move user-visible behaviour.
- `onFileFormatChanged()` (`:281-321`) switches the page on the combo index, which is the row
  position, while `exportFormat()` reads the item's data. They agree today because the combo is
  filled from `ProjectRenderer::fileEncodeDevices` in order; worth knowing if that list ever
  gains an unavailable device filter that reorders it.

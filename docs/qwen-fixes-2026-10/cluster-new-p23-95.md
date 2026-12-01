FALSE-POSITIVE

# Cluster new-p23-95 - the export dialog's "Default Settings" entry says 16-bit while "the dialog defaults to 24-bit"

## Verdict

Not a user-visible defect. The entry's text is a hardcoded string
(`src/gui/modals/ExportProjectDialog.cpp:394`), but the 24-bit value it is compared with is only the
Bit depth row's INITIAL index (`:257-259`, from `defaultBitDepth` at `:59`). The same constructor
ends by asking `export.preset_list` for the settings in force and moving the rate/depth/stereo rows
onto the answer (`:272` `rebuildPresetList();` -> `:407` `showPresetSettings(...)`, whose bit-depth
branch is `:427-432` and stereo branch `:434-439`). In every running app that query answers, and
with no preset applied it returns the render path's own defaults - 44100 Hz, 16-bit, joint stereo -
which is exactly what the entry says. So the entry and the Bit depth combo read the same value.

Measured on this branch, in the state a running app has (`ControlRegistry::setReady(true)`, which
`src/core/main.cpp:1917` performs unconditionally before the event loop starts):

    PROBE answered-run rows: bit depth 0, stereo 2, entry 'Default Settings (44100 Hz, 16-bit, joint stereo)' (index 0, count 2)

(`logs/test-9-probe.log`, EXIT=0; `0` = `OutputSettings::BitDepth::Depth16Bit`, `2` =
`OutputSettings::StereoMode::JointStereo`). `logs/export-dialog-answered-run.png` (sha256
`ff6e93f153d80f2db2539238b7ca6a5c1dff7d09b75f5f389fe147f710a78d08`) is that dialog as rendered by
the unchanged product: `Render preset: Default Settings (44100 Hz, 16-bit, joint stereo)` beside
`Sampling rate: 44100 Hz` and `Bit depth: 16 Bit integer`.

## Evidence, file:line (branch tip; no product file is changed by this report)

| Claim | Evidence |
|---|---|
| The entry is a hardcoded string | `src/gui/modals/ExportProjectDialog.cpp:394` - `m_presetComboBox->addItem(tr("Default Settings (44100 Hz, 16-bit, joint stereo)"), QString());` |
| 24-bit / stereo are only the rows' initial values | `:59` `defaultBitDepth = Depth24Bit`, `:60` `defaultStereoMode = Stereo`, applied at `:257-259` |
| The constructor then asks for the settings in force | `:270-272` - the preset picker's comment and `rebuildPresetList();` is the last construction step |
| The answer moves the rows | `:391` invokes `export.preset_list`; `:407` `showPresetSettings(listed.result.value("settings").toObject())`; bit depth `:427-432`, stereo mode `:434-439` |
| With no preset applied the answer is 44100 / 16-bit / joint stereo | `src/core/ControlCommandsExportPresets.cpp:99-107` (`activeSettingsJson` -> `ControlExportPresetSettings::effective()`); `src/core/ControlExportPresetSupport.cpp:402-405` (`effective()` = a default `ControlExportPreset` when none is applied); `include/ControlExportPresetSupport.h:79-81` (`44100`, `Depth16Bit`, `JointStereo`) |
| The query answers in every running app | `src/core/main.cpp:1917` `ControlRegistry::setReady( true );` - "Unconditional: the interface's own actions reach the same registry (Q050-212), and without a socket nothing else would ever open it." |
| The query is gated on that readiness, and it is ready | `src/core/ControlRegistry.cpp:238` (`invoke` -> `dispatch(..., false)`), `:233-236` (`engineAddressable(false)` -> `isEngineReady()`), `:175-178` (`s_ready && Engine::getSong() && Engine::mixer()`), gate `:261-269` |
| The dialog is built when the user exports, after startup | `src/gui/MainWindow.cpp:2028` `ExportProjectDialog epd(exportFileName, ...)` inside the export action |

The only state in which the rows stay at 24-bit/stereo while the entry says 16-bit is the window
before `setReady(true)` runs. The dialog cannot be reached there: it is constructed by the user's
export action (`MainWindow.cpp:2028`), which needs the event loop that starts at `main.cpp:1926`,
after readiness. In that pre-ready state `rebuildPresetList`'s own failure path also disables Save
Preset (`:409`), so the picker is inert.

## Commands and results (logs in the run's `logs/` folder)

| Step | Command | EXIT / result |
|---|---|---|
| build (probe slot, unchanged product) | `cmake --build build --target ExportProjectDialogPresetTest -j4 > logs/build-9-probe.log` | BUILD_EXIT=0 |
| measure the answered state + screenshot | `cd build/tests && ZENE_EXPORT_DIALOG_SHOT=logs/export-dialog-answered-run.png ./ExportProjectDialogPresetTest > logs/test-9-probe.log` | EXIT=0, 6 slots passed; PROBE line quoted above; PNG 497x543, sha256 `ff6e93f1...a78d08` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log` | EXIT=0, all eight rows PASS (table below) |
| untouched suite on the reverted tree | `cd build/tests && ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > logs/test-10-pristine.log` | EXIT=0, 1/1 passed; build `logs/build-10-pristine.log` BUILD_EXIT=0 |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-95` | result in `logs/submit-check-1.log` (run after this report was committed) |
| tree state | `git status --short` after the reverts | only this report is added (`?? docs/qwen-fixes-2026-10/cluster-new-p23-95.md`); product and test files are pristine |

## Withdrawn candidate fix (recorded, not committed)

I first took the finding at face value and built a candidate fix: a regression that injects the
pre-ready state with the existing seam `ControlRegistry::setReady(false)` and a change that derives
the entry's text from the rows instead of restating it. That candidate went RED then GREEN and
passed 4b and the gates:

- RED: `logs/test-2-red.log` EXIT=8 - `'problem.isEmpty()' returned FALSE. (Default Settings
  (44100 Hz, 16-bit, joint stereo))` after the test pinned the rows at 24-bit/stereo;
- GREEN: `logs/test-3-green.log` EXIT=0; family 5/5 `logs/test-4-family.log` EXIT=0;
- 4b: product diff reversed (`logs/test-6-red.log` GIT_DIFF_EXIT=0, GIT_APPLY_REVERSE_EXIT=0),
  `logs/test-6-red-run.log` TEST_EXIT=8; restored, `logs/test-7-green-run.log` TEST_EXIT=0;
- gates: `logs/gates-1.log` EXIT=0, all eight PASS.

Measuring the answered state afterwards showed the disagreement only exists before readiness, i.e.
where no user can open the dialog, so the candidate proves nothing about the reported behaviour. It
was reversed in full: `logs/revert.log` records `REVERT_PRODUCT_EXIT=0` (the product patch reversed
by `git apply -R logs/fix.patch`) and `RESTORE_TEST_EXIT=0` (the test file restored from
`git show HEAD:...`). `logs/export-dialog-default-settings.png` is the withdrawn candidate's
screenshot and is NOT evidence for this verdict; `logs/export-dialog-answered-run.png` is.

## Gate table

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - EXIT=0 (`logs/gates-2.log`,
base `34b5e30a2`, 1 changed file = this report):

| gate | result |
|---|---|
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS - no new item in your files |
| file-length | PASS - no new item in your files |

The same gates passed on the withdrawn candidate (`logs/gates-1.log`, EXIT=0, 2 changed files), which
is why the reverted tree's PASS is not an artefact of the candidate's files being gone.

## Self-check

- **This is a claim-only closure (FALSE-POSITIVE), so no regression test is committed.** The
  ASK "each new test FAILS with your product change reverted and PASSES with it" does not apply:
  nothing product-side changed (`git status --short` shows only this report; `git diff` is empty).
  The verdict rests on the measurement above and the file:line chain; independent QA can re-run the
  probe by building `ExportProjectDialogPresetTest` and reading its `PROBE` line, or simply open
  File > Export in a running build.
- **Deterministic evidence.** The probe constructs the real dialog with the real registry ready
  (`initTestCase` calls `ControlRegistry::setReady(true)`, the same call `main.cpp:1917` makes); no
  sleep, timer, event loop or wall-clock is involved, and the values are read synchronously from
  the widgets in the same call. The screenshot is `QWidget::grab()` of that dialog.
- **At the cause / complete.** There is no cause to fix: the text and the combo agree in every state
  a user can reach. The check covers the mechanism the finding names - `defaultBitDepth` is
  superseded by `showPresetSettings` on the same construction - and the second surface that repeats
  the same numbers (`src/gui/RenderPresetMenu.cpp:157`, a tooltip naming the render path's defaults)
  is consistent with them.
- **No collateral damage.** No product, test, registered list or saved data is touched by this
  report. Project files and the render-preset store are unchanged.
- **Undo, commands, realtime.** Nothing changed: no command, no undo checkpoint, no audio-thread
  code.
- **ALREADY-FIXED / FALSE-POSITIVE item.** The code that shows it: `ExportProjectDialog.cpp:272`
  (the query) and `:407`/`:427-439` (the rows move onto the answer), `ControlExportPresetSupport.h:79-81`
  + `ControlExportPresetSupport.cpp:402-405` (the answer with no preset applied is 44100/16/joint),
  `main.cpp:1917` (readiness is unconditional), `MainWindow.cpp:2028` (the dialog is built after
  startup). Measured: `logs/test-9-probe.log` (`bit depth 0`, `stereo 2`, entry `16-bit, joint
  stereo`).
- **Why the finding read as real.** `defaultBitDepth`/`defaultStereoMode` are the dialog's own
  defaults and the label was written for the render path's defaults; a reader of `:59-60` and `:394`
  alone sees a disagreement that the run at `:407` removes. Recorded so the next patrol does not
  re-file it: the entry's text is correct in the shipped state, and only the pre-ready window (where
  the dialog is unreachable) shows 24-bit beside it.
- **Portability.** No code changed, so the Qt 5.15/MSVC/macOS question does not arise.
- **Gates.** `logs/gates-2.log`: EXIT=0, all eight rows PASS (table above), base `34b5e30a2`, one
  changed file. The untouched export-dialog suite also passes on this tree
  (`logs/test-10-pristine.log`, EXIT=0, 1/1).
- **submit_check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-95`
  - its output and exit code are in `logs/submit-check-1.log`, and every ASK item above answers its
  list (claim-only closure for a FALSE-POSITIVE, measured probe, code chain, no product change).

## Other findings

- The entry's text duplicates the render path's defaults (`ControlExportPreset`'s 44100/16/joint
  stereo) instead of deriving them, and `src/gui/RenderPresetMenu.cpp:157`'s tooltip carries the
  same sentence. They agree today; if the CLI defaults ever change, both would go stale. Not
  changed here: it is a robustness matter with no user-visible defect, and the brief forbids
  widening a fix beyond the reported behaviour.
- The preset query moves the dialog's own defaults (24-bit / stereo) onto the render path's settings
  at open (`ExportProjectDialog.cpp:407`). That is the render-preset feature's design
  (`:405-406`), but it means `defaultBitDepth`/`defaultStereoMode` never reach a user: the dialog
  always opens on the render path's settings. Worth knowing when reading this file.

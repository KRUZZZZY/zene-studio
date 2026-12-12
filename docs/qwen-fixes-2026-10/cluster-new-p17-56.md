FALSE-POSITIVE

# Cluster new-p17-56 — a silent render hides the requested loudness report

Finding: `src/gui/modals/ExportProjectDialog.cpp`, `onRenderFinished()` — "If a report was
requested but the render is silent and produces no report text, the dialog takes the same path as
'no report requested' and closes without telling the user why no report appeared."

The premise — that a silent render with the report requested produces no report text — is false on
this branch. Since the loudness report was introduced it has produced a full report for silence,
with every measurement at the meter's `-inf` sentinel and the verdict
`NOT MEASURED (no measurable signal)`, so `onRenderFinished()` takes the report path and keeps the
dialog open. A real silent render driven through the dialog's own Start button shows that report;
no product code was changed.

## Evidence (read and run this session)

Code, in the order the report flows:

* `src/core/LoudnessReport.cpp:180-204` — `reportText()` is unconditional: it always builds the
  header, `file`, `sample_rate`, `channels`, the four measurement fields, `target`, `deviation_lu`,
  `streaming_reference` and `verdict`, and returns them. There is no early return for an
  unmeasured/silent report. `verdictName()` at `:155-162` is what spells silence as
  `NOT MEASURED (no measurable signal)` (`:157`).
* `src/core/ProjectRenderer.cpp:361-368` — after a render whose file was written,
  `reportLoudness()` runs whenever the report was requested (`m_loudnessReport` is non-null). The
  only branch that skips it is `m_abort || writeFailed`, and that path removes the file and is
  reported as a failed export (the `hasWriteError()` branch below), not as silence.
* `src/core/ProjectRenderer.cpp:401-424` — `reportLoudness()` takes `reportText()` (`:403`) and
  emits `loudnessReportReady(report)` (`:424`). Nothing filters a silent report.
* `src/core/RenderManager.cpp:244-251` — copies that text into `m_loudnessReportText`.
  `include/RenderManager.h:93-99` documents the text as empty only "when the render asked for none
  (OutputSettings::loudnessReport())".
* `src/gui/modals/ExportProjectDialog.cpp:569-576` — the empty branch. It is the **no report was
  requested** path: with the report requested the text is non-empty (above), so control falls
  through to `:580-596`, which sets the label text (`:590`), shows it (`:591`), disables Start,
  relabels Cancel to Close and retitles the dialog.
* Intended contract, stated and tested before this session: `docs/LUFS-WIRING.md:116-119` ("The
  silent render's sidecar reads `integrated_lufs = -inf`, … `verdict = NOT MEASURED (no measurable
  signal)`"), and `tests/src/core/LoudnessReportTest.cpp:214-235`
  (`silenceReportsTheSentinelAndNoVerdict`, which asserts the non-empty report text at `:225-234`).
* History: `git show e9cbe4e41b:src/core/LoudnessReport.cpp` — the commit that introduced the
  report already had this unconditional `reportText()`. The finding quoted the comment at
  `src/gui/modals/ExportProjectDialog.cpp:572-573` ("or the render was silent and produced none")
  as if it described behaviour; the code under it never receives an empty report for a silent
  render.

Reproduction (new test, no product change):

* `tests/src/gui/ExportProjectDialogPresetTest.cpp`, slot
  `aSilentRenderKeepsTheNotMeasuredReportOnScreen`. It removes the test project's only note (the
  clip stays, so the export has a length and really writes frames), opens the export dialog with
  the loudness checkbox at its default (checked), clicks the dialog's own Start button, and waits
  for either stable outcome: the dialog closes, or the `NOT MEASURED` result label appears.
* On the unmodified tree the dialog stays open and the label shows
  `integrated_lufs … = -inf` and `verdict … = NOT MEASURED (no measurable signal)`;
  the sidecar `dialog-silence.wav.loudness.txt` says the same, and the WAV has frames. Test EXIT=0
  (`test-2.log`, `test-4-restored.log`).
* Negative control (proves the test catches exactly the finding's premise): a temporary edit made
  `LoudnessReport::reportText()` return an empty string when the verdict was not measured — the
  finding's stated premise — rebuilt, and ran the same test. The dialog then closed on the silent
  render and the test failed at `finished.isEmpty()` with "the dialog closed on a silent render, as
  if no loudness report had been requested" (EXIT=8, `test-3-negative-control.log`). The temporary
  edit was reverted with `git checkout -- src/core/LoudnessReport.cpp` (the file is byte-identical
  to HEAD; `git diff` is empty), rebuilt, and the test passed again (EXIT=0).

## Test matrix

| Path | Covered by | Result here |
|---|---|---|
| Normal (audible) render, measured report | `LoudnessReportTest` (the meter/API level: EBU cases, pass/warn, sidecar) in `test-5-family.log`; the dialog's display block is the same `ExportProjectDialog.cpp:580-596` for a measured and a silent report | API pass, 4/4; no dialog-level audible render existed or was added |
| Silent render with the report requested (the finding) | new `aSilentRenderKeepsTheNotMeasuredReportOnScreen` | Pass, EXIT=0 |
| No report requested | `ExportProjectDialog.cpp:569-576` (unchanged product code; the existing preset test renders with the checkbox off) | Not touched, not changed |
| Render whose output cannot be written | `ExportProjectDialog.cpp:557-567` (unchanged); its own test is `ExportWavWriteErrorTest` (not built in this tree) | Not touched |
| Exhaustion / reconfiguration | Not applicable: the report is one string per render, no queue, limit or stored state | — |
| Audio thread | No product change; the passive tap (`ProjectRenderer.cpp:315-321`) is untouched | — |
| Supported platforms | Test uses `QLabel`, `QSignalSpy`, `QTRY_VERIFY_WITH_TIMEOUT` only — Qt 5.15-safe | — |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-56.r1/logs/`.

| # | Command (from the worktree unless stated) | EXIT |
|---|---|---|
| build-1 | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/logs/build-1.log 2>&1` | 0 |
| test-1 | `cd build/tests && ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/logs/test-1.log 2>&1` | 8 (my first assertion compared `"integrated_lufs = -inf"` literally; the report pads the key column, so only that assertion failed) |
| build-2 | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/logs/build-2.log 2>&1` (assertion corrected to `integrated_lufs` + `-inf`) | 0 |
| test-2 | `cd build/tests && ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/logs/test-2.log 2>&1` | 0 |
| negative control | temporary edit in `src/core/LoudnessReport.cpp` (`if (!result.measured) { return QString(); }`) | — |
| build-3 | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/logs/build-3-negative-control.log 2>&1` | 0 |
| test-3 | `cd build/tests && ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/logs/test-3-negative-control.log 2>&1` | 8 |
| restore | `git checkout -- src/core/LoudnessReport.cpp` (`git diff` empty) | 0 |
| build-4 | `cmake --build build --target ExportProjectDialogPresetTest -j4 > …/logs/build-4-restored.log 2>&1` | 0 |
| test-4 | `cd build/tests && ctest -R '^ExportProjectDialogPresetTest$' --output-on-failure > …/logs/test-4-restored.log 2>&1` | 0 |
| build-5 | `cmake --build build --target LoudnessReportTest ExportChannelsTest ExportQualityControlsTest -j4 > …/logs/build-5-family.log 2>&1` | 0 |
| test-5 | `cd build/tests && ctest -R '^(ExportProjectDialogPresetTest\|LoudnessReportTest\|ExportChannelsTest\|ExportQualityControlsTest)$' --output-on-failure > …/logs/test-5-family.log 2>&1` | 0 (4/4) |
| gates-1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-56 > …/logs/gates-1.log 2>&1` | 0 (8 PASS, `RESULT: PASS`) |

The test's final form passes on the unmodified tree (`test-2.log`, `test-4-restored.log`); nothing
in `src/` or `include/` was changed in this cluster.

## Files changed

* `tests/src/gui/ExportProjectDialogPresetTest.cpp` — new slot
  `aSilentRenderKeepsTheNotMeasuredReportOnScreen`, two small helpers, and `initTestCase` now keeps
  the clip/note ids it adds (so the slot can make the project silent and restore it). The file is
  already registered in `tests/fork-sources.txt`, `tests/all-sources.txt` and
  `tests/CMakeLists.txt`; no registration change was needed.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   There is no product change: the verdict is FALSE-POSITIVE. The test passes on the unmodified
   tree (`test-2.log` EXIT=0, `test-4-restored.log` EXIT=0). To show it is not a test that proves
   nothing, a temporary negative control implemented the finding's premise in
   `LoudnessReport::reportText()` (empty for an unmeasured report): the test then failed exactly at
   "the dialog closed on a silent render" (`test-3-negative-control.log` EXIT=8). The temporary
   edit was reverted byte-for-byte (`git diff` empty), rebuilt (EXIT=0) and the test passed again
   (EXIT=0).

2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values).** No sleep, no `QTest::qWait`, no clock or random value. The clip and note ids are
   injected by `initTestCase`; the export is the existing offline `ProjectRenderer` (its own render
   thread, joined by `RenderManager` before `finished()`), and the test waits on stable states:
   `QSignalSpy` on `QDialog::finished` and the presence of the `NOT MEASURED` label, polled with
   `QTRY_VERIFY_WITH_TIMEOUT` (a deadline, not a timing dependency — both outcomes are terminal).
   It also asserts the WAV has frames, so a zero-frame no-op cannot pass it.

3. **The fix is at the cause and complete: every caller and sibling checked.**
   No product change was needed. I checked the whole chain and the siblings: `loudnessReportText()`
   has exactly one reader, `ExportProjectDialog.cpp:569` (plus its definition/setter in
   `RenderManager.h:96` and `RenderManager.cpp:247`); `reportText()` is called by
   `ProjectRenderer::reportLoudness()` (`ProjectRenderer.cpp:403`), by `writeSidecar()`
   (`LoudnessReport.cpp:226`) and by tests — all of them show or write the same non-empty text.
   `onRenderFinished()` has one sibling branch (the write-failure branch at `:557-567`), which is
   unchanged and still explains its own failure.

4. **No collateral damage.** No product file changed; old projects and saved data are untouched.
   The four export/loudness tests built here all pass (`test-5-family.log`, 4/4, EXIT=0), including
   `LoudnessReportTest::silenceReportsTheSentinelAndNoVerdict` and the dialog's real-render preset
   test. The only added checks are in a test file; no product limit or rejection was added.

5. **FALSE-POSITIVE evidence.** `src/core/LoudnessReport.cpp:180-204` (report text always built,
   silence included), `src/core/ProjectRenderer.cpp:361-368` and `:401-424` (written and emitted for
   every finished render), `src/gui/modals/ExportProjectDialog.cpp:569-576` (empty branch is the
   no-report path) and `:580-596` (the report is shown), `include/RenderManager.h:93-99` (empty only
   when none requested), plus the pre-existing contract in `docs/LUFS-WIRING.md:116-119` and
   `tests/src/core/LoudnessReportTest.cpp:214-235`, and the introducing commit
   `e9cbe4e41b:src/core/LoudnessReport.cpp` (unconditional from day one).

## Other findings

* `src/gui/modals/ExportProjectDialog.cpp:572-573` — the comment "No report was asked for (or the
  render was silent and produced none)" is wrong about the silent half and is what this finding
  repeated. It is a comment only; changing it would be a `src/gui` product change with no behaviour
  to fix, so it is left for a documentation pass (not changed here).

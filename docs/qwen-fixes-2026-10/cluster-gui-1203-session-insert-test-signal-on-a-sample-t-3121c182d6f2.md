ALREADY-FIXED

# Cluster gui-1203-session-insert-test-signal-on-a-sample-t-3121c182d6f2 - the translucent column body that faded narrow tone peaks is not on this branch

## Verdict: already fixed. The code the finding blames (`MinOutlinedSpan`, `src/gui/SampleThumbnail.cpp:38`) is not in this
branch at all, and every column this branch draws keeps the pen's full-strength ink, so a narrow peak cannot be faded
here. The revision that failed the sweep is the train's _attempt_ ref, and the same repository already carries the fix
Luna names: `MinOutlinedSpan` raised from 4 to 12 by the train repair.

The finding says "At the failed revision, MinOutlinedSpan was 4 ... The current tree raises this threshold to 12 at the
same line." Both halves are in the repository, and neither half is on this branch:

| Revision | `src/gui/SampleThumbnail.cpp` lines 33-40 | How it got there |
|---|---|---|
| this branch's base `8e48d6bd35` (the tip of `050/m0-train-62`, i.e. `bugs/qwen-gui-1203-…` before this report) | `namespace {`, `MaxSampleThumbnailCacheSize`, `AggregationPerZoomStep = 10`, `}`, blank, **`namespace lmms::gui {`** - no outline code | base of this branch |
| `050/m0-train-62-attempt-1796296175` (the failed revision) | `BodyInkShare = 0.45` (line 37), **`constexpr int MinOutlinedSpan = 4;` (line 38)** | `fdde7245d2` merged into the attempt |
| `050/m0-train-63` (the train's current tip) | `BodyInkShare = 0.45` (line 37), **`constexpr int MinOutlinedSpan = 12;` (line 38)** | train repair `937e79e8d4`, cherry-picked as `56899963eb` (`Repair-Id: repair-1796321218637617146`) |

Everything below is from this session's tool output, logged in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-insert-test-signal-on-a-sample-t-3121c182d6f2.r1/logs`.

## Evidence 1 - the blamed symbol is absent from this branch

* fff `multi_grep` over the whole worktree for `MinOutlinedSpan`, `BodyInkShare`, `envelopeOutline`, `drawPeakColumn`:
  **0 matches** (also 0 in `include/`).
* `git show HEAD:src/gui/SampleThumbnail.cpp | sed -n '33,40p'` (`logs/code-evidence.log`, `EXIT=0`): line 38 is
  `namespace lmms::gui {`; the whole anonymous namespace holds only `MaxSampleThumbnailCacheSize` and
  `AggregationPerZoomStep`.
* `git log -S MinOutlinedSpan --all --oneline` (`logs/code-evidence.log`, `EXIT=0`) names seven commits:
  `fdde7245d2` (the gui-1201 fix that introduced the outlined column) and six train repairs
  (`937e79e8d4`, `ad9e74d973`, `13fc5b3bd9`, `e468892c77`, `85a75ee582`, `56899963eb`). None of them is in this branch:
  `git merge-base --is-ancestor fdde7245d2 HEAD` -> **EXIT=1** (`logs/code-evidence.log`).
* `git show 050/m0-train-62-attempt-1796296175:src/gui/SampleThumbnail.cpp | sed -n '33,40p'` shows
  `MinOutlinedSpan = 4` at exactly line 38, the line the finding names; `050/m0-train-63` shows `12`
  (`logs/code-evidence.log`, `EXIT=0` for both).

So the failure belongs to the attempt tree (the revision that carried `fdde7245d2`), and the repair that answers it is
already in the repository. This branch predates the outlined-body rendering, which is the stronger form of the same
outcome: no column body is attenuated at all.

## Evidence 2 - this branch's draw path has no attenuation to make a peak faint

* `src/gui/SampleThumbnail.cpp:186` is the only place a column is painted:
  `painter.drawLine(x, yMin, x, yMax);` - one line per column, from the column's own minimum to its maximum.
* The ink is the caller's pen, set once: `src/gui/clips/SampleClipView.cpp:629` `p.setPen(clipColor);` (the clip's
  colour, full alpha). `SampleThumbnail::visualize` saves the painter at `:126`, sets only the antialiasing hint at
  `:127`, and restores at `:190`.
* fff `multi_grep` for `setPen`, `setAlpha`, `alphaF`, `setOpacity` inside `src/gui/SampleThumbnail.cpp`: **0 matches**.
  The file never changes the pen, its colour or its alpha, so a narrow peak (a short column) and a tall one get exactly
  the same ink. `include/SampleThumbnail.h:82` is the last field of `VisualizeParameters` (`gainAt`); there is no
  `envelopeOutline` flag on this branch.

## Evidence 3 - measured on this branch: the tone's face carries its waveform at full ink

`ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` is the existing pin for this drawing (added by
gui-1129, `tests/src/gui/ClipWaveformEditTest.cpp:643`). It runs `sample.generate` with the menu's own defaults
(position 0, length 192, kind tone, 440 Hz, amplitude 0.8), finds the real `SampleClipView`, renders it, and measures the
rows of the band around the clip's centre column; then it sets `clip.set_gain` to -24 dB and measures again.

* Unmodified branch (`logs/test-1.log`, `EXIT=0`):
  `gui-1129: the centre column measures 11 px at unity and 0 px at -24 dB in a 160x31 view` -> `PASS`.
  An 11 px half-height is a 22 px band in a 31 px clip: the tone's waveform is drawn, at the pen's own ink.
* `ctest -R '^ClipWaveformEditTest$'` from `build/tests` (`logs/test-2.log`) and again after the negative control was
  reverted (`logs/test-final.log`): **CTEST_EXIT=0** both times (1/1 test passed).
* Negative control, run this session so the measurement cannot pass vacuously: I temporarily made
  `visualize` receive `sampleEnd = 0` (it returns early, drawing nothing), saved the patch as
  `logs/negative-control.patch`, rebuilt, and ran the same test (`logs/build-negative-control.log` `EXIT=0`,
  `logs/test-negative-control.log`): `the centre column measures 13 px at unity and 13 px at -24 dB ... the drawn band
  is not the clip's samples`, `FAIL!`, **CTEST_EXIT=8**. Then `git apply -R logs/negative-control.patch`
  (`logs/restore.log`, **RESTORE_EXIT=0**, `git status --short` empty), rebuilt (`logs/build-final.log`, `EXIT=0`) and
  reran: **CTEST_EXIT=0**. The band measurement therefore follows what the clip paints.

A constant 440 Hz tone at the generator's 0.8 amplitude (`src/core/ControlCommandsSample.cpp:85`) fills every drawn
column, so its face is a solid band - that is the tone's own waveform, and the measurement above shows it is the audio,
not a blank face. That half of the symptom is the one two earlier reports closed as intended
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.md`,
`docs/qwen-fixes-2026-10/cluster-gui-1201-session-insert-test-signal-on-a-sample-t-e7d694fc07a6.md`, both
FALSE-POSITIVE). The new-and-real half - a 45 %-alpha column body that fades narrow peaks - is the gui-1201 outline's
regression, and it is fixed by the repair row above.

## Test matrix

| Path | How it is covered | Result |
|---|---|---|
| Normal: the generated tone clip on a sample track | `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` renders the real `SampleClipView` and measures the band | 11 px half-height at unity, `PASS`, ctest 0 |
| Reconfiguration: clip gain | the same slot sets `clip.set_gain -24 dB` and re-renders | band 11 px -> 0 px |
| Reconfiguration: zoom | the slot sets `arrangement.zoom` 160 px/bar and `arrangement.scroll` 0 before generating, so the clip is a whole bar wide | drawn, no clipping |
| Failure: no waveform painted | negative control above (temporary `sampleEnd = 0`) | `FAIL!`, ctest 8 |
| Exhaustion | no limit added or changed; the generator's own 512 MiB cap (`ControlCommandsSample.cpp:79`) is untouched | unchanged |
| Audio thread | no product code changed; the draw is interface-thread `paintEvent` work | nothing added |
| Platforms (Qt 5.15 / MSVC / macOS) | nothing added; the cited test uses `QImage`, `QPainter`, `QWidget::render`, QtTest only | not run on those platforms |

## Commands and exit codes

All commands ran in the worktree (or `build/tests`) and wrote their output to the log folder above.

| Command | Exit |
|---|---|
| `cmake --build build --target ClipWaveformEditTest -j4` (`logs/build-1.log`) | 0 |
| `QT_QPA_PLATFORM=offscreen ./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform` from `build/tests` (`logs/test-1.log`) | 0 |
| `ctest -R '^ClipWaveformEditTest$' --output-on-failure` from `build/tests` (`logs/test-2.log`) | 0 |
| negative control: `git diff -- src/gui/clips/SampleClipView.cpp > logs/negative-control.patch` | 0 |
| `cmake --build build --target ClipWaveformEditTest -j4` with the control in place (`logs/build-negative-control.log`) | 0 |
| `ctest -R '^ClipWaveformEditTest$' --output-on-failure` with the control in place (`logs/test-negative-control.log`) | **8** |
| `git apply -R logs/negative-control.patch` (`logs/restore.log`) | 0 |
| `cmake --build build --target ClipWaveformEditTest -j4` restored (`logs/build-final.log`) | 0 |
| `ctest -R '^ClipWaveformEditTest$' --output-on-failure` restored (`logs/test-final.log`) | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`logs/gates-1.log`) | 0 |
| code evidence script (`git log -S`, `merge-base --is-ancestor`, three `git show … | sed -n`) (`logs/code-evidence.log`) | 0 |

No command was piped when its exit code is reported; each redirected its output to its log and printed the status
afterwards.

## What was not changed

`git diff --stat <base>..HEAD` is this report file only. No product file, no test, no command, no schema, no
registration list, no snapshot, no undo step: a claim-only closure. `tools/mcp-zene-control/zene_control/commands_snapshot.json`
cannot move, and nothing new can run on the audio thread.

## Self-check

**ASK - The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no
product change - the verdict is ALREADY-FIXED, and the tree that has the defect is not this one. The equivalent control
was run anyway, on the existing pin `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform`: with the waveform
draw temporarily neutralised it exits **8** (`logs/test-negative-control.log`, 13 px at unity, 13 px at -24 dB) and with
the tree as committed it exits **0** (`logs/test-final.log`, 11 px at unity, 0 px at -24 dB). So the test measures the
drawn waveform and is not vacuous.

**ASK - The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No sleeps and no timers. The slot clears the project, adds a sample track, sets `arrangement.zoom` 160 px/bar and
`arrangement.scroll` 0 through the registry, generates the clip through `sample.generate` with explicit values
(position 0, length 192, tone 440 Hz, amplitude 0.8), calls `QCoreApplication::processEvents()` once so the queued
`createClipView` connection runs, then renders synchronously with `QWidget::render` after `setNeedsUpdate(true)`. Every
measured value is the model's own (192 ticks at the engine's rate, the clip gain it sets). Two runs this session gave the
same 11 px / 0 px (`logs/test-1.log`, `logs/test-final.log`).

**ASK - The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.** Nothing in the product was changed. The draw path this verdict rests on is shared by every waveform
drawer - `SampleClipView::paintEvent` (`src/gui/clips/SampleClipView.cpp:629`, `:659`), the warped path
(`:831`), take lanes (`src/gui/TakeWaveform.cpp:72`), the sample editor (`src/gui/SampleSelectionView.cpp:74`) and the
automation editor backdrop - and none of them passes an ink the shared draw attenuates, because `SampleThumbnail.cpp`
never touches the pen.

**ASK - No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers that legitimately exceed it.** No product code, no format, no schema, no limit and no gate
changed. The temporary negative-control line was reverse-applied (`RESTORE_EXIT=0`), and `git status --short` is empty
before this report is committed.

**ASK - If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.** `src/gui/SampleThumbnail.cpp:186` draws each column once, in the pen the caller set at
`src/gui/clips/SampleClipView.cpp:629`; the file has no `setPen`/`setAlpha`/`alphaF` (0 matches), and
`include/SampleThumbnail.h:82` has no `envelopeOutline`. `MinOutlinedSpan` does not exist in this branch
(`git merge-base --is-ancestor fdde7245d2 HEAD` -> 1), only in the attempt ref (`= 4`, line 38) and on the train tip
(`= 12`, line 38), and the repair `56899963eb` carries the fix. The measured 11 px / 0 px band (Evidence 3) shows the
tone's face is drawn at the pen's own ink.

## Other findings

* The outlined-column rendering that this finding is about is still absent from this branch, while the train's tip
  carries it with `MinOutlinedSpan = 12`. On that tip a column wider than 12 px is still painted with a 45 %-alpha body
  (`BodyInkShare = 0.45`), so a wide steady-tone band keeps a softer ink there. That is the gui-1201 lane's design and
  the train's repair decision, not this branch's code; nothing was changed here.
* `docs/050-features/Q050-343.md:60` and the matching line in `docs/KNOWN-LIMITATIONS.md` ("a waveform view that shows a
  bake in place") read as "the generated clip draws no waveform", which is what the sweep's wording echoes. The
  arrangement clip does draw it (Evidence 3); only the wording invites the misreading. Not changed here.

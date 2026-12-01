FALSE-POSITIVE

# Cluster gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f - the inserted test tone's clip *is* drawn with its waveform

## Verdict: not a defect. The generated clip paints its waveform; the flip read the tone's solid band as "no waveform"

The finding is the GUI flip check `c-sample-track-insert-test-signal: D-WAV` ("imported clip has no waveform ...
blocker if no waveform"), observed as "The clip at x=581-708, y=277-306 had no visible waveform in consecutive
screenshots". Luna's root cause said the check targets an imported file while the step generates a tone; the doubt was
that the owner expects a visible waveform. Both halves resolve the same way, and neither needs a product change:

* `sample.generate` hands the generated audio to the new clip through the **same** call an import uses -
  `src/core/ControlCommandsSample.cpp:263` builds the buffer and calls `SampleClip::setSampleBuffer`, which stores it
  as the clip's `Sample` (`src/core/SampleClip.cpp:453`).
* `SampleClipView::paintEvent` draws that `Sample` whenever it has frames
  (`src/gui/clips/SampleClipView.cpp:646`), through `SampleThumbnail::visualize`
  (`src/gui/clips/SampleClipView.cpp:659`), which draws one vertical line per pixel column from the buffer's own peaks
  (`src/gui/SampleThumbnail.cpp:108`, `:184-186`).
* Measured on this branch, with the real `build/zene` driven over the control socket, that draw happens and it is the
  audio: the clip's band fills 22 of the 27 rows of the clip at unity and collapses to 1 row at -24 dB clip gain.

A constant 440 Hz tone at amplitude 0.8 legitimately fills the clip's height, so its waveform is a solid band, not a
wiggle. At a 31-pixel clip that band covers nearly the whole interior: the flip read that as a blank clip. It is not:
the two bright rows around it are the clip's own track fill (`rgb(74,144,226)`) and the band between them is the pen's
blend over that fill (`rgb(39,67,101)`).

## Evidence 1 - the paint path draws the samples (instrumented run, reverted afterwards)

I temporarily instrumented `SampleClipView::paintEvent` and `SampleThumbnail::visualize` to write their inputs to a
file, ran the real binary through the control socket, then removed the instrumentation
(`logs/probe-instrumentation.patch`, 169 lines, reverse-applied with `git apply -R`, exit 0). The probe output
(`logs/evidence/instrumented-paint-probe.txt`, `logs/evidence/instrumented-thumbnail-probe.txt`):

```
DWAV probe clip=... size=75600 amp=1 sampleTicks=192 clipTicks=192 rect=242x31 pe=0,0,242x31 sampleRect=0,3,241x28 viewport=2152x31 pixmapX=0
 fill=#4a90e2 pen=#101114 gradient=0 clipColor=<none> trackColor=<none>
DWAV thumbnail bufferSize=75600 cache=5 widths=[15120,1512,151,15,1,] sampleRect=0,3,241x28 viewport=0,0,2152x31 renderNull=0
DWAV draw pen=#101114 target=241 finer=1512 usedOrig=0 scale=6.27386 yScale=14 firstY=27,4 cols=241
DWAV origpen=#101114 alpha=190 brush=1 active=1
DWAV draw range=0..1 amp=1 rectH=28
```

So `paintEvent` reached `visualize` with 75600 frames (the tone's own 192 ticks at 44100 Hz), the render rect was not
empty, and `visualize` drew **241 columns** with the near-black pen, the first one spanning y 4-27 of the 28-row wave
rect. The pixmap the painter was drawing into, saved from inside that same call
(`logs/evidence/instrumented-paint-pixmap.png`), holds exactly that band: at its middle column rows 4-26 are the pen's
colour blended over the fill (coverage 0.606 = the pen's 190/255 alpha times ~0.81 pixel coverage), and the clip's own
bright fill survives only in the border rows.

## Evidence 2 - the band follows the clip's audio (clean, unmodified binary)

`build/zene`, no instrumentation, driven by `window.set_view`, `arrangement.zoom`, `arrangement.scroll`, `track.add`,
`sample.generate`, `window.screenshot`, `clip.set_gain`, `clip.import_file`
(`logs/probe-live-clean-compare.log`, exit 0). `sample.generate` replied
`{"clip": "clip-10", "frames": 75600, "kind": "tone", "length": 192, "position": 0, "sample_rate": 44100, "track": "trk-9"}`.

`logs/measure-clip.log` (same tool, exit 0) measures the middle column of the clip in each screenshot, counting rows of
the band colour against rows of the clip's own bright track fill:

```
a-generated-tone.png: clip x=582..819 y=374..400, column 700, 27 rows: 22 band rows rgb(39, 67, 101), 2 bright-fill rows rgb(74, 144, 226)
b-generated-tone-min-24db.png: clip x=582..819 y=374..400, column 700, 27 rows: 1 band rows rgb(39, 67, 101), 23 bright-fill rows rgb(74, 144, 226)
c-imported-sample.png: clip x=582..819 y=374..400, column 700, 27 rows: 22 band rows rgb(39, 67, 101), 2 bright-fill rows rgb(74, 144, 226)
shot-59.png: clip x=581..708 y=279..306, column 644, 28 rows: 23 band rows rgb(39, 67, 101), 1 bright-fill rows rgb(74, 144, 226)
```

* `a` is the generated tone: 22 rows of band. `b` is the same clip after `clip.set_gain {gain_db: -24}`: the band
  collapses to 1 row and 23 rows show the clip's fill. Nothing but the samples' own envelope can change like that, and
  the screenshots (`logs/evidence/a-generated-tone.png`, `b-generated-tone-min-24db.png`) show it.
* `c` is `clip.import_file` of `stereo-loop.wav` on the same track at the same zoom: an *imported* steady loop draws
  the same solid band (22 rows). The rendering is not special to generated clips.
* `shot-59.png` is the sweep's own screenshot from `chunk-12` (the finding's evidence directory): its clip carries the
  same band (23 rows), i.e. the sweep's screenshot contains the waveform and the flip read it as none.

## Evidence 3 - the test that pins it

`ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` (`tests/src/gui/ClipWaveformEditTest.cpp`) runs
`sample.generate` exactly as the menu does, finds the clip's real `SampleClipView`, renders it, and measures the band
around the clip's centre in one column; it then sets `clip.set_gain` to -24 dB and measures again. It is
colour-independent: the pen colour is whatever the theme draws, the test only asks whether the band around the centre
is the samples' envelope (it shrinks with the gain) or the clip's flat fill (it would not). On the unmodified tree:

```
QINFO  : ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform() gui-1129: the centre column measures 11 px at unity and 0 px at -24 dB in a 160x31 view
PASS   : ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform()
```

Negative control, so the test cannot pass vacuously: with `m_sampleThumbnail.visualize(...)` skipped in
`SampleClipView::paintEvent` (`const bool drawWaveform = false;`), the same test fails - and so do the two existing
waveform tests - `logs/test-negative-control-final.log`, `logs/negative-control-exits.log`:

```
FAIL!  : ClipWaveformEditTest::draggingTheGainHandleSetsTheGainAndTheWaveformFollows() 'louderTop < plainTop' returned FALSE. (a boosted clip paints its waveform at y=2, the same as unity's 2)
FAIL!  : ClipWaveformEditTest::thePolarityMenuItemFlipsTheClipThroughTheCommand() 'after != before' returned FALSE. (the polarity flip did not repaint the waveform)
FAIL!  : ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform() 'faint * 2 < loud' returned FALSE. (the centre column measures 13 px at unity and 13 px at -24 dB in a 160x31 view: the drawn band is not the clip's samples)
BUILD_EXIT=0 CTEST_EXIT=8
```

Restored (`git diff --stat` then shows only the test file), rebuilt and rerun: `BUILD_EXIT=0 CTEST_EXIT=0`
(`logs/final-exits.log`).

## Test matrix

| Path | How it is covered here | Result |
|---|---|---|
| Normal: a generated tone clip on a sample track | `sample.generate` defaults (position 0, length 192, tone, 440 Hz, 0.8) through the registry in `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform`, and the same command on the real binary over the socket | drawn, band 11 px half-height in the test / 22 rows in the app |
| Reconfiguration: the clip's gain changes | the same test sets `clip.set_gain -24 dB` and re-renders; the app run does the same on the real window | band 11 px -> 0 px (test), 22 -> 1 rows (app) |
| Reconfiguration: zoom | the app run re-zooms to 240 px/bar and scrolls to 0 before generating; the test zooms to 160 px/bar; the clip's width matches the ruler in both (238 px at 240 px/bar = one bar) | drawn, length correct |
| Comparison: an imported clip | `clip.import_file` of `stereo-loop.wav` on the same track and zoom | same solid band, 22 rows |
| Failure / refusal | not touched by this verdict; `sample.*`'s typed refusals are the existing `ControlSampleOperatorTest`'s subject and no code changed | not run here (unchanged code) |
| Exhaustion | no limit was added or changed; the verb's own 512 MiB generation cap (`ControlCommandsSample.cpp:79`) is untouched | unchanged |
| Audio thread | no product code changed at all (`git diff --stat` = the test file only) | nothing added to any render path |
| Platforms | Qt 5.15 / MSVC / macOS not run here. The new test uses only `QImage`, `QPainter`, `QWidget::render` and QtTest, all available in Qt 5.15; no Qt-6-only API, no `windows.h` names, no `std::filesystem` | not verified on those platforms |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.r1/logs`.

| Command | Exit |
|---|---|
| `cmake --build build --target zene -j4` (`build-clean-1.log`, `build-probe-*.log` for the instrumented builds) | 0 |
| `cd build/tests && ctest -R '^ClipWaveformEditTest$' --output-on-failure` after adding the test (`test-1.log`) | 0 |
| negative control: build (`build-negative-control-final.log`) then the same ctest (`test-negative-control-final.log`, `negative-control-exits.log`) | build 0, ctest **8** |
| restored: `cmake --build build --target zene ClipWaveformEditTest -j4` then the same ctest (`build-final.log`, `test-final.log`, `final-exits.log`) | build 0, ctest 0 |
| `QT_QPA_PLATFORM=offscreen ./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform` (`test-single-function-final.log`) | 0 |
| `QT_QPA_PLATFORM=offscreen python3 drive_compare.py ../build/zene <evidence dir> .../stereo-loop.wav` (`probe-live-clean-compare.log`) | 0 |
| `python3 .../measure_clip.py ...` (`measure-clip.log`) | 0 |
| `python3 .../feature_check.py <worktree>` (`gates-1.log`) | 0 |

Nothing was piped: every command above redirected its output to a log file and printed the status afterwards.

## What was NOT changed

`git diff --stat 34b5e30a24 HEAD` is `tests/src/gui/ClipWaveformEditTest.cpp | 72 ++++` plus this report file
(193 lines): a new test slot and two helpers in the existing test file. No product file, no command, no schema, no
description, no snapshot, no undo step, no control command.
`tools/mcp-zene-control/zene_control/commands_snapshot.json` cannot move.

## Self-check

**ASK - The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no
product change: the verdict is FALSE-POSITIVE, so no hunk was reverted to prove a fix. The equivalent control was run
instead and is in the log folder: with the waveform draw itself removed from `SampleClipView::paintEvent`
(`const bool drawWaveform = false;`), `ClipWaveformEditTest` exits **8** and the new slot reports
`13 px at unity and 13 px at -24 dB` (`logs/test-negative-control-final.log`, `logs/negative-control-exits.log`,
`BUILD_EXIT=0 CTEST_EXIT=8`); with the draw restored it exits **0** and reports `11 px at unity and 0 px at -24 dB`
(`logs/final-exits.log`, `logs/test-single-function-final.log`). So the test measures the drawn waveform, not a
vacuous constant.

**ASK - The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No sleeps and no timers: the slot calls `QCoreApplication::processEvents()` once, only to let the queued
`TrackView::createClipView` connection run (`src/gui/tracks/TrackView.cpp:156-172` connects it with
`Qt::QueuedConnection`), then renders synchronously with `QWidget::render` after `ClipView::setNeedsUpdate(true)`,
which is the flag `paintEvent` itself reads. The values it measures are the model's own: 192 ticks at the engine's rate
(75600 frames at 0.8 amplitude) and the clip gain it sets to -24 dB. Nothing depends on elapsed time, on the audio
device or on the window manager; the two runs that printed the measurement gave the same 11/0
(`test-single-function.log`, `test-single-function-final.log`).

**ASK - The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.** Nothing in the product was changed, so no caller or sibling moved. The shared paint path this verdict rests
on serves every clip kind that draws a waveform: `SampleClipView::paintEvent` for clip views, `TakeWaveform` for take
lanes (`src/gui/TakeWaveform.cpp:72` builds the same `VisualizeParameters`) and the browser/sample-editor previews;
the generated clip goes through the same `setSampleBuffer` an import uses
(`src/core/ControlCommandsClipImportFile.cpp:431`), which is why the imported steady loop in `c-imported-sample.png`
looks the same. The four `sample.*` bakers share that swap too and are untouched.

**ASK - No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers.** No product code, no format, no schema, no limit and no gate changed; the diff is one test file,
so saved projects, load paths and the 512 MiB generation cap are exactly as before. The new test creates its own
project state through `Engine::getSong()->clearProject()` and `track.add`, like every other slot in the file, so it is
independent of the fixture in `init()`.

**ASK - If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.** `src/core/ControlCommandsSample.cpp:263` gives the generated audio to the clip with `SampleClip::setSampleBuffer`
(`src/core/SampleClip.cpp:453` stores it as the clip's `Sample`); `src/gui/clips/SampleClipView.cpp:646` draws that
`Sample` whenever it has frames and `:659` calls `SampleThumbnail::visualize`, which draws the peaks column by column
(`src/gui/SampleThumbnail.cpp:108`, `:184-186`). The measured result is Evidence 1-3 above: 241 columns drawn, 22 of
27 rows banded at unity, 1 at -24 dB. The feature note Luna cited (`docs/050-features/Q050-343.md:60`, "No waveform
view draws the result in place") is about a waveform *view* for the bake, not about the arrangement clip, which draws
it - see Other findings.

## Other findings

* `docs/050-features/Q050-343.md:60` and the same sentence's echo in `docs/KNOWN-LIMITATIONS.md`'s `sample.*` section
  ("a waveform view that shows a bake in place" remains absent) can be read as "the generated clip draws no waveform",
  which is what Luna's root cause concluded. The arrangement clip does draw it (Evidence 1-3). The doc's own subject is
  a waveform *view/editor* for the result, so the wording only invites the misreading; nothing here changed it.
* A constant tone at 0.8 amplitude fills its clip's height at the default 31-pixel track height, so it reads as a solid
  block rather than a wiggle. That is the audio's own shape, it looks exactly like the imported steady loop
  (`c-imported-sample.png`), and it is not the reported defect - no action taken.
* An imported clip carries its file's name label; a generated clip has no file and so no label
  (`src/gui/clips/SampleClipView.cpp:670` cleans an empty `sampleFile()`). The flip did not report a missing name (its
  D-WAV wording is "illegible name"), and a label for generated audio would be a new product decision, so it is noted
  here rather than changed.

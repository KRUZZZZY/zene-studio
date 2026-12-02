FALSE-POSITIVE

# Cluster gui-1201-session-insert-test-signal-on-a-sample-t-005dcb217181 - a steady test tone is drawn as a solid band, which is its waveform

## Verdict: not a defect. This is the same sweep step (chunk-12 of m0-train-57) that gui-1129 already closed

The finding says the clip made by **More > Insert Test Signal...** (tone, position 0, length 192) "remained blank". The
paint path does draw the generated audio; a constant tone's min/max peaks per pixel column fill the clip's height, so it
reads as a solid band. Nothing was changed in the product.

## Evidence (code)

* `sample.generate` hands the generated audio to the clip with `SampleClip::setSampleBuffer`
  (`src/core/ControlCommandsSample.cpp:263`), the same call an import uses.
* `SampleClipView::paintEvent` passes that sample to `SampleThumbnail::visualize`
  (`src/gui/clips/SampleClipView.cpp:670`).
* `visualize` draws, for each pixel column, a line from the min peak to the max peak of the samples in that column
  (`src/gui/SampleThumbnail.cpp:184-186`). A 440 Hz tone at 0.8 amplitude has many cycles per column, so every column
  spans about -0.8..+0.8 and the drawn result is a band. That is the correct overview of a steady tone (an imported
  steady loop draws the same way, per the gui-1129 report's `c-imported-sample.png` measurement).
* The sweep's evidence is chunk-12 of `m0-train-57`, the same chunk gui-1129 used
  (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.md`). The sweep's own
  screenshot `chunk-12/shot-59.png` has the Help menu open over the clip, so the clip is mostly hidden there.

## Evidence (this session, existing regression pin)

`ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` (`tests/src/gui/ClipWaveformEditTest.cpp:642`) runs
`sample.generate`, renders the real `SampleClipView`, measures the band in the centre column, then sets `clip.set_gain`
to -24 dB and measures again. A blank clip would give the same number twice; the drawn band follows the audio:

```
QINFO  : ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform() gui-1129: the centre column measures 11 px at unity and 0 px at -24 dB in a 160x31 view
PASS   : ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform()
```

The gui-1129 report records its negative control (draw removed -> ctest exit 8). That control was not re-run in this
session.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-insert-test-signal-on-a-sample-t-005dcb217181.r1/logs`.

| Command | Exit |
|---|---|
| `cmake --build build --target zene ClipWaveformEditTest -j4` (`build-1.log`) | 0 |
| `cd build/tests && ctest -R '^ClipWaveformEditTest$' --output-on-failure` (`test-1.log`: 1/1 passed) | 0 |
| `cd build/tests && ./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform` (`test-single-1.log`: 3 passed, 0 failed, 0 skipped) | 0 |

## Test matrix

Normal path (default tone clip draws and follows the audio): covered by the existing test above. Failure, exhaustion,
reconfiguration beyond gain, audio-thread and platform paths: no product code changed, so nothing to add; not re-run.

## What was NOT changed

No product file, test, command, schema or snapshot. Only this report. The red/green revert proof (procedure 4b) does not
apply: there is no fix to revert.

## Self-check

**ASK - The regression test fails with the product change reverted and passes with it.** No product change exists
(FALSE-POSITIVE). The existing pin passes now (`test-single-1.log`, exit 0); its negative control is in the gui-1129
report and was not re-run here.

**ASK - Deterministic test, no wall-clock timing.** The pin uses one `processEvents()` and synchronous `QWidget::render`;
it measures model values only (192 ticks, gain -24 dB). No sleeps or timers.

**ASK - Fix at the cause, callers/siblings checked.** No fix. `SampleThumbnail::visualize` serves the clip view, take
lanes and previews; changing the min/max column drawing would alter every waveform, and the drawing is correct for a
steady tone.

**ASK - No collateral damage.** Nothing changed.

**ASK - FALSE-POSITIVE: the code or contract that shows it.** `src/core/ControlCommandsSample.cpp:263`,
`src/gui/clips/SampleClipView.cpp:670`, `src/gui/SampleThumbnail.cpp:184-186`, and the measured 11 px -> 0 px band above.

## Other findings

* A tone at 0.8 amplitude fills a 31-pixel clip, which testers keep reading as "blank". If the owner wants a tone
  to look like a wave at default zoom, that is a new design (for example a test-signal clip label or a shorter
  default length), not a fix to the renderer. Not done here.

Delegation: Haiku ran the build of `zene` + `ClipWaveformEditTest` and the ctest run (exit 0 each); I ran the single-slot
binary, the code reading and the report myself.

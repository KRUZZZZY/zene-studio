FIXED

# Cluster gui-1201-session-insert-test-signal-on-a-sample-t-005dcb217181 - a steady test tone is drawn as a solid band

## Verdict: REAL (round 2). Round 1's FALSE-POSITIVE was wrong about what the owner asked for

Round 1 showed the clip draws its samples (which is true) and stopped. The finding's expectation is a clip "visible as a
clip with a waveform". The original capture is a nearly uniform rectangle. The cause is in how a column is drawn:
a 440 Hz tone at one bar and the default zoom has several cycles per pixel column, so every column runs from the buffer's
minimum to its maximum, and `SampleThumbnail::visualize` painted each one as one line in one ink
(`src/gui/SampleThumbnail.cpp`, the old `painter.drawLine(x, yMin, x, yMax)`). A full-height column of one ink is a slab.

## The fix

* `include/SampleThumbnail.h`: `VisualizeParameters::envelopeOutline`, default `false`.
* `src/gui/SampleThumbnail.cpp`: `drawPeakColumn` draws, when the flag is set and the column spans at least 4 px, the
  column's body at 45 % of the pen's alpha and its top and bottom two rows in the full ink. Shorter columns, and every
  caller that does not set the flag, draw the plain one-ink line exactly as before.
  `visualize` itself gained no branch (one `columnInk(...)` line and the call to `drawPeakColumn`).
* `src/gui/clips/SampleClipView.cpp`: the clip view sets `envelopeOutline = true` for its plain waveform and for the
  warped-segment waveform (the sibling path in `paintWarpedWaveform`), so a warped clip looks the same.

Not changed: the browser preview, sample editor, SlicerT, AudioFileProcessor, automation backdrop and take lanes
(`SampleThumbnail::visualize` callers at `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:387`,
`plugins/SlicerT/SlicerTWaveform.cpp:125,193`, `src/gui/TakeWaveform.cpp:72`, `src/gui/editors/AutomationEditor.cpp:1228`)
never set the flag. Zoomed in far enough to draw single samples (`drawOriginalBuffer`) the outline is not involved.
The audio, the clip model, the file format and the commands are untouched.

## Regression test

`ClipWaveformOutlineTest::theDefaultToneShowsItsPeakEnvelopeNotAFlatSlab`
(`tests/src/gui/ClipWaveformOutlineTest.cpp`, a new file: the existing `ClipWaveformEditTest.cpp` would have crossed the
file-length gate). It runs `sample.generate` with the menu's defaults (position 0, length one bar, kind tone) at 160
px/bar, renders the real `SampleClipView`, and compares the strongest ink in the band's edge rows with the ink in its
body, against the clip's flat fill (taken from the same clip rendered 24 dB down). It passes only when the edge ink is at
least 1.6x the body ink. It is colour-independent and has no timing: one `processEvents()` to let `TrackView` build the
view, then a synchronous `QWidget::render`. It calls only code that exists on the branch base, so with the product change
reversed it builds and fails on its assertion.

| Run | Result |
|---|---|
| product change reversed (`build-red3.log` EXIT 0, `test-red3.log`) | `body ink 308, edge ink 308 in a 160x31 view` then `FAIL! 'edge * 10 >= body * 16' returned FALSE`, ctest **8** |
| product change restored (`build-green3.log` EXIT 0, `test-green3.log`) | passes, ctest **0**. The same measurement in an earlier run of the same test body (`test-green-full-2.log`): `body ink 163, edge ink 348` |

A first reversed run (`build-red2.log`) was invalid: the new target had not been configured yet, so ctest reported
`Not Run` (exit 8) without running the test. It is not counted; `red3` is the valid run, with the target built.

## The real workflow, captured

The More > Insert Test Signal... entry opens the shared `sample.generate` form with the track fixed and position 0, length
192 and kind tone pre-filled; `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip`
(`tests/src/gui/DevicePanelTest.cpp:870`) clicks that action, reads the defaults off the form and runs it (part of the
20-test family run below, exit 0). The control socket cannot click a menu, so the screenshot driver sends the form's exact
call to the real `build/zene`: `track.add {type: sample}`, then `sample.generate {position 0, length 192, kind tone}` at
the default zoom, then `window.screenshot` (`drive_insert_tone.py` in the run folder; `drive-before.log`,
`drive-after.log`, both exit 0):

```
sample.generate -> {"clip": "clip-10", "frames": 75600, "kind": "tone", "length": 192, "position": 0, "sample_rate": 44100, "track": "trk-9"}
```

* `before-fix.png` (reversed build): the clip's centre column is the single colour `(26, 44, 66)` on every row: a slab.
* `after-fix.png` (fixed build): the same column reads `(20, 31, 45)` at the top and bottom edge rows and a softer
  `(49, 91, 141)` body between them: a visible envelope. `before-after-clip.png` stacks the two crops (upper before,
  lower after).
  sha256: `before-fix.png` 4abe86054fb8897a217b4732c849b7adfb386e2da3c97f5f745ca3743b834852, `after-fix.png`
  35df40f9d14c496f570f895bc0d13cc1ab7f3dde822f8c31c22e5142f0eeaf97, `before-after-clip.png`
  5f808c1b4666d70a0635a74dfcd044a760fd4c2ec4f7fdf4e9273fb72b26ee34.

## Test matrix

| Path | Covered by |
|---|---|
| Normal: default tone clip at default-like zoom | the new test (red/green above) and the screenshots |
| Other audio / plain callers | flag defaults off; the 20-test `ClipWaveform|SampleClip|SampleThumb|TakeWaveform|ClipView|DevicePanel|SampleEditor` family passes (below) |
| Reconfiguration: gain | `ClipWaveformEditTest` (incl. the gui-1129 pin) still passes on the fixed build; the new test also re-renders 24 dB down |
| Failure / exhaustion | no limit, command or error path touched |
| Audio thread | `SampleThumbnail::visualize` runs only in `paintEvent` on the interface thread; nothing on the audio path changed. The new code allocates no more than the existing paint (a `QPen` copy per call, a `QColor` per column is not created: the pens are made once before the loop) |
| Platforms | only `QPen`, `QColor::setAlphaF`, `QPainter::drawLine`; Qt 5.15 has all of them. Qt 5 / MSVC / macOS were not built here |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-insert-test-signal-on-a-sample-t-005dcb217181.r2/logs`.

| Command | Exit |
|---|---|
| RED (first, in `ClipWaveformEditTest`, before I moved the test to its own file): `./ClipWaveformEditTest theDefaultToneShowsItsPeakEnvelopeNotAFlatSlab` (`test-red.log`) | 1 |
| `git diff -- include/SampleThumbnail.h src/gui/SampleThumbnail.cpp src/gui/clips/SampleClipView.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| `cmake --build build --target zene ClipWaveformOutlineTest -j4` (reversed, `build-red3.log`) | 0 |
| `cd build/tests && ctest -R '^ClipWaveformOutlineTest$' --output-on-failure` (reversed, `test-red3.log`) | **8** |
| `git apply logs/fix.patch` | 0 |
| `cmake --build build --target zene ClipWaveformOutlineTest -j4` (`build-green3.log`) | 0 |
| `cd build/tests && ctest -R '^ClipWaveformOutlineTest$' --output-on-failure` (`test-green3.log`) | **0** |
| `cmake --build build --target <the 20 SampleClip*/Clip*/DevicePanel/SampleEditor test targets> -j4` (`build-family.log`) | 0 |
| `cd build/tests && ctest -R 'ClipWaveform|SampleClip|SampleThumb|TakeWaveform|ClipView|DevicePanel|SampleEditor'` (`test-green-family.log`: 20/20 passed) | 0 |
| `./ClipWaveformEditTest` on the fixed build (`test-green-full-2.log`: 13 passed, 0 failed) | 0 |
| driver on the reversed build then the fixed build (`drive-before.log`, `drive-after.log`) | 0, 0 |
| `python3 .../feature_check.py <worktree>` (`gates-4.log`, all PASS). Earlier runs: `gates-1.log` failed file-length on `ClipWaveformEditTest.cpp` (why the test moved to its own file); `gates-3.log` failed fork-sources/all-sources-reproduce after the first commit because `tests/all-sources.txt` lacked the new test file, which the follow-up commit added | 0 |

Nothing reported above was piped.

## Self-check

**ASK - The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Reversed:
ctest 8, `body ink 308, edge ink 308` and the `edge * 10 >= body * 16` assertion failure (`test-red3.log`). Restored:
ctest 0 (`test-green3.log`). The reversed build succeeded (exit 0), so the failure is the behaviour assertion, not a
missing API.

**ASK - The test is deterministic.** No sleeps, timers or clocks. One `processEvents()` lets `TrackView` create the clip
view (the same step `ClipWaveformEditTest` uses); the render is a synchronous `QWidget::render`; the inputs are the 192-tick
tone and a -24 dB clip gain. The same body/edge numbers appeared in `test-red.log` and `test-red3.log` (308/308).

**ASK - The fix is at the cause and complete.** The cause is the one-ink column in `SampleThumbnail::visualize`. The only
callers that draw clips are `SampleClipView::paintEvent` and `paintWarpedWaveform`; both now set the flag. The other
callers (listed above) keep the plain column on purpose and were not touched.

**ASK - No collateral damage.** The flag defaults off; `VisualizeParameters` is an aggregate whose new member is last, so
the designated-initialiser callers elsewhere compile and behave as before (the whole `zene` target and the 20-test family
rebuilt and pass). No saved data, model or command changed.

**ASK - ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED.

## Other findings

* `tests/CMakeLists.txt` and the file-length gate count `ClipWaveformEditTest.cpp` near the 500-line line: any further test
  for clip waveforms belongs in its own file.
* At very low zoom (clip narrower than a few pixels) the plain column is still used (below 4 px of span); that is by design.

Delegation: Haiku built the red `ClipWaveformEditTest` and ran the single red slot (exit codes 0 and 1, recorded above),
and its green build ran but it stalled before the tests, so I ran the remaining builds, tests, driver and gates myself.

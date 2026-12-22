FALSE-POSITIVE

# Cluster gui-1201-session-insert-test-signal-on-a-sample-t-e7d694fc07a6 - the generated tone's dense band *is* its waveform

## Verdict: not a defect. The clip is drawn from its samples; a constant 440 Hz tone at any arranger zoom is a solid band

The finding says the clip a sample track's **More > Insert Test Signal...** makes "appears as a dense waveform band":
"a clip appeared at bar 1, but no waveform was visible in two screenshots". Luna's root cause was "the thumbnail
aggregates sample peaks per display column; a 440 Hz tone at the default timeline zoom can render as a dense, nearly
solid band", and Luna doubted it for the right reason. The doubt wins: the band *is* the waveform at this zoom, and it
is drawn from the clip's own audio. Nothing was changed, so nothing can regress.

* `SampleThumbnail::Thumbnail(const float*, size_t, size_t)` builds one peak per display column as the **min and max**
  of the samples that column covers (`src/gui/SampleThumbnail.cpp:50-56`), and `zoomOut` keeps aggregating them with
  min/max (`src/gui/SampleThumbnail.cpp:66-68` over `Peak::operator+` at `include/SampleThumbnail.h:109`).
* `SampleThumbnail::visualize` picks the cached thumbnail at least as wide as the clip in pixels
  (`src/gui/SampleThumbnail.cpp:119-124`) and draws, per column, one vertical line from the column's min to its max
  (`src/gui/SampleThumbnail.cpp:184-186`). A constant-amplitude tone therefore has the same (min, max) in every column,
  and the "waveform" at a zoom where a column spans more than one period is a solid band by construction.
* `SampleClipView::paintEvent` calls it whenever the clip's sample has frames (`src/gui/clips/SampleClipView.cpp:651`,
  `:664`), with the clip's gain as a per-column multiplier (`:653-661`), so the band's height follows the clip gain.

At the default zoom the generated clip is 125 px wide for 75 600 frames (`sample.generate`'s own reply in the live run
below): 604.8 frames per drawn column, 6.03 cycles of 440 Hz at 44 100 Hz per column - every column contains a peak and
a trough, so every column spans the full +/-0.8 amplitude (`logs/probe/tone-math.log`). The band is the audio.

## Evidence 1 - the code draws the samples (file:line above, read this session)

`src/gui/SampleThumbnail.cpp:50-56` (per column `std::minmax_element`), `:66-68` (zoom aggregation, min of mins and max
of maxes), `:184-186` (`painter.drawLine(x, yMin, x, yMax)` from those peaks), and the call site
`src/gui/clips/SampleClipView.cpp:651-664`. No path in that chain substitutes a fill for the samples, and the fill
colour is a different colour from the band in the measurements below.

## Evidence 2 - the real binary, this branch, screenshotted and measured

`build/zene` (this worktree, built at `build-1.log` BUILD_EXIT=0) driven over its control socket:
`project.new`, `track.add {type: sample}`, `sample.generate {position 0, length 192, kind tone, 440 Hz, 0.8}` ->
`{"clip": "clip-10", "frames": 75600, "sample_rate": 44100, ...}`, then `window.screenshot` (the product's own
screenshot command), then `clip.set_gain {gain_db: -24}` and a second `window.screenshot`
(`logs/probe-drive.log`, EXIT=0; driver and screenshots in `logs/probe/`). The clip is x 582..706, y 374..400.

```
row 388 changed columns: 582 .. 706 = 125 columns       (the pixels the gain change moved)
== tone at unity clip gain, column 644
   y374-374 (1 rows): ((74, 144, 226),)      <- the clip's own fill, 1 px border row
   y376-398 (23 rows): ((26, 44, 66),)       <- the drawn band: the pen over that fill
   y400-400 (1 rows): ((74, 144, 226),)      <- the clip's own fill, 1 px border row
== tone at -24 dB clip gain, column 644
   y374-385 (12 rows): ((74, 144, 226),)     <- the fill shows again ...
   y387-387 (1 rows): ((26, 44, 66),)        <- ... and the band has collapsed to 1 row
   y389-400 (12 rows): ((74, 144, 226),)
```

Only the clip gain changed between the two screenshots, so only the drawn audio can move 22 rows of a clip's interior
from the band colour to the clip's fill colour. That is the waveform, drawn, and it follows the audio.

## Evidence 3 - the sweep's own screenshot contains the same band

`chunk-12/shot-44.png` of the finding's evidence run (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/
runs/m0-train-58`), column 620: the clip's rows are y278 = `(74,144,226)` (fill), y280-302 = `(26,44,66)` **(23 rows,
the band)**, y304 = `(74,144,226)` (fill), i.e. the identical geometry and colours as the fresh unity screenshot above
(`logs/probe/measure.log`). The flip read that 23-row band as "no waveform"; it is the tone's own envelope. Shot-43 and
shot-44 are also byte-identical (`md5 a03394167b8e3691cff466ad1fdb2c2c`), so neither screenshot shows a state without
the band.

## Evidence 4 - the tests that pin it, run this session

* `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` (`tests/src/gui/ClipWaveformEditTest.cpp:637`), the
  test the earlier flip check left on this branch, creates the clip exactly as the menu does, finds its real
  `SampleClipView`, renders it and measures the band: `gui-1129: the centre column measures 11 px at unity and 0 px at
  -24 dB in a 160x31 view`, PASS, `logs/test-2.log` EXIT=0. It is colour-independent and fails if the band does not
  follow the gain (that negative control is recorded in
  `docs/qwen-fixes-2026-10/cluster-gui-1129-session-c-sample-track-insert-test-signa-34b5e30a245f.md`).
* The reported control itself: `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` triggers the
  track menu's **Insert Test Signal...** action, checks it opens the shared `sample.generate` form with the finding's
  defaults (position 0, length 192, kind tone) and that running it makes the clip in one undo step - PASS,
  `logs/test-3.log` EXIT=0. `TrackHeaderOwnedDialogTest` (the header's own form) PASS, `logs/test-4.log` EXIT=0.
* `ctest -R '^ClipWaveformEditTest$'` PASS, `logs/test-1.log` EXIT=0.

## Evidence 5 - zoom does not reveal "no waveform"; it never can in the arranger

Re-run at the widest arranger zoom the command accepts (`arrangement.zoom {pixels_per_bar: 4800}` is clamped to 400,
reply `{"pixels_per_bar": 400, "previous_zoom": 151, "zoom": 200}`, `logs/probe-zoom.log` EXIT=0): the clip becomes
397 px wide (x 582..978) and the centre column still shows the same 23-row band (`logs/probe/measure.log`). At 400
px/bar one column still covers ~189 frames = 1.9 cycles of 440 Hz, so min/max is full amplitude everywhere. A wiggle is
only possible where a column covers less than a cycle, which the arranger's zoom range does not reach for a 1.7 s
clip; the sample editor is the view that zooms that far. A blanket change to the thumbnail's aggregation would alter
every waveform in the product (browser preview, sample editor, SlicerT, AudioFileProcessor) - out of this finding's
scope and not what the rendering is wrong about.

## Test matrix (a no-change verdict)

| Path | How it is covered | Result |
|---|---|---|
| Normal: the reported gesture (More > Insert Test Signal..., defaults) | `DevicePanelTest::theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` (menu action -> form -> run) plus the live binary via `sample.generate` + `window.screenshot` | clip made, band drawn: 23 rows at unity |
| Reconfiguration: clip gain | `clip.set_gain -24` on the live binary and in `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` | band 23 rows -> 1 row (app), 11 px -> 0 px (test) |
| Reconfiguration: zoom | `arrangement.zoom` to the 400 px/bar maximum, `arrangement.scroll 0` | band unchanged, as the min/max aggregation implies |
| Comparison: a file-based sample | not re-run here; the earlier report measured `clip.import_file` of a steady loop to the same 22 rows | same rendering for imported audio |
| Failure / refusal | untouched: no product code, command, schema or guard changed | n/a |
| Exhaustion | no limit added or changed (`sample.generate`'s 512 MiB cap at `src/core/ControlCommandsSample.cpp:79` untouched) | n/a |
| Audio thread | no product code changed at all (`git diff --stat` = this report only) | nothing added to any render path |
| Platforms | no code changed; the measurements used the product's own commands and PIL on PNGs | n/a |

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-insert-test-signal-on-a-sample-t-e7d694fc07a6.r1/logs`.
Nothing was piped; each command wrote its output to a log and appended its own exit code.

| Command | Exit |
|---|---|
| `cmake --build build --target zene ClipWaveformEditTest DevicePanelTest TrackHeaderOwnedDialogTest -j4` (`build-1.log`) | BUILD_EXIT=0 |
| `cd build/tests && ctest -R '^ClipWaveformEditTest$' --output-on-failure` (`test-1.log`) | EXIT=0 |
| `cd build/tests && QT_QPA_PLATFORM=offscreen ./ClipWaveformEditTest aGeneratedToneClipIsDrawnWithItsWaveform` (`test-2.log`) | EXIT=0 |
| `cd build/tests && QT_QPA_PLATFORM=offscreen ./DevicePanelTest theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip` (`test-3.log`) | EXIT=0 |
| `cd build/tests && ctest -R '^TrackHeaderOwnedDialogTest$' --output-on-failure` (`test-4.log`) | EXIT=0 |
| `python3 drive.py /dev/shm/gui1201.sock <worktree>/build/zene <logs>/probe` - the live run above (`probe-drive.log`) | EXIT=0 |
| `python3 drive-zoom.py /dev/shm/gui1201z.sock <worktree>/build/zene <logs>/probe` (`probe-zoom.log`) | EXIT=0 |
| `python3 probe/measure.py <logs> <sweep>/chunk-12/shot-44.png` (`probe/measure.log`) | EXIT=0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`) | EXIT=0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-insert-test-signal-on-a-sample-t-e7d694fc07a6` (`submit-1.log`) | EXIT=0, `RESULT: PASS - submit` |

The gate table (`gates-1.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## What was NOT changed

No product file, no test, no command, no schema, no snapshot: this commit adds this report only
(`git show --stat HEAD` = one file). `tools/mcp-zene-control/zene_control/commands_snapshot.json` cannot move, no undo
step is added or changed, and no code was added to any render path.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no product
  change to revert: this is a claim-only closure and the check accepts it as such. The behaviour is pinned by the
  existing `ClipWaveformEditTest::aGeneratedToneClipIsDrawnWithItsWaveform` (PASS, `test-2.log` EXIT=0) whose negative
  control - `m_sampleThumbnail.visualize` skipped in `SampleClipView::paintEvent` - fails it with `'faint * 2 < loud'
  returned FALSE (13 px at unity and 13 px at -24 dB)`, recorded in the gui-1129 report cited above. My own new
  measurement is the live-binary screenshot pair, not a test.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The test renders a real `SampleClipView` after
  `QCoreApplication::processEvents()` (the one event-loop turn `TrackView` needs to build the view) with fixed input:
  `sample.generate {position 0, length 192, tone, 440 Hz, 0.8}` and `arrangement.zoom {pixels_per_bar: 160}`. No
  timers, no waits on the audio engine, no threads. The live probe used `time.sleep` only to let the app repaint
  between screenshots, and it asserts nothing.
* **The fix is at the cause and complete: every caller and sibling checked.** No caller changed. For the record, the
  callers of `SampleThumbnail::visualize` are `SampleClipView` (`src/gui/clips/SampleClipView.cpp:664`, `:831`),
  `SampleSelectionView` (`src/gui/SampleSelectionView.cpp:157`, the sample editor's view),
  `plugins/SlicerT/SlicerTWaveform.cpp:133` and `:201`, and
  `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:395`; only the clip view passes a `gainAt`
  (`src/gui/clips/SampleClipView.cpp:660`), the rest keep the raw waveform (`include/SampleThumbnail.h:76-82`), so today
  they all draw the same min/max band for a constant tone - consistent with this verdict and untouched by it.
* **No collateral damage.** Nothing in the product changed, so old projects, saved data, limits and every other caller
  behave byte for byte as before (`git show --stat HEAD`).
* **FALSE-POSITIVE evidence: the code or contract that shows it.** `src/gui/SampleThumbnail.cpp:50-56` (per-column
  min/max), `:66-68` + `include/SampleThumbnail.h:109` (min/max zoom aggregation), `:184-186` (one line per column from
  those peaks), called from `src/gui/clips/SampleClipView.cpp:651-664`; and the measurement above where only the clip
  gain changes and 22 of the clip's interior rows move between the band colour and the clip's fill. The owner's
  criterion - "a tone test-signal clip appears on the sample track at bar 1 (visible as a clip with a waveform)" - is
  met: the clip appears, and the pixels it carries are its waveform.

## Other findings

* `arrangement.zoom` clamps to 400 px/bar (`probe-zoom.log` replies `"pixels_per_bar": 400` for a request of 4800), so
  the arranger cannot show individual cycles of a 440 Hz tone in a 1.7 s clip. Not a defect of this finding, noted only
  so the next reader does not expect a wiggle at maximum zoom.
* At unity clip gain the dotted clip-gain line sits at 0 dB, inside the band, so it cannot be seen against it
  (rows y374..400 in `probe/tone-unity.png`). Cosmetic, unrelated to this finding, not changed.

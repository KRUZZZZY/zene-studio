FIXED

# Cluster gui-1202-session-a-clip-trim-to-playhead-d-wav-4a2f1a27cf19-port — sample clip names use dark ink on blue fills

**Port.** The accepted fix for this finding lives on `bugs/qwen-gui-1202-session-b-split-to-stems-quality-menu-d--4a2f1a27cf19` and its
regression on `050/m0-train-63`; it is not on this line. I re-applied it here by hand (no merge, no
cherry-pick, no rebase) and re-proved it with this line's own RED/GREEN runs.

## Verdict: REAL

The ink the theme gives a clip is `@textOnAccent` — `#0a0b0d`, near-black, on the dark palette
(`src/gui/shell/DesignTokens.cpp:123`, `data/themes/zene/zene.qss:741`). That pair is the theme's declared
contract for a clip name on a sample clip: `{"clip name on a sample clip", p.textOnAccent, p.clipSample,
4.5}` (`src/gui/shell/DesignTokens.cpp:375`), held by `DesignTokensTest`. So the *colour* is intended. What
was wrong is what it landed on:

- `ClipView::paintTextLabel` fills the label's own backing with `textBackgroundColor()`
  (`src/gui/clips/ClipView.cpp:635`) and letters it with `textColor()` (`:640`). The zene theme makes that
  backing **transparent** — `qproperty-textBackgroundColor: @base/0` (`data/themes/zene/zene.qss:742`) —
  so the letters are painted straight onto whatever the clip drew.
- A sample clip fills its body with the waveform's band (`SampleClipView::paintEvent`,
  `src/gui/clips/SampleClipView.cpp:775`, `m_sampleThumbnail.visualize`), and the name was lettered
  at `textLeft = BORDER_WIDTH + 3` — 4 px from the left edge, a whole line under the top border
  (`ClipView.cpp:624-625`), which is exactly where the fade-in handle's 7 x 7 square sits
  (`src/gui/clips/SampleClipOverlays.cpp:305`).

Measured on the real binary's own pixels this session, before the fix (a loud 440 Hz clip, the finding's
selected state reached with `clip.select`; `logs/evidence/name-before.png`, crop
`logs/evidence/name-before-crop.png`): the clip body is `#4a90e2` (5.98:1 against the ink) but the band the
name is drawn over is `#1a2c42` — **1.39:1**, and the first letter's columns are the black handle square
(`#101114`). The name "tone-440" is unreadable; the crop shows the "t" buried in the handle.

## The fix (the accepted one, re-applied)

Four product files, and the state is byte-identical to the accepted train-63 code except for the other
lane's `envelopeOutline` hunks (`logs/train63-vs-mine.diff`):

| file | what |
|---|---|
| `src/gui/clips/SampleClipOverlays.cpp:289` | `fadeHandleRect()` — the one square a fade handle is painted in and taken in; `paintFades` draws through it (`:305`), so what is laid out around a handle cannot disagree with where the handle is. |
| `include/SampleClipOverlays.h:118` | its declaration. |
| `src/gui/clips/SampleClipView.cpp:288` | `clipNameLayout()` — the one place the plate and the letters are worked out: starts just right of the fade-in handle, ends just left of the fade-out one, one text line tall, and only as wide as the elided letters; empty (nothing drawn, nothing covered) when the clip has no sample file or is too narrow for a name. |
| `src/gui/clips/SampleClipView.cpp:311` / `:320` | `paintNamePlate()` / `paintNameLabel()`. The plate colour starts as the clip's own body and is moved away from the ink until the name reaches 4.5:1 (`labelPlateColour`, `:101`), so a selected or muted body — both darker — keeps the letters readable too. |
| `src/gui/clips/SampleClipView.cpp:781` / `:791` | `paintEvent` fills the plate over the waveform *before* the overlays and letters the name *after* them, instead of `paintTextLabel` over the band. No handle, gain line or warp guide can bury the name, and the handles stay grabbable where they are drawn. |
| `include/SampleClipView.h:124-126` | the three private members. |

After the fix, the same driven state (`logs/evidence/name-after.png`, crop `name-after-crop.png`): the
name starts right of the fade-in handle, on its plate, **5.98:1** against the ink (the body `#4a90e2`
already clears the bar for `#0a0b0d`, so the plate is the clip's own colour and the waveform keeps its room
around the name). The selected body is covered by the regression's own measurement.

Other clip kinds are untouched: `ClipView::paintTextLabel` still serves `MidiClipView.cpp:993`,
`AutomationClipView.cpp:400` and `PatternClipView.cpp:221`, and `SampleClipView` is its only caller that
changed.

## Regression test

`tests/src/gui/SampleClipContextMenuTest.cpp:439` — `aSelectedClipsNameStaysLegibleOverItsWaveform`, in the
existing sample-clip GUI test (a fork source already registered in `tests/fork-sources.txt:3270`). It builds
a real `SampleTrack` and `SampleClip` holding a constant 16-bit WAV (so the band fills the wave rect),
selects the clip the way the finding's state is selected, renders the real view with `QWidget::render`, and
measures the drawn pixels: no letter stroke at or left of the fade-in handle (columns `fadeHandleAt` takes
the press in), the plate between the handles at >= 4.5:1 against the theme's ink (`a11y::contrastRatio`),
and letters actually drawn on that plate. Deterministic: the sample is injected by the test, the view is
rendered synchronously, no timer, sleep, thread or wall clock. Helpers: `writeConstantWave:222`,
`handleColumns:254`, `mostCommon:270`, `glyphPixels:298`, `glyphColumns:315`, `bandRows:334`.

Red/green proof (`logs/4b-steps.log`, `logs/4b-test-without-fix.log`, `logs/4b-test-with-fix.log`):

```
git diff -- <4 product files> > logs/fix.patch                    EXIT=0   (222 lines, product only)
git apply -R logs/fix.patch                                       EXIT=0
cmake --build build --target SampleClipContextMenuTest -j4        EXIT=0
./SampleClipContextMenuTest aSelectedClipsNameStaysLegibleOverItsWaveform
                                                                  EXIT=1
  FAIL!  'besideHandle == 0' returned FALSE. (1 letters are drawn at or left of the fade-in handle (columns 2..6))
git apply logs/fix.patch                                          EXIT=0
cmake --build build --target SampleClipContextMenuTest -j4        EXIT=0
./SampleClipContextMenuTest aSelectedClipsNameStaysLegibleOverItsWaveform
                                                                  EXIT=0
cmake --build build --target zene -j4                             EXIT=0
```

## Test matrix

| path | how it is covered |
|---|---|
| normal: a named clip with a loud waveform, unselected | the driven screenshot (`name-after.png`): plate `#4a90e2`, 5.98:1, name right of the handle |
| the reported state: selected (darker body) | `aSelectedClipsNameStaysLegibleOverItsWaveform` (GREEN, exit 0): plate >= 4.5:1, no letter at or left of the handle, letters on the plate |
| failure path: no sample file (no name) | `clipNameLayout` returns before drawing anything (`SampleClipView.cpp:293`), so nothing is covered; reasoned from the code, not separately tested |
| exhaustion: clip too narrow for a name between the handles | `labelPlateRect` returns an empty rect below `LabelMinWidth` = 24 px (`SampleClipView.cpp:120-131`); reasoned from the code, not separately tested |
| reconfiguration: fades moved inward, name elided to the strip | the plate is derived from `fadeHandleRect` of the clip's *shown* edits every paint, and the letters are `QFontMetrics::elidedText` of that strip; the warp/fade families (`SampleClipWarpEditTest`, `SampleClipWarpRefusalTest`, `ClipEditsMenuTest`) pass unchanged |
| muted clip (double-darkened body) | `labelPlateColour` walks the body away from the ink until 4.5:1; reasoned from the code, not separately tested |
| audio thread | none: `paintEvent` and the overlay painters are GUI-side; no render, play-handle or mixer code touched |
| supported platforms | Qt 5.15 / Qt 6 and MSVC: only `QFontMetrics`, `QColor::lighter/darker/lightness`, `std::min` — no Qt-6-only API (`horizontalAdvance` is already used at `ClipView.cpp:635`) |

## Commands and exit codes (this session's logs; log folder below)

| step | command | exit | log |
|---|---|---|---|
| reproduce, unfixed build | `QT_QPA_PLATFORM=offscreen python3 logs/drive_dwav_name.py build/zene logs/evidence/tone-440.wav logs/evidence/name-before.png` | **0** | `drive-before.log` |
| measure, unfixed | `python3 logs/measure_name_shot.py logs/evidence/name-before.png logs/evidence/name-before-crop.png 580 366 775 408` | **0** | `measure-before.log` (band `#1a2c42` = **1.39:1**) |
| RED build | `cmake --build build --target SampleClipContextMenuTest -j4` | **0** | `build-1-red.log` |
| RED test | `cd build/tests && ./SampleClipContextMenuTest aSelectedClipsNameStaysLegibleOverItsWaveform` | **1** | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene -j4` and `... --target SampleClipContextMenuTest -j4` | **0** | `build-2-green.log` |
| GREEN test | the same test run | **0** | `test-2-green.log` |
| the test's own family | `cd build/tests && ctest -R '^SampleClipContextMenuTest$' --output-on-failure` | **0** (1/1) | `test-3-family.log` |
| the wider clip family | `ctest -R '^(SampleClipContextMenuTest\|ClipWaveformEditTest\|TrackGripContrastTest\|DesignTokensTest\|ThemeContrastTest\|ClipEditsMenuTest\|SampleClipWarpEditTest\|SampleClipWarpRefusalTest)$'` | **0** (8/8) | `test-5-broad-family.log` |
| 4b red/green cycle | `bash logs/proof-4b.sh` (the six commands above, in order) | patch -R 0, build 0, **test 1**, patch 0, build 0, **test 0**, zene 0 | `4b-steps.log` |
| drive the fixed binary | `QT_QPA_PLATFORM=offscreen python3 logs/drive_dwav_name.py build/zene logs/evidence/tone-440.wav logs/evidence/name-after.png` | **0** | `drive-after.log` |
| measure, fixed | `python3 logs/measure_name_shot.py logs/evidence/name-after.png logs/evidence/name-after-crop.png 580 366 775 408` | **0** | `measure-after.log` (plate `#4a90e2` = **5.98:1**) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (`RESULT: PASS`, all eight rows PASS) | `gates-1.log` |
| accepted fix is not on this line | `git merge-base --is-ancestor 5c1b04f204 HEAD` | **1** | this session |

Screenshots (sha256 in `logs/sha256.log`): `logs/evidence/name-before.png`
`973310257184298eb154d8dc7364568e995f27d27a8ed37331b0f5eaee23bedb`, `name-before-crop.png`
`0701fbb3a03888984e2bd8cb63cafecfb4f6dddb7e1d767c4cea3cc635c07a77`, `name-after.png`
`c114b91e48542f98abf4371ceadfbd2206ec53c0c60ad241e94bba21bab2e09a`, `name-after-crop.png`
`53ed338cba63021cc9011e5261f25822849b9cc01ff7e7e8392b0d7797dc1141`. I opened both crops: the
"before" one shows the first letter behind the black fade-in square with the rest dark on the band, the
"after" one shows "tone-440" on its own light plate, clear of the handle.

## Registration, undo, realtime, project data

- `tests/upstream-modifications.txt` gains one line each for the inherited `src/gui/clips/SampleClipView.cpp`
  and `include/SampleClipView.h`; `include/SampleClipOverlays.h` and `src/gui/clips/SampleClipOverlays.cpp`
  are fork sources already in `tests/fork-sources.txt:1419` / `:2526`, and the test file is already
  registered (`:3270`). No new file.
- No command id, argument, result field or reversibility class changed: no `ControlCommandsSnapshot` canary
  moves, and undo is untouched (a paint change writes nothing).
- Nothing on the audio thread: `paintEvent`, `labelPlateColour` and the overlay painters are GUI-side only.
  No allocation, lock, wait or log was added to render code.
- Old projects load exactly as before: no reader, writer or project field changed. A clip's saved colour,
  fades, mute and name are read exactly as before; only what the clip's label *looks* like changed.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   `logs/4b-steps.log`: `git apply -R` exit 0, rebuild exit 0, run exit **1** (`FAIL! 'besideHandle == 0'
   ... 1 letters are drawn at or left of the fade-in handle (columns 2..6)`, `logs/4b-test-without-fix.log`);
   `git apply` exit 0, rebuild exit 0, run exit **0** (`logs/4b-test-with-fix.log`). `logs/fix.patch` is
   `git diff --` of the four product files only (222 lines, no test).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The WAV is written by the test
   (`writeConstantWave`), the clip's sample is installed through `SampleClip::setSampleFile`, the view is
   rendered synchronously with `QWidget::render` (`renderView`), and the state is driven with
   `selectableObject::setSelected` — the public call the clip's own mouse path makes. It contains no
   `QTest::qWait`, `sleep`, timer or thread; it reads only the image it rendered.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   `paintTextLabel` is untouched and still used by the MIDI, automation and pattern clip views; the sample
   clip was its fourth caller and the only one that changed. `fadeHandleRect` is now the single definition
   of the handle's square: `paintFades` draws through it, and `fadeHandleAt` takes its press from the same
   `handleX` (so the name's clearance and the handle's hit box agree). The muted and selected bodies go
   through `labelPlateColour` rather than a second rule. `git diff 050/m0-train-63 -- <the four product
   files>` (`logs/train63-vs-mine.diff`) shows my code equals the accepted train-63 fix except for that
   lane's `envelopeOutline` (gui-1201) hunks, which this line does not have and which this finding does not
   need.
4. **"No collateral damage: old projects and saved data still load as before; any limit or check you added
   does not hit other callers."** The diff has no reader, writer, project field, command, schema or undo
   step. `LabelMinWidth` is a local paint threshold, not a project limit, and it governs only this label.
   The eight clip/contrast tests pass unchanged (`test-5-broad-family.log`, 8/8, exit 0), including
   `TrackGripContrastTest`, `DesignTokensTest` and `ThemeContrastTest`, which measure the same clip body
   and theme.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."**
   Not applicable — the verdict is FIXED. The reproduction and the measured before-state are above; the
   accepted fix (`5c1b04f204`) is not an ancestor of this line (`git merge-base --is-ancestor` exit 1).

## Other findings

- A **muted** sample clip still dims its body by 150 (`SampleClipView.cpp:710`); the name now gets a
  readable plate there (the plate colour walks away from the ink), but the waveform itself keeps the
  deliberately dead muted look. That is the intended muted design, left alone.
- The `clip.select` control command sets control-surface state, not the arranger's selected body, so the
  driven screenshot cannot show the selected body the finding was captured in; the regression measures that
  state from the real widget's pixels instead.

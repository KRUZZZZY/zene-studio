FIXED

# Cluster gui-1129 — Selected sample waveform has too little contrast to see

GUI SWEEP 050/m0-train-56. Finding file:line (historical) `data/themes/zene/zene.qss:756`.

## Verdict: REAL, and fixed at the two causes the sweep named

The finding's own diagnosis holds and I measured it. `SampleClipView::paintEvent` paints the waveform
with the widget's foreground when the clip and its track have no colour of their own
(`src/gui/clips/SampleClipView.cpp:619`, `painter.pen()`), which the theme rule set to a **translucent
near-black** (`data/themes/zene/zene.qss:756`, `color: @base/190` before this change), and then darkened
that pen *again* when the clip is selected — the state a freshly dropped clip is in. The body is darkened
for selection at the same time, so the ink moved towards its own background twice.

Measured on the pixels a real `SampleClipView` draws (the regression's own numbers, dark palette, a
99 x 31 clip view at the test zoom — a small arrangement clip):

| state | drawn ink | drawn body | contrast |
|---|---|---|---|
| unselected, before | `#274365` | `#4a90e2` | **3.07:1** |
| selected, before | `#1a2c44` | `#316097` | **2.19:1** |

3:1 is WCAG 1.4.11's non-text minimum, the bar this repo already uses for rendered graphical objects
(`a11y::meetsComponentContrast`, `include/WcagContrast.h:75`; the same bar Q050-442 holds the track grip
to). The selected clip sat at 2.19:1 — the report's "no discernible waveform".

## The fix (two product files, three lines of behaviour)

- `data/themes/zene/zene.qss:754-761` — the sample clip's ink is the theme's clip-content ink,
  `@textOnAccent` (opaque), the same role the clip name (`qproperty-textColor`, line 737) and every
  overlay line are drawn with, and the role `DesignTokens` already declares against this body
  ("clip name on a sample clip", `src/gui/shell/DesignTokens.cpp:375`, 4.5:1, checked for the dark, light
  and high-contrast palettes by `DesignTokensTest` and `WorkspaceAccessTest`). It is used **only** as the
  sample clip's waveform pen: `painter.pen()` is read in one place, `SampleClipView.cpp:619`.
- `src/gui/clips/SampleClipView.cpp:602` — a selected clip's body darkens by **120**, not 150. At 150 the
  body of a selected clip is so dark that no single ink clears 3:1 on it (the maximum a near-black ink
  reaches at the 75 % coverage a 1-px antialiased stroke gets is 3.25:1, and the theme's ink is not pure
  black); at 120 the body stays a clear step darker than an unselected clip (selection still reads) and
  the ink clears the bar with margin. Muted clips keep their own 150 shade (`SampleClipView.cpp:598`).
- `src/gui/clips/SampleClipView.cpp:626-631` — the selected state no longer darkens the waveform's ink
  with the body it is drawn on (the inherited second half of the cause). A clip with its own colour keeps
  that colour, now on a body darkened away from it rather than with it.

After the fix, measured on the same drawn pixels:

| state | drawn ink | drawn body | contrast |
|---|---|---|---|
| unselected, after | `#1a2c42` | `#4a90e2` | **4.30:1** |
| selected, after | `#172639` | `#3e78bc` | **3.36:1** |

## Regression test

`tests/src/gui/TrackGripContrastTest.cpp:370` — `theSelectedSampleClipsWaveformIsLegible`, in the existing
rendered-contrast test for the area (it already starts the real application and measures real pixels with
`a11y::contrastRatio`). It builds a real `SampleTrack` + `SampleClip` with a quiet symmetric signal over
the bar, renders the real `SampleClipView` (`renderWidget`), finds the waveform's drawn band in the middle
column and holds **the drawn ink against the drawn body** to `a11y::meetsComponentContrast` (3:1) in both
states; the helper is `waveformInk` (`TrackGripContrastTest.cpp:203`) with the body read as the fill most
of the clip's interior is painted with (`surfaceUnder`, the file's existing helper — so the stroke's
antialiased fringe and the border are not mistaken for the body). Deterministic: it injects the sample
buffer, drives selection through `selectableObject::setSelected` (the same call the clip's own mouse path
makes), and uses no timers, sleeps or waits on wall-clock time.

## Commands and exit codes (all from this session's logs; log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-drag-a-sample-into-the-song-edit-34b5e30a245f.r1/logs`)

| step | command | exit | log |
|---|---|---|---|
| RED/GREEN without the product patch | `git apply -R fix.patch` then `cmake --build build --target TrackGripContrastTest -j4` then `./TrackGripContrastTest theSelectedSampleClipsWaveformIsLegible` | patch 0, build 0, **test 1** | `4b-steps.log`, `4b-build-without-fix.log`, `4b-test-without-fix.log` |
| GREEN with the patch | `git apply fix.patch` then the same build and run | apply 0, build 0, **test 0** | `4b-steps.log`, `4b-build-with-fix.log`, `4b-test-with-fix.log` |
| test family, with the fix | `cd build/tests && ctest -R '^TrackGripContrastTest$' --output-on-failure` | **0** | `test-13-family-with-fix.log`, `test-14-final.log` |
| theme tokens and theme CSS, with the fix | `cd build/tests && ctest -R '^(ClipWaveformEditTest|DesignTokensTest|ThemeContrastTest)$' --output-on-failure` | **0** | `test-9-family.log` |
| `zene` builds with the fix | `cmake --build build --target zene -j4` | **0** | `build-10-zene.log`, `build-14-final.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (`RESULT: PASS`) | `gates-2.log` |
| shell screenshot driver | `QT_QPA_PLATFORM=offscreen ZENE_TESTS=<worktree>/tests python3 <logs>/drive_sample_clip_screenshot.py <worktree>/build/zene <logs>` | **0** | `screenshot-driver.log` |

`logs/fix.patch` (in the log folder) is `git diff -- data/themes/zene/zene.qss
src/gui/clips/SampleClipView.cpp`: the product hunks only, no test. The RED run's own failure line:

```
FAIL!  : TrackGripContrastTest::theSelectedSampleClipsWaveformIsLegible() 'a11y::meetsComponentContrast(selected.ink, selected.body)' returned FALSE. (waveform #274365 on body #4a90e2 = 3.07:1 (band from row 12)  /  selected: waveform #1a2c44 on body #316097 = 2.19:1 (band from row 12))
```

and the GREEN run's measurement line:

```
QINFO  : TrackGripContrastTest::theSelectedSampleClipsWaveformIsLegible() SAMPLE CLIP WAVEFORM CONTRAST: waveform #1a2c42 on body #4a90e2 = 4.30:1 (band from row 12)  /  selected: waveform #172639 on body #3e78bc = 3.36:1 (band from row 12)
```

## GUI harness / screenshot

The change is paint-only in `src/gui/clips/SampleClipView.cpp`: it adds no command, menu entry or
gesture, so no GUI entry point changed. The shell was still driven over the control socket on the real
binary (`track.add` -> `sample.generate` -> `arrangement.zoom`/`arrangement.scroll` -> `clip.set_gain`
-18 dB -> `clip.select` -> `window.screenshot`, log `screenshot-driver.log`, exit 0):
`logs/sample-clip-selected.png` (1600 x 1000, sha256
`2efc257b18a42b617d9e05e9a18d522e85eab59e529e90c961c95f8ba06ebbf8`) shows the generated sample clip at
bar 1 with its waveform drawn as a visible band (`#1a2c42` on `#4a90e2`) across the clip. What that
screenshot does **not** show is the clip view's own selected paint: over the socket a clip can be
"selected" only as control-surface state (`clip.select` is documented as "Control-surface state, not
project state"), and the arranger's selected body is set by a mouse click on the clip, which the socket
cannot make. That state is covered by the regression test's own measurement above (2.19:1 -> 3.36:1).

## Registration, undo, realtime, project data

- `tests/upstream-modifications.txt` gains one ledger line for the inherited
  `src/gui/clips/SampleClipView.cpp` change; the theme file and the test file were already registered,
  and no new file is added.
- No command id, argument, result field or reversibility class changed: no `ControlCommandsSnapshot`
  canary moves, and nothing here touches undo (a paint change writes nothing).
- Nothing on the audio thread: `paintEvent`, `SampleThumbnail` and the theme are GUI-side only. No
  allocation, lock, wait or log was added to render code.
- Old projects load exactly as before: no reader, writer or project field changed. A saved clip colour,
  mute state and selection still load as they did; only what the clip *looks* like changed.

## Self-check

Answers to `submit_check.py`'s five ASK items (that run: `python3 submit_check.py <worktree>
gui-1129-...` -> `RESULT: PASS - submit`, exit 0, log `submit-1.log`; the re-run after this section was
written is `submit-2.log`).

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Done exactly as the procedure asks, with `logs/fix.patch` = `git diff -- data/themes/zene/zene.qss
   src/gui/clips/SampleClipView.cpp` (product hunks only). Reverted (`git apply -R`, exit 0), rebuilt
   (`cmake --build build --target TrackGripContrastTest -j4`, exit 0), ran
   `./TrackGripContrastTest theSelectedSampleClipsWaveformIsLegible` -> **exit 1** with
   `'a11y::meetsComponentContrast(selected.ink, selected.body)' returned FALSE ... 2.19:1`
   (`4b-test-without-fix.log`). Re-applied (`git apply`, exit 0), rebuilt (exit 0), ran the same -> **exit
   0**, `3.36:1` (`4b-test-with-fix.log`). The step log with every exit code is `4b-steps.log`.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."**
   The test injects everything it measures: the sample buffer is built in the test (`SampleFrame(±0.25)`
   over one bar) and installed with `SampleClip::setSampleBuffer`, the view is rendered synchronously with
   `renderWidget` (`QWidget::render`, no event loop wait), and the state is driven through
   `selectableObject::setSelected`, the public call the clip's own mouse path makes. It contains no
   `QTest::qWait`, `sleep`, timer, thread or `processEvents` loop, and reads only the image it rendered.
   (`TrackGripContrastTest`'s other slots do use `QTest::qWait` for the queued track-view creation; this
   slot creates its own clip and waits only on `QCoreApplication::processEvents()` for the queued
   `createClipView`, then asserts the view exists.)
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   `painter.pen()` is read in exactly one place in the widget (`SampleClipView.cpp:619`), so the theme's
   `color:` for `lmms--gui--SampleClipView` has no other consumer; `SampleClipView` is the only view that
   paints a thumbnail with the widget pen (`SampleThumbnail::visualize` is also used by the browser
   preview and the sample editor, which were not touched). The theme's other clip rules still set their
   own ink (`MidiClipView`, `AutomationClipView`, `PatternClipView`), and `ClipView::getColorForDisplay`
   — the sibling body-colour path — was deliberately **not** adopted here: it returns the clip's own
   colour for a coloured clip, and the waveform is drawn in that same colour, which would make a painted
   track's waveform invisible; instead the selected darkening is a local, gentler step and the ink keeps
   its colour. The selected/muted branches remain mutually consistent (muted keeps its 150 shade and its
   dead-looking ink; a selected clip is no longer darkened twice). Other palettes: the light palette's
   clip body is dark and its `textOnAccent` is white, so both states are stronger there (the theme's
   declared pair "clip name on a sample clip" is checked for all three palettes by `DesignTokensTest` and
   `WorkspaceAccessTest`, which still pass — `test-9-family.log`).
4. **"No collateral damage: old projects and saved data still load as before; any limit or check you added
   does not hit other callers."**
   No reader, writer, project field, command, schema, undo step or realtime path changed: the diff is a
   theme colour, two paint expressions and a test. A clip's saved colour, mute and selection are read
   exactly as before (`Clip::color()`, `Track::color()`, `Clip::isMuted()` untouched), so old projects
   load and render with the same state; only the drawn ink and the selected body's shade changed. No new
   limit or check was added anywhere. The three neighbouring suites that read the theme or measure clip
   painting pass unchanged (`DesignTokensTest`, `ThemeContrastTest`, `ClipWaveformEditTest` — 3/3, exit 0,
   `test-9-family.log`), and the theme rule this change touches is now *measured* by
   `DesignTokensTest::theGeneratedStylesheetIsAA` (it was skipped before, because the old value resolved
   to `rgba()`): `color: #0a0b0d` on `background-color: #4a90e2` is 6.5:1, above the 4.5:1 bar.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."**
   Not applicable — the verdict is FIXED, and the measured before-state is in this report
   (3.07:1 unselected, 2.19:1 selected on the drawn pixels of the real widget).

## Other findings

- The same "darken the ink with the body" pattern still exists for a **muted** sample clip
  (`SampleClipView.cpp:598` and 623-628): a muted clip's waveform is deliberately dead-looking, and on
  the muted body the ink reaches about 1.6:1. That is the intended muted look (all clip kinds dim their
  content when muted), so I left it; if muted clips must also keep 3:1 it is a separate unit.
- A clip on a track with its own colour draws its waveform in that colour
  (`SampleClipView.cpp:619`), so a near-black custom track colour will still produce a low-contrast
  waveform — a user-chosen colour, out of this finding's scope, and the same exposure `MidiClipView`
  has with a custom track colour.

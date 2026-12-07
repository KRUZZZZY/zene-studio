FIXED

Cluster `gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6`: the AudioFileProcessor
view's ATTACK / RELEASE / VOICES captions were painted straight on the artwork.

## Decision: REAL

The finding is real, and the measurement is worse than "ugly": all three captions sat under the
WCAG AA text minimum of 4.5:1, and ATTACK sat on a near-white graphic.

- `plugins/AudioFileProcessor/AudioFileProcessorView.cpp:252` is `paintEvent`. It draws the artwork
  first (`:256-257`), then the file name (`:283`), then, before this fix, the three captions at
  `:285-288` with one pen for all three: `p.setPen(QColor(200, 200, 200))` and
  `p.drawText(6, 59, tr("ATTACK"))`, `drawText(48, 59, ...)`, `drawText(96, 59, ...)`. Nothing is
  painted behind them, so every caption is composited on whatever the artwork has in that row.
- The artwork (`plugins/AudioFileProcessor/artwork.png`, 250 x 250, used 1:1) has its note graphic
  in exactly that row: for the caption band (y 51..60) columns 0..48 average luminance 201..218 of
  255 (max 255), while columns 48..140 average 68..74. So ATTACK was light grey on a near-white
  graphic, and RELEASE / VOICES were light grey on mid grey.
- Measured from the rendered view by the new regression, with the fix reverted (see the RED run
  below): `ATTACK ... 1.35:1 between ink #ffffff and backdrop #d8dfe0`,
  `RELEASE ... 3.88:1 between ink #b8b8b8 and backdrop #535353`,
  `VOICES ... 3.77:1 between ink #b4b4b4 and backdrop #525252`. All three are below 4.5:1; ATTACK is
  effectively invisible (the RED screenshot shows "TACK" ghosted into the note).
- The finding's line number moved: 286 is now the first comment line of the caption block; the
  drawing is at `:294-296`.

## The fix

`plugins/AudioFileProcessor/AudioFileProcessorView.cpp:285-296` — the captions get a strip of their
own instead of the artwork showing through:

```
p.fillRect(QRect(2, 51, 139, 10), tokens::palette().panel);
p.setPen(tokens::palette().textMuted);
```

plus `#include "DesignTokens.h"` at `:36`. Nothing moves: the three captions stay at x 6 / 48 / 96
with baseline 59, every control keeps its geometry, the file-name caption and the artwork are drawn
exactly as before outside the 139 x 10 strip. The strip stops at y 60, above the knobs (y 62) and
the voice-limit box (y 63), and starts at y 51, below the artwork's title, so it clips neither the
title nor a control.

The colours are the theme's own caption pair — `textMuted` "secondary text, captions, units"
(`include/DesignTokens.h:64`) on `panel` — which `tokens::contrastPairs()` lists as "muted text on
panel" at 4.5:1 (`src/gui/shell/DesignTokens.cpp:352`) and `DesignTokensTest` /
`WorkspaceAccessTest::theLightPaletteIsAA` hold for the dark, high-contrast and light palettes.

Measured from the rendered view with the fix in place: ATTACK 6.19:1, RELEASE 5.82:1, VOICES
5.50:1 (log `test-8-green-verbose.log`).

## Regression test

`tests/src/gui/AudioFileProcessorViewTest.cpp`, case `captionsSitOnALegibleBackdrop`: it loads the
build's real `audiofileprocessor` module, creates the real view through
`Instrument::createView()`, gives it the size the instrument window gives it (`sizeHint()`,
250 x 250), renders it with `view->grab()` and, for each caption, computes the cell its glyphs
occupy from the same font the view paints with (`gui::adjustedToPixelSize(font(), SMALL_FONT_SIZE)`,
cap-height rows), then measures that cell's pixels: the backdrop is the cell's median pixel, the ink
its 95th percentile, and `a11y::contrastRatio(ink, backdrop)` must reach 4.5:1, with at least 8
pixels standing off the backdrop so a cell cannot pass by having no text in it. It fails pre-fix
because the artwork's own pixels are the backdrop; it passes post-fix because the strip is.

Registration: `tests/CMakeLists.txt` (the `LMMS_TESTS` list, the `LMMS_TEST_PLUGIN_DIR` list and an
`add_dependencies(... audiofileprocessor)`), `tests/fork-sources.txt` (fork-NEW test source, with
its reason), `tests/all-sources.txt` (regenerated in sorted place) and a
`tests/upstream-modifications.txt` entry for the inherited view file.

## Commands and their EXIT codes (all logs in the run's `logs/` folder)

| Step | Command | EXIT | Log |
|---|---|---|---|
| Configure (new test target) | `cmake --build build --target rebuild_cache` | 0 | `cmake-2-rebuild-cache.log` |
| Build, pre-fix | `cmake --build build --target AudioFileProcessorViewTest -- -j4` | 0 | `build-3-red.log` |
| RED, pre-fix test | `cd build/tests && ZENE_GUI_SHOT_DIR=.../logs/red-shot ctest -R '^AudioFileProcessorViewTest$' --output-on-failure` | 8 | `test-1-red.log` |
| Build, fixed | `cmake --build build --target zene AudioFileProcessorViewTest -- -j4` | 0 | `build-6-green-final.log` |
| GREEN, fixed | `... ctest -R '^AudioFileProcessorViewTest$' --output-on-failure` | 0 | `test-4-green-final.log` |

### Step 4b — the test fails without the product change and passes with it

`bash logs/proof-4b.sh`, transcript `logs/proof-4b.log`:

1. `git diff -- plugins/AudioFileProcessor/AudioFileProcessorView.cpp > logs/fix.patch` — EXIT 0
   (28 lines; `fix.patch` now matches the committed tree).
2. `git apply -R logs/fix.patch` — EXIT 0.
3. `cmake --build build --target AudioFileProcessorViewTest -- -j4` — EXIT 0
   (`build-7-red-reversed.log`).
4. `cd build/tests && ctest -R '^AudioFileProcessorViewTest$' --output-on-failure` — **EXIT 8**
   (`test-6-red-reversed.log`), `FAIL! : ... 'problems.isEmpty()' returned FALSE. (ATTACK: 1.35:1
   between ink #ffffff and backdrop #d8dfe0 (1 pixels off it); RELEASE: 3.88:1 ...; VOICES: 3.77:1
   ...)`.
5. `git apply logs/fix.patch` — EXIT 0.
6. `cmake --build build --target zene AudioFileProcessorViewTest -- -j4` — EXIT 0
   (`build-8-green-restored.log`).
7. `cd build/tests && ctest -R '^AudioFileProcessorViewTest$' --output-on-failure` — **EXIT 0**
   (`test-7-green-restored.log`).
8. `./AudioFileProcessorViewTest` from `build/tests` — EXIT 0 (`test-8-green-verbose.log`), with the
   three measured ratios quoted above.

### Neighbours

`ctest -R '^(AudioFileProcessorViewTest|AudioFileProcessorWaveViewTest|AudioFileProcessorPlayheadTest|SamplerTakeGuiTest|SamplerTakeTest|SamplerEnvelopeTest|SamplerVoiceReuseTest)$'`
from `build/tests` on the committed tree — EXIT 0, 7/7 passed (`test-12-family-final-tree.log`).

`ctest -R '^(DesignTokensTest|ControlCommandsSnapshot)$'` — EXIT 0, 2/2 passed
(`test-11-tokens-snapshot.log`): the theme pair the fix relies on still meets its minimum, and no
control command was added.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — EXIT 0,
`RESULT: PASS` (`gate-feature-check.log`):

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

`bash tests/all-sources-reproduce.sh` — EXIT 0, `REPRODUCES` (`gate-all-sources.log`).
`bash tests/fork-sources-gate.sh` — EXIT 0, `PASS: every tracked source in scope is registered`
(`gate-fork-sources.log`). `bash tests/no-upstream-regression-gate.sh` — EXIT 0, `PASS: every change
to upstream-inherited code ... is declared` (`gate-upstream.log`).

## Evidence files

- `logs/red-shot/audio-file-processor-captions.png` — the view as it was:
  sha256 `7b4ab56b6b3628407223b174fbff56841aa23bdcd1f60dd1083f20d056450a12`.
- `logs/green-shot/audio-file-processor-captions.png` — the view after the fix:
  sha256 `2fe808cf82e5b7351d107b1b76b59e282fe779f4cb5f687ef21c2e36bf88d8eb`.
  Both are written by the test itself (`ZENE_GUI_SHOT_DIR`) from the widget it rendered; the
  `*-4x.png` crops beside them are magnified views of the caption row.
- `logs/fix.patch` — the product diff, sha256
  `e7af016fdeccb5453709ddc107948cddfa0b4ac38f2a4edab83846c36645b0d8`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Step 4b above: reverted → build EXIT 0, ctest **EXIT 8** (`test-6-red-reversed.log`); re-applied →
  build EXIT 0, ctest **EXIT 0** (`test-7-green-restored.log`). The pre-fix failure names all three
  captions with their measured ratios (1.35:1, 3.88:1, 3.77:1).
- **The test is deterministic: no wall-clock timing, sleeps or races (the seam it uses).** The test
  reads no clock and sleeps nowhere. Its inputs are the product's own static artwork pixmap
  (`PLUGIN_NAME::getIconPixmap("artwork")`, compiled in), the view's own font metrics, and the fixed
  widget size the product gives the view (`InstrumentViewFixedSize::sizeHint()`, 250 x 250). It uses
  one synchronisation step that is not a timer: `QTest::qWaitForWindowExposed(&host)` plus
  `QApplication::processEvents()`, the same pair `BitInvaderViewLengthTest` uses, before
  `view->grab()`. Nothing depends on animation, audio or another thread — the paint handler is pure.
- **The fix is at the cause and complete: every caller and sibling checked and consistent.** The
  captions have exactly one producer: `AudioFileProcessorView::paintEvent`. Their three strings
  appear nowhere else in built code (the only other copy is
  `tests/reference/AudioFileProcessor/AudioFileProcessorView.cpp`, the frozen verbatim upstream file
  kept for A/B comparison, which is not compiled). The paint handler has no other branch, and the
  strip is painted on every paint, so there is no path that skips it. Siblings checked: the file-name
  caption at `:283` is white text on the artwork's own dark strip (y 88..100, mean luminance 26..31)
  and needed no strip; the waveform's own captions are drawn inside `AudioFileProcessorWaveView`,
  which paints its own graph background first; other plugins label their knobs through
  `Knob(..., tr("ATTACK"), SMALL_FONT_SIZE)` (e.g. `plugins/DynamicsProcessor/DynamicsProcessorControlDialog.cpp:74`),
  which draws the label inside the knob's own rectangle and never on artwork — a mechanism this view
  does not use, and the fix keeps its fixed caption row instead of re-laying the view out.
- **No collateral damage.** Nothing moved: all three captions keep their coordinates, the knobs, the
  interp box, the LCD and the wave view keep theirs, and the strip (y 51..60, x 2..140) overlaps no
  child widget (the knobs start at y 62, the voice box at y 63, the interp box at x 142). No project
  data, no saved-state path and no model is touched — the change is painting only. No limit or check
  was added, so nothing can reject a caller. The artwork and every other pixel outside the strip are
  unchanged (the two screenshots differ only in the caption row). The colours are theme tokens, so
  the light and high-contrast palettes get their own contrast-checked pair rather than a fixed grey;
  `DesignTokensTest` and `WorkspaceAccessTest::theLightPaletteIsAA` hold every palette's pairs to
  4.5:1 and both pass. `ControlCommandsSnapshot` passes: no control command was added, and nothing
  new runs on the audio thread (the change is in a GUI paint handler).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED.

## Other findings

- `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative sizes (0,-32)` is logged as a
  warning when the AudioFileProcessor view is created inside the real application
  (`test-8-green-verbose.log`). It comes from `gui::PositionLine` in the instrument-track window,
  not from this view's paint code, and it predates this change; not touched here.
- `tests/reference/AudioFileProcessor/AudioFileProcessorView.cpp` still holds upstream's caption
  code. That is by design (frozen verbatim copies for A/B comparison), so it was left alone.

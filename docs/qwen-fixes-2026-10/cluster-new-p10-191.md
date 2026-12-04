FALSE-POSITIVE

# Cluster new-p10-191: a legacy LED checkbox caption is not clipped, and the box it gets never falls below it

**Verdict: FALSE-POSITIVE.** The code the finding points at is exactly where it says it is, and the
asymmetry it describes is real: the width allows for the caption font (`src/gui/widgets/LedCheckBox.cpp:111-114`)
and the height does not (`:116`), and the caption is painted in a rect of the same LED height (`:147-149`).
What the finding names as the trigger - "the caption font is taller than the LED bitmap" - is not
reachable in anything this branch ships, and the consequence it names, "glyphs are clipped vertically",
does not happen: measured with the same `QFont` construction the product uses, the painted caption's line
box is **12 px** in a box that is **14 px** tall, and rendering the product's own rect gives ink identical
to an unclipped reference for every real caption tried. There is no product change, and no regression
test can be written for it: the one-line change the finding asks for (`height = max(LED height, caption
height)`) evaluates to `max(14, 12) = 14` with the shipped tokens, so it changes no pixel in any shipped
configuration and a test that asserted the fix would pass on the unchanged code.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | Legacy mode sizes the widget by the LED bitmap alone, and paints the caption in that same height | `src/gui/widgets/LedCheckBox.cpp:116` (`int const height = m_legacyMode ? m_ledOffPixmap.height() : qMax(m_ledOffPixmap.height(), fm.height());`), `:147-149` (`p.setFont(tokens::font(tokens::TextRole::Caption));` then `p.drawText(QRect(m_ledOffPixmap.width() + 3, 0, width(), m_ledOffPixmap.height()), Qt::AlignVCenter | Qt::AlignLeft, text());`) | The asymmetry the finding describes is present. The non-legacy sibling at `:116` does include the font height, so legacy is the odd path. |
| E2 | The box is 14 logical pixels tall, in every shipped theme | `data/themes/classic/led_off.png` and `data/themes/default/led_off.png` are both **16 x 14**; `src/gui/widgets/LedCheckBox.cpp:96` loads it with `embed::getIconPixmap("led_off")`, which falls through to `artwork:` + the name (`src/gui/embed.cpp:97-100`) because `src/gui/shell/ShellIcons.cpp:106-276` (`legacyTable()`) has no `led_*` entry (the only line in that file containing "led" is `:319`, `pal.textDisabled`) | The box height is a constant of the shipped artwork: 14. It is not scaled by the interface zoom either - the artwork is a plain 1x pixmap, so `QPixmap::height()` is 14 logical at every scale. |
| E3 | The painted font's line box is 12 px, not 14+ | `src/gui/shell/DesignTokens.cpp:325` (`pixels{10, 11, 12, 14, 20}`), `:328-333` (Caption = 10 px, `PreferNoHinting`, `PreferAntialias`, `Medium`); the family at `:306-321` is the bundled Inter from `data/fonts/` | Measured with that exact construction: `height=12 ascent=10 descent=2`, `pixelSize=10` (`measure-1-caption-metrics.log`). 12 <= 14, so `AlignVCenter` centres a 12 px line in a 14 px box with 1 px above and below. |
| E4 | The relation cannot change with the interface zoom | `src/gui/Appearance.cpp:200-203` (the one global zoom is handed to Qt as `QT_SCALE_FACTOR`), `src/gui/shell/DesignTokens.cpp:328` | Font pixel sizes are logical units: at `QT_SCALE_FACTOR` 0.5, 1, 1.5, 2 and 3 the same font reports `height=12 ascent=10 descent=2` every time (`measure-3-scale-invariance.log`). Text and widget scale together, so the 12-in-14 relation is scale-invariant. |
| E5 | The caption's ink is not clipped in the product's rect | `src/gui/widgets/LedCheckBox.cpp:149` (the rect the product draws in) | A probe drawing that exact rect (`QRect(pixmapWidth + 3, 0, width(), pixmapHeight())` = x 19, height 14) with the caption font, against the same text in a roomy rect, gives an identical pixel count and identical glyph rows for nine real captions ("Interpolation", "Normalize", "Link Channels", "Invert", "Rate enabled", "Quick", "Depth enabled", "Jumpy", "yap"): ink rows 3..13 in the 14 px box, never row 0 or 13-only truncation (`measure-2-caption-render.log`). |
| E6 | The fallback family is no taller | `src/gui/shell/DesignTokens.cpp:318` (`return found.isEmpty() ? QStringLiteral("sans-serif") : found;`) | With the bundled faces absent, `sans-serif` at 10 px resolves to Noto Sans here: `height=14` - exactly the box, still no clipping; DejaVu Sans and Liberation Sans are 11 (`measure-4-fallback-fonts.log`). |
| E7 | No caller shrinks the widget afterwards | `src/gui/widgets/LedCheckBox.cpp:118` (`setFixedSize(width, height)`); `src/gui/Controls.cpp:99-105` is the in-tree product path that puts a `LedCheckBox` in a layout and sets only its model (the file's only `setFixedSize` is the combo's, `:77`) | The size computed at `:116` is the size that is painted; a layout cannot shrink or grow a fixed-size widget. |

**What would make it real.** The symptom needs a caption whose line box exceeds the box: either a Caption
token at a pixel size whose line box is over 14 (Inter at 12 px is 15, measured in
`measure-1-caption-metrics.log`), or a theme whose `led_off.png` is shorter than 12 px. Neither exists
here: the shipped faces and both shipped themes are fixed, and no setting or preference changes either.
A user-supplied theme (`paths/theme`, `src/core/ConfigManager.cpp:526-540`) with a shorter `led_off.png`
is the only reachable way, and that is theme artwork defining its own indicator size - a design choice of
the legacy mode, not a defect of this code path.

## Why no product change, and what the change would be

`max(14, 12) = 14`: including the caption height as the finding asks changes the widget's height in no
shipped configuration, so no test can fail without it (a test asserting "the box is at least the caption's
line box" passes today, 14 >= 12) and no screenshot can show a difference. Reporting FIXED on that basis
would be a fix whose regression test proves nothing. For a reviewer who wants the latent assumption
written down as defence in depth, the complete change needs **both** places - growing the widget alone
leaves the caption painted in the old rect, because `:149` also uses `m_ledOffPixmap.height()`:

```cpp
// src/gui/widgets/LedCheckBox.cpp:116
int const height = m_legacyMode
    ? std::max(m_ledOffPixmap.height(), QFontMetrics(tokens::font(tokens::TextRole::Caption)).height())
    : qMax(m_ledOffPixmap.height(), fm.height());
// :149
p.drawText(QRect(m_ledOffPixmap.width() + 3, 0, width(), std::max(height(), p.fontMetrics().height())),
    Qt::AlignVCenter | Qt::AlignLeft, text());
```

That is a robustness change, not a bug fix, so I did not make it. This is the same shape as the accepted
`cluster-new-p15-262` FALSE-POSITIVE: the code's gap is real, the configuration that would show it is not
one the product ships.

## Test matrix

There is no product change, so the matrix below is what was actually driven to reach the verdict; every
row is one of the logs in `measure-1` .. `measure-5`.

| Path | What was covered | Result |
|---|---|---|
| Normal | nine real legacy captions rendered in the product's own rect (x 19, height 14, `AlignVCenter | AlignLeft`, caption font) | ink identical to a roomy reference, identical pixel counts (`measure-2-caption-render.log`) |
| Failure (the finding's "when") | a caption line box taller than the box | not reachable: 12 vs 14 with the bundled Inter; 14 vs 14 if Inter is missing (`measure-1`, `measure-4`) |
| Exhaustion | not applicable - the finding adds no limit, and the widget is fixed-size (`:118`) | n/a |
| Reconfiguration | the interface zoom, 0.5 / 1 / 1.5 / 2 / 3 | caption line box stays 12, box stays 14 (`measure-3-scale-invariance.log`) |
| Audio thread | no product file changed; nothing here runs during a period | n/a |
| Supported platforms | the probe uses `QGuiApplication` + `QFont`/`QFontMetrics`/`QPainter::drawText`, all Qt 5.15 API; no Qt-6-only call, no POSIX path, no `windows.h` | Qt 6.12 on this box |

## Commands and results

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-191.r1/logs`. All commands ran in the
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-191`. Probe
sources are kept beside their logs in `logs/probe/`.

| Step | Command | Result |
|---|---|---|
| Caption font metrics, built from the token's own construction | `cd logs/probe && c++ -std=c++20 -fPIC main.cpp -o metrics-probe $(pkg-config --cflags --libs Qt6Gui) && QT_QPA_PLATFORM=offscreen ./metrics-probe > ../measure-1-caption-metrics.log 2>&1` | `BUILD_EXIT=0`, `RUN_EXIT=0`; `px=10 h=12 ascent=10 descent=2 ... px=12 h=15` |
| Render the product's rect against an unclipped reference | `cd logs/probe && c++ -std=c++20 -fPIC paint.cpp -o paint-probe $(pkg-config --cflags --libs Qt6Gui) && QT_QPA_PLATFORM=offscreen ./paint-probe > ../measure-2-caption-render.log 2>&1` | `BUILD_EXIT=0`, `RUN_EXIT=0`; nine captions `clipped=no` |
| Zoom invariance | `cd logs/probe && c++ -std=c++20 -fPIC scale.cpp -o scale-probe $(pkg-config --cflags --libs Qt6Gui)` then `QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR=<0.5|1|1.5|2|3> ./scale-probe > ../measure-3-scale-invariance.log 2>&1` | `BUILD_EXIT=0`; five runs, `RUN_EXIT=0` each; `caption height=12` at every scale |
| Fallback family | `cd logs/probe && c++ -std=c++20 -fPIC sans.cpp -o sans-probe $(pkg-config --cflags --libs Qt6Gui) && QT_QPA_PLATFORM=offscreen ./sans-probe > ../measure-4-fallback-fonts.log 2>&1` | `BUILD_EXIT=0`, `RUN_EXIT=0`; `sans-serif resolved=Noto Sans height=14` |
| Asset sizes, the icon-override table and the cited lines | `bash` block over `data/themes/*/led_off.png`, `src/gui/shell/ShellIcons.cpp`, `src/gui/widgets/LedCheckBox.cpp`, `src/gui/shell/DesignTokens.cpp` → `measure-5-assets-and-code.log` | `EXIT=0`; `16x14` for both themes; no `led_*` row in `legacyTable()` |
| Gates (unchanged tree, before this report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1-before-report.log 2>&1` | `GATE_EXIT=0`, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |
| Gates (with this report committed) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-2-after-report.log 2>&1` | `GATE_EXIT=0`, `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-191 > $L/check-1.log 2>&1` | `EXIT=0`, `RESULT: PASS - submit` |

Procedure step 4b (`git diff -- <product files> > fix.patch`, `git apply -R`, rebuild, RED/GREEN) does not
apply: there is no product change to revert.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is
  no product change, so there is no regression test to revert. I did not write one because the change the
  finding asks for is a no-op for every shipped configuration (`max(14, 12) = 14`, E2/E3), so the test
  would pass on the unchanged code and prove nothing - the very send-back this rule exists to prevent.
  The measurements in `measure-1` .. `measure-5` are what the verdict rests on.
- **The test is deterministic.** No test was added. The measurements are `QFontMetrics` values and
  `QPainter::drawText` output for fixed strings at a fixed size on the offscreen platform - no timing, no
  sleeps, no threads, no files. `measure-3` varies only `QT_SCALE_FACTOR`, which is an input, not a race.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix. For the record, the
  siblings were walked: the non-legacy path already includes the font height (`:116`), the pixel indicator
  is drawn in the LED rect (`:146`) and the non-legacy text in the widget rect (`:156-159`); the only
  in-tree product construction path (`src/gui/Controls.cpp:99-105`) leaves the fixed size alone (`:77` is
  the combo's own `setFixedSize`), and no product file resizes a `LedCheckBox` afterwards.
- **No collateral damage.** Only this report is committed. Old projects, saved data and artwork are
  untouched: nothing reads a size from a project, and no limit or check was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `src/gui/widgets/LedCheckBox.cpp:116` (legacy height = LED height), `data/themes/{classic,default}/led_off.png`
  (16 x 14), `src/gui/shell/ShellIcons.cpp:106-276` (no `led_*` override, so the 14 stands),
  `src/gui/shell/DesignTokens.cpp:325-333` (Caption = 10 px Inter Medium) with its measured line box of 12
  (`measure-1-caption-metrics.log`), and the unclipped render of the product's own rect
  (`measure-2-caption-render.log`). The trigger the finding names is therefore never met.

## Other findings

- The **horizontal** sibling (`src/gui/widgets/LedCheckBox.cpp:111-114`) is, by the same measurement, also a
  no-op under the shipped tokens: the caption font's advance for "Interpolation" is 60 px at 10 px, the
  widget font's is 71 px at 12 px (`measure-1-caption-metrics.log`), so `std::max(...)` always picks the
  value the code used before `da48346fe1`. It only matters if a caller sets a smaller font on the widget.
  It is not this finding, and I left it alone.
- The legacy checkbox is **14 logical pixels tall** (its LED box is 16 x 14), under the 24 px click target
  the shell holds its own controls to (`include/DesignTokens.h:118-128`, `size::target`; `LedCheckBox`
  never consults `tokens::tapTargetSize()`). That is a real accessibility gap in the same widget,
  unrelated to caption clipping, and out of scope for this finding.
- Tests that construct a `LedCheckBox` without a `GuiApplication` have no `artwork:` search path (it is
  added at `src/gui/GuiApplication.cpp:148-150`, or by a test itself as
  `tests/src/core/PluginLogoResourceTest.cpp:93-95` does), so `embed::getIconPixmap` falls back to its 1 x 1
  error pixmap (`src/gui/embed.cpp:111-114`) and such a widget is sized by it. No product effect, but any
  future widget test that assumes the real LED size must add those paths first.

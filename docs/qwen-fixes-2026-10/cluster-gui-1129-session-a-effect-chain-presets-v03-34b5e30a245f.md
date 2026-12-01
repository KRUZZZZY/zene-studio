FIXED

# cluster gui-1129-session-a-effect-chain-presets-v03-34b5e30a245f - "Effect card background draws a large wand over its controls"

## Verdict

REAL, and fixed at the cause. The effect card's background bitmap (`effect_plugin`, the inherited
214 x 57 card art) was listed in the shell icon table as the Lucide glyph `wand-sparkles`, so
`shellicons::legacyPixmap` rendered a wand into a 214 x 57 canvas - a 57 px glyph - and
`EffectView::paintEvent` painted it at (0, 0) behind the card's own W/D knob, DECAY knob and
Controls button. Reproduced from the real binary before the change: `logs/before-card.png`
(the crop of `logs/effect-card-before.png`) shows the wand across the knobs and cutting into the
Controls button.

## Evidence

- The mapping: `src/gui/shell/ShellIcons.cpp` had `{"effect_plugin", "wand-sparkles"}` in
  `legacyTable()` (historical line 158; the same table now starts at `ShellIcons.cpp:106`).
- The sizing: `src/gui/shell/ShellIcons.cpp:376-390` (`legacyPixmap`) renders the glyph into
  `QImageReader("artwork:" + name).size()` when the caller passes no size, and the artwork is
  `data/themes/default/effect_plugin.png` = 214 x 57 (PNG IHDR), i.e. the whole card.
- The painter: `src/gui/EffectView.cpp:52` takes `m_bg` from `embed::getIconPixmap("effect_plugin")`
  and `src/gui/EffectView.cpp:230` does `p.drawPixmap( 0, 0, m_bg )` - no scaling - on a widget
  fixed to 215 x 60 (`include/EffectView.h:64-65`).
- The route: `src/gui/embed.cpp:97` asks the icon set first and only falls through to
  `artwork:` (line 100) when it answers null, which is exactly what the fix restores.
- The same cause, same family: `envelope_graph`, `lfo_graph` and `output_graph` were mapped to the
  `activity` glyph while `src/gui/instrument/EnvelopeGraph.cpp:110`, `src/gui/instrument/LfoGraph.cpp:68`
  and `src/gui/widgets/Oscilloscope.cpp:160` stretch them over a whole graph
  (`include/EnvelopeGraph.h:72`, `include/LfoGraph.h:60`, `src/gui/widgets/Oscilloscope.cpp:44`).
  A background is artwork, not an icon - the contract the test file already stated for
  `lcd_19green` ("artwork, not an icon", `tests/src/gui/DesignTokensTest.cpp:184`).
- After the fix, the same socket run renders the card art with the knobs and the Controls button
  clear: `logs/after-card.png` (crop of `logs/effect-card-after.png`, sha256 below). Bright-ink
  pixels inside the card crop fell from 927 to 194, and the residual difference is the card's own
  labels; the only change outside the card between the two screenshots is the live CPU readout
  (`0%` vs `1%`, `logs/before-after-header.png`).

## The fix

`src/gui/shell/ShellIcons.cpp`: the four card/graph backgrounds are no longer in the icon table
(4 lines removed, a 7-line comment added at `ShellIcons.cpp:100-105` saying why they are absent).
Nothing else changed: no widget, no asset, no serialization, no command. `embed::getIconPixmap`
now falls through to the artwork for those four names - the pixels each widget sized itself by
before the 0.5.0 icon overhaul (`Oscilloscope.cpp:44-54` still takes its fixed size from it).

## Test matrix (procedure step 3)

| Path | What it is | Where it is covered |
| --- | --- | --- |
| normal | an effect card paints its background behind the knobs | `EffectRackAddTest` (real `EffectView`, real Amplifier, 4 passed) and the socket screenshot below |
| failure | a background name claimed by the icon set | `DesignTokensTest::cardBackgroundsAreArtworkNotIcons` (new) |
| exhaustion | none: the icon table is a fixed static map, no count limit is touched; the only count check (`legacyNames().size() >= 150`, `DesignTokensTest.cpp:179`) still holds at 167 | `DesignTokensTest::everyInheritedIconNameHasAModernIcon` |
| reconfiguration | the artwork lookup falls back theme dir -> default theme dir -> `:/artwork` (`src/gui/GuiApplication.cpp:148-150`); a theme without the PNG yields the old 1 x 1 placeholder with a warning, exactly as before the icon overhaul | `EffectRackAddTest` in this tree runs with the shipped theme |
| audio thread | nothing in the diff runs per period: a `const std::map` read from a paint path | by inspection (no process/play/render code touched) |
| platforms | no new API at all, nothing Qt-6-only; the test loops over `const char*` names | builds with the same test target on Qt 5 and Qt 6 |

## Commands and results

All from the worktree, logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-effect-chain-presets-v03-34b5e30a245f.r1/logs`.

| Step | Command | EXIT |
| --- | --- | --- |
| plugin modules (this tree had none: `build/plugins/*.so` was empty, needed by the socket harness and `EffectRackAddTest`) | `cmake --build build --target amplifier ladspaeffect -j4 > logs/build-0-plugins.log 2>&1` | 0 |
| RED build | `cmake --build build --target DesignTokensTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED test (from `build/tests`) | `ctest -R '^DesignTokensTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target DesignTokensTest zene -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^DesignTokensTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 (1/1 passed) |
| 4b, write the product diff | `git diff -- src/gui/shell/ShellIcons.cpp > logs/fix.patch` | 0 |
| 4b, revert the product change | `git apply -R logs/fix.patch` | 0 |
| 4b, rebuild | `cmake --build build --target DesignTokensTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| 4b, must FAIL | `ctest -R '^DesignTokensTest$' --output-on-failure > logs/test-3-red-reverted.log 2>&1` | 8 |
| 4b, restore the fix | `git apply logs/fix.patch` | 0 |
| 4b, rebuild | `cmake --build build --target DesignTokensTest zene -j4 > logs/build-4-restored.log 2>&1` | 0 |
| 4b, must PASS | `ctest -R '^DesignTokensTest$' --output-on-failure > logs/test-4-green-restored.log 2>&1` | 0 |
| family | `ctest -R '^(DesignTokensTest\|EnvelopeGraphTest\|LfoGraphTest\|LmmsStyleTest\|EffectRackAddTest)$' --output-on-failure --timeout 400 > logs/test-6-family.log 2>&1` | 0 (5/5 passed) |
| GUI harness, before | `QT_QPA_PLATFORM=offscreen python3 logs/shot_effect_card.py build/zene logs/effect-card-before.png <worktree> > logs/gui-1-before.log 2>&1` | 0 |
| GUI harness, after | `QT_QPA_PLATFORM=offscreen python3 logs/shot_effect_card.py build/zene logs/effect-card-after.png <worktree> > logs/gui-3-after.log 2>&1` | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=logs/gates-1 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (8 PASS) |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-effect-chain-presets-v03-34b5e30a245f > logs/submit-1.log 2>&1` | see `logs/submit-1.log` |

RED failure text (`logs/test-3-red-reverted.log`, and the first RED run `logs/test-1-red.log`):

```
FAIL!  : DesignTokensTest::cardBackgroundsAreArtworkNotIcons() 'shellicons::lucideForLegacy(artwork).isEmpty()' returned FALSE. (effect_plugin)
   Loc: [../../tests/src/gui/DesignTokensTest.cpp(197)]
Totals: 16 passed, 1 failed, 0 skipped, 0 blacklisted, 166ms
```

The GUI harness driver (`logs/shot_effect_card.py`) starts the real `zene` headless through
`tests/control_socket_harness.py`, reads `mixer.get_state`, loads the Amplifier on the master
channel (`ch-1`) with `plugin.load`, switches to the mixer view with `window.set_view` and writes
the window with `window.screenshot`. Artifacts:

- `logs/effect-card-before.png` sha256 `6a3abad80705c710f75b25cf67a0a7e301fd9bd369868943f576146a5f2d0e2f`
  (the wand over the knobs), crop `logs/before-card.png` sha256 `95be40d316268910083644b1d0ec0ee13ece6a758d7e98e0a61ed4a59480d101`
- `logs/effect-card-after.png` sha256 `2f038892ca83fb632d60274c82c2bda184a280bf508d8f620eab7b98d13f9d39`
  (the card art, controls clear), crop `logs/after-card.png` sha256 `af17b59135d5fe02672d5109935cd018d5aa4909d7c22bb96b2eb9a4d5ee92eb`

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git apply -R logs/fix.patch` (EXIT 0) + rebuild (EXIT 0) + `ctest -R '^DesignTokensTest$'`
  = **EXIT 8** (`logs/test-3-red-reverted.log`); `git apply logs/fix.patch` (EXIT 0) + rebuild
  (EXIT 0) + the same ctest = **EXIT 0** (`logs/test-4-green-restored.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It calls two pure
  functions with string literals (`shellicons::lucideForLegacy`, `shellicons::legacyPixmap` with an
  explicit null size); no widget, no event loop, no file, no screen, no injected timestamp is
  needed because nothing varies between runs. Total 0.17-0.28 s per run, same result every run.
- **The fix is at the cause and complete: every caller and sibling checked.**
  Callers of the changed table: `lucideForLegacy` / `legacyPixmap` (`ShellIcons.cpp:367,376`), used
  by `embed::loadPixmap` (`embed.cpp:97`) only; `legacyNames()` is used by
  `tests/src/gui/DesignTokensTest.cpp:177` only. Callers of the four removed names:
  `src/gui/EffectView.cpp:52`, `include/EnvelopeGraph.h:72`, `include/LfoGraph.h:60`,
  `src/gui/widgets/Oscilloscope.cpp:44` - all four are *backgrounds* and all four now fall through
  to their artwork, which is the size each widget is built around (`Oscilloscope.cpp:52`
  `setFixedSize(m_background.width(), ...)` still gets 110 x 46). Every other entry of the icon
  table is unchanged; the largest remaining mapped artwork is the 128 x 128 application `icon`,
  which is used as a window icon and is meant to be large.
- **No collateral damage.** No file format, preset, project or config key is touched; the same four
  pixmap names are still requested, so old projects load and render as before (the names resolve to
  the same 214 x 57 / 182 x 32 / 95 x 47 / 110 x 46 artwork the 0.4.0 interface drew). The only
  count check on the table (`legacyNames().size() >= 150`) is not weakened and still passes at 167
  entries (down from 171). The two screenshots differ only inside the effect card and in the live
  CPU readout.
- **Realtime / undo / commands.** Nothing added runs on the audio thread (the diff is a static
  `std::map` initialiser and a comment; no process, play, render, mixer or handle code is touched).
  No undo step is involved - painting is not an undoable action - and no control command was added,
  so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.

## Other findings

1. `EffectView`'s **Controls** button is too narrow for its own label: `EffectView.cpp:79`
   sets it 50 px wide at (150, 14) for the text "Controls", so the card renders "ntro" (visible in
   both screenshots). Pre-existing, unrelated to this cluster, not fixed here.
2. `ControlChainPresets` (`tests/control-chain-presets.py`, registered ctest) fails in this tree:
   EXIT 8, `logs/test-7-chain-presets-socket.log`, because `chain.apply` cannot instantiate a
   device the fixture stored (`not_found: device 1 of preset 'socket chain': this build has no
   device 'amp_mono (amp)'`). It is not in this fix's `ctest -R` family and nothing in this diff
   reaches device instantiation (`legacyTable()` is read from the paint path only). I did not
   rebuild the base to compare, so I report it as observed, unverified as pre-existing.
3. This worktree's build tree has no plugin modules by default (`build/plugins` held no `.so`);
   `EffectRackAddTest` needs the `amplifier` target and the socket harness needs it too. Built
   here, not committed.

FIXED

# Cluster new-p16-283 — Navigator End stops one bar short

Finding: `src/gui/ArrangerNavigator.cpp` (Luna's patrol, "BUG 6", historical lines 341, 350).

## Verdict and evidence

**REAL, fixed on `bugs/qwen-new-p16-283`.**

The End key derived its target from the song's length, while the navigator strip draws and scrolls
against a span with a bar to spare:

- `src/gui/ArrangerNavigator.cpp:222` — `follow()` gives the slider the range
  `setRange(0, std::max<tick_t>(start, spanTicks() - view))`, so the navigator's last position (its
  maximum) is `spanTicks() - view`.
- `src/gui/ArrangerNavigator.cpp:366-372` — `spanTicks()` is
  `max((song length + 1) * ticksPerBar, start + view)`: one bar past the song's last bar.
- Before the fix, `keyScrolls` computed `const tick_t song = length * ticksPerBar;` and
  `case Qt::Key_End: to = song - view; break;` — exactly one bar before the range's maximum.
- `arrangement.scroll` (`src/gui/ArrangerNavigator.cpp:404-412`) clamps only to the arranger's
  scroll bar (`SongEditor::updateScrollBar`, `src/gui/editors/SongEditor.cpp:675-678`:
  `length * ticksPerBar`), which the navigator's end is inside whenever the view is at least one bar
  wide, so nothing else moved the target.

The regression run reproduced it numerically: with the product fix reverted, the arranger stopped at
`4522` ticks while the navigator's maximum was `4714` — a difference of `192` ticks, `TimePos::ticksPerBar()`,
one bar (`test-4-4b-unfixed.log`, `tests/src/gui/ArrangerKeysNavigatorTest.cpp:379`).

### The change

- `src/gui/ArrangerNavigator.cpp:341-342` — `const tick_t end = spanTicks() - view;` with a comment naming
  `follow()`. `spanTicks() >= start + view` for every input, so this is exactly the maximum `follow()` sets.
- `src/gui/ArrangerNavigator.cpp:351` — `case Qt::Key_End: to = end; break;`.

Siblings and callers checked:

- `keyScrolls` is reached only from `Navigator::keyPressEvent` (`:204-208`), which accepts the keys it
  handles, so `QAbstractSlider`'s own End handling never runs; the slider path
  (`sliderChange` → `arrangement.scroll`, `:157-161`) is unchanged.
- The other keys in the same switch are relative to `start` (Left/Right/Page Up/Page Down) or zero
  (Home) and are unchanged.
- `Qt::Key_End` for the arranger exists only here; the other `Key_End` handlers are the model key stepper
  (`src/gui/AccessibleWidgets.cpp:329`) and the comp strip's own lanes (`src/gui/CompSwipeStrip.cpp:472`).
- Both users of the song end stay consistent: the scroll bar keeps `length * ticksPerBar`
  (`SongEditor::updateScrollBar`), the navigator keeps `(length + 1) * ticksPerBar` (`spanTicks`), and End
  now asks for the navigator's end, which the scroll bar can still reach while the view is at least a bar
  wide. For a narrower view the scroll bar clamps to the song's last bar — the furthest the arranger can
  go — instead of overshooting.

Behaviour that changes, in full: End now lands on the navigator's maximum instead of one bar before it,
and when the view already extends past the song's end (so the navigator's maximum equals the current
start) End leaves the position alone instead of scrolling backwards. Nothing else moves: no saved data,
no serialisation, no control command, no undo step.

## Regression test

`tests/src/gui/ArrangerKeysNavigatorTest.cpp:369` — slot `endStopsAtTheNavigatorsEnd`, in the existing
test file for the arranger keys and the navigator. It reads the navigator's own range off the slider,
drives the real key with `QTest::keyClick(nav, Qt::Key_End)` and asserts the arranger starts exactly at
the maximum:

| Path | Case |
| --- | --- |
| Normal | End from the start lands on `nav->maximum()` (`spanTicks() - view`) |
| Failure (the bug) | the unfixed build lands `Bar` short: `positionNow()` 4522 vs 4714 |
| Exhaustion | a second End stays there (the maximum is re-derived from the new start) |
| Reconfiguration | the song grows by a clip at bar 60: `nav->maximum()` moves out, End reaches the new maximum |
| Audio thread | `keyScrolls` is GUI-thread only; no audio-path file is touched |
| Platform | plain `tick_t` arithmetic in the existing key handler; no new API, no Qt-6-only call |

Determinism: no wall-clock reads, sleeps or threads. The play position, zoom and song length are set
through the test's own helpers; `arrangerzoom::visibleTicks` and `nav->maximum()` are read from the live
widget; `QTest::keyClick` delivers the key synchronously.

## Commands and exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-283`,
`L` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-283.r1/logs`.

| Step | Command | EXIT |
| --- | --- | --- |
| Baseline test build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerKeysNavigatorTest -j4 > L/build-0-baseline.log 2>&1` | 0 |
| RED build (test, unfixed) | `CCACHE_DISABLE=1 cmake --build build --target ArrangerKeysNavigatorTest -j4 > L/build-1-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-1-red.log 2>&1` | **8** |
| GREEN build (zene + test) | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-2-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-2-green.log 2>&1` | 0 |
| Family build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerTimelineTest ArrangerClipboardKeysTest ArrangerOverlaysVideoLaneTest CanvasKeyboardTest PanelShortcutsTest -j4 > L/build-3-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R '^(ArrangerKeysNavigatorTest\|ArrangerTimelineTest\|ArrangerClipboardKeysTest\|ArrangerOverlaysVideoLaneTest\|CanvasKeyboardTest\|PanelShortcutsTest)$' --output-on-failure > L/test-3-family.log 2>&1` | 0 (6/6) |
| 4b: save product patch | `git diff -- src/gui/ArrangerNavigator.cpp > L/fix.patch` | 0 |
| 4b: reverse it | `git apply -R L/fix.patch` | 0 |
| 4b: unfixed rebuild | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-4-4b-unfixed.log 2>&1` | 0 |
| 4b: unfixed run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-4-4b-unfixed.log 2>&1` | **8** |
| 4b: restore | `git apply L/fix.patch` | 0 |
| 4b: fixed rebuild | `CCACHE_DISABLE=1 cmake --build build --target zene ArrangerKeysNavigatorTest -j4 > L/build-5-4b-fixed.log 2>&1` | 0 |
| 4b: fixed run | `cd build/tests && ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure > L/test-5-4b-fixed.log 2>&1` | 0 |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene L/ui > L/gui-1-control-shell.log 2>&1` | 0 (`PASS: shell control-surface driver (every check held)`) |
| GUI driver | `QT_QPA_PLATFORM=offscreen python3 L/gui-end-driver.py build/zene tests L/ui > L/gui-2-end-driver.log 2>&1` | 0 |
| GUI screenshot hashes | `cd L/ui && sha256sum navigator-end-at-span.png navigator-end-one-bar-short.png shell-arrange.png > L/gui-3-sha256.log` | 0 |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT > L/gates-1.log 2>&1` | 0, `RESULT: PASS` (8/8) |

Results read from the logs:

- RED: `FAIL!  : ArrangerKeysNavigatorTest::endStopsAtTheNavigatorsEnd() Compared values are not the same
  Actual (positionNow()): 4522  Expected (end): 4714`, `Totals: 19 passed, 1 failed`, ctest `0% tests passed`.
- GREEN: `1/1 Test #566: ArrangerKeysNavigatorTest ... Passed`, `100% tests passed out of 1`.
- Family: `100% tests passed out of 6` (ArrangerTimelineTest, ArrangerKeysNavigatorTest,
  ArrangerClipboardKeysTest, ArrangerOverlaysVideoLaneTest, CanvasKeyboardTest, PanelShortcutsTest).
- 4b unfixed: ctest EXIT 8, `Totals: 19 passed, 1 failed`. 4b fixed: ctest EXIT 0.
- Gates: every row PASS, complexity and file-length `no new item in your files`.

Builds were run with `CCACHE_DISABLE=1` because this lane cannot write ccache's temporary directory;
the compiler and flags are unchanged.

### GUI proof

`window.screenshot` of the real `build/zene` (1600 x 1000 PNG):

- `L/ui/navigator-end-at-span.png` — sha256 `804c70bd4a514693c6cb97afe53060535243beaf0450b000b560950d2a28c07c`:
  the 40-bar song scrolled to `5550` ticks, the navigator's end (`41 * 192 - 2322`), where the fixed End
  stops. The ruler shows bars 30 to 41 with the last clip ending at bar 40.
- `L/ui/navigator-end-one-bar-short.png` — sha256
  `e557e371010f8378fe3bd09933bdaf06c2d803b0c5c0c0de35e733fd11a86cab`: the same song at `5358` ticks,
  where End stopped before the fix.
- `L/ui/shell-arrange.png` — sha256 `87cca134adabfe2421b604fe7a6dd0a7f5f9cec44acec4f089361dcfc2f5b831`,
  written by the GUI harness.

The control socket has no key-injection command, so the driver (`L/gui-end-driver.py`, scratch, not
committed) reaches the two positions with `arrangement.scroll`; the End key itself is driven on the real
`Navigator` widget by `QTest::keyClick` in `ArrangerKeysNavigatorTest`, which is where the red/green
proof is. The strip itself is installed on the classic `SongEditorWindow`
(`installArrangerNavigator`, `src/gui/ArrangerNavigator.cpp:429-441`) and the 0.5.0 single-window shell
does not show that window, so the screenshot shows the arranger's state, not the strip.

## Files committed

- `src/gui/ArrangerNavigator.cpp`
- `tests/src/gui/ArrangerKeysNavigatorTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p16-283.md`

No new file, so `tests/fork-sources.txt` / `tests/upstream-modifications.txt` are unchanged (the product
file and the test file are already registered, `tests/fork-sources.txt:2339` and `:3340`). No control
command added, so `ControlCommandsSnapshot` is untouched. No audio-path file, no header, no undo path.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Idea 4b, exactly as
  the brief prescribes: `git diff -- src/gui/ArrangerNavigator.cpp > L/fix.patch` (EXIT 0),
  `git apply -R L/fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R '^ArrangerKeysNavigatorTest$'` **EXIT 8**
  with `FAIL!` at `tests/src/gui/ArrangerKeysNavigatorTest.cpp:379` (`4522` vs `4714`); then
  `git apply L/fix.patch` (EXIT 0), rebuild (EXIT 0), the same ctest **EXIT 0** (`100% tests passed out of
  1`). The earlier RED/GREEN pair (`test-1-red.log`, `test-2-green.log`) agrees.
- **The test is deterministic.** No wall-clock, sleeps, timers or races. Inputs: a fresh project, clips at
  fixed ticks, `arrangement.zoom` to 40 px per bar through the real command, the play position set by
  `Song::setPlayPos`. The oracle is the live `QAbstractSlider::maximum()` and
  `SongEditor::currentPosition()`, both read synchronously; the key is delivered synchronously by
  `QTest::keyClick`.
- **The fix is at the cause and complete.** The cause is the End target, so that is the only product line
  changed, and it now reads the same `spanTicks()` that `follow()` uses for the range maximum
  (`src/gui/ArrangerNavigator.cpp:222`, `:342`, `:351`). Every key in the same switch, both entry points
  (`keyPressEvent` and the slider's `sliderChange`) and the other `Key_End` handlers in the tree were
  checked (listed above) and are consistent.
- **No collateral damage.** No saved data, loader or serialiser changes; old projects load exactly as
  before. No limit or check is added. The only behaviour outside the bug: End with a view already past
  the song's end now stays put instead of scrolling backwards — the same maximum the slider itself
  reports, which is the reported behaviour, not a new one. A view narrower than one bar still ends at the
  arranger's scroll maximum (the song's last bar).
- **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE contract item does not apply; the pre-fix code
  is quoted above at its historical lines (`keyScrolls`'s `song` and `case Qt::Key_End`), and the RED run
  shows it failing.

## Other findings

- The navigator strip is only installed on the classic `SongEditorWindow`
  (`installArrangerNavigator`, `src/gui/ArrangerNavigator.cpp:429`), so the 0.5.0 single-window shell never
  shows it. Not part of this finding; not changed here.
- `tests/fork-sources.txt` lists `src/gui/ArrangerNavigator.cpp` twice (lines 2339 and 2351). Harmless for
  the gate (it passes), but the duplicate entry is a registration smell for whoever owns that file.

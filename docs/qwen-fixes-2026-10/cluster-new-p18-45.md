FIXED

# cluster new-p18-45 - LED colour choices are ignored when painting

## The defect, and why it is real

`LedCheckBox` takes a `LedColor` (yellow, green, red) and `setLedColor()` still loads the matching
`led_yellow` / `led_green` / `led_red` pixmap - but the flat indicator that 0.5.0 put in its place
painted one colour whatever the caller asked for:

- before: `src/gui/widgets/LedCheckBox.cpp:133`
  `p.setBrush(!isEnabled() ? pal.textDisabled : hot ? pal.accentHover : pal.accent);` - always the accent.
- the chosen pixmap was used for its size only (`m_ledOffPixmap.width()/height()/size()`,
  `src/gui/widgets/LedCheckBox.cpp:134` and the two paint modes at `:164` and `:173`), so a yellow,
  green and red LED looked identical.
- the regression came in with the flat redesign itself: `git show 68acfcd27c -- src/gui/widgets/LedCheckBox.cpp`
  replaced `p.drawPixmap(0, 0, model()->value() ? m_ledOnPixmap : m_ledOffPixmap)` with the accent dot.
  Before that commit the caller's colour was visible.

The colour is load-bearing, not decoration. `src/gui/EffectView.cpp:96` creates the effect bypass LED
green, `:309` turns it **red** when the engine starts muting corrupted audio
("Corrupted audio detected: muting affected channels") and `:314` turns it back green; with the accent
dot that warning was invisible. Other callers that ask for a colour:
`src/gui/Controls.cpp:101` (green), `src/gui/LadspaControlView.cpp:65` (green),
`plugins/WaveShaper/WaveShaperControlDialog.cpp:103` (green), `plugins/Xpressive/Xpressive.cpp:559`
(green) and `:563` (red).

No "Verified facts" entry, design record or known limitation says the colour may be ignored:
`docs/UI-SHELL.md` section 1 does not mention LEDs at all, and `docs/KNOWN-LIMITATIONS.md:2795` lists the
file only under deferred accessibility work. Verdict: REAL.

## The fix

| File | Line | Change |
|---|---|---|
| `include/LedCheckBox.h` | 81 | `LedColor m_ledColor = LedColor::Yellow;` keeps the caller's choice |
| `src/gui/widgets/LedCheckBox.cpp` | 110 | `setLedColor()` stores the colour (`m_ledColor = color;`) |
| `src/gui/widgets/LedCheckBox.cpp` | 52 | `onColor()` maps it to a palette role: yellow -> `warning` (the amber role), green -> `play`, red -> `record` |
| `src/gui/widgets/LedCheckBox.cpp` | 151-154 | `paintIndicator()` fills the dot with that role; hover brightens it (`lighter(125)`), disabled keeps `textDisabled`, off keeps the muted ring |

Both paint modes go through `paintIndicator()` (`paintLegacy` and `paintNonLegacy`), so the choice now
reaches both. Every caller listed above keeps working unchanged: they only pass `LedColor` values that
used to be ignored. No API, command, project format or file was added or removed; `accent`/`accentHover`
stop being the LED fill (they stay the theme's interaction colour for everything else).

The yellow -> `warning` mapping is deliberate: the palette has no "plain yellow" role, `warning` is its
amber (#ffc24d dark, #8a5a00 light), and it is already held to 3:1 on panel and raised by
`contrastPairs()` (`src/gui/shell/DesignTokens.cpp:358-359`); green and red use `play`/`record`, which
the same table holds to 3:1 on `raised` (`:370-371`).

## Test matrix (step 3)

| Path | Case | Test |
|---|---|---|
| normal: each configured colour is painted | yellow, green, red lit -> `warning`, `play`, `record`, and no other LED role in the image | `LedCheckBoxColorTest::theLedIsPaintedTheColourItsCallerChose` (3 rows) |
| failure: off | an off LED has no fill and still paints its ring | `anOffLedPaintsNoFill` |
| failure: disabled | a disabled lit LED takes `textDisabled` and not its colour | `aDisabledLedTakesTheDisabledInk` |
| reconfiguration: a live colour change (EffectView's corruption path) | green -> red at run time repaints, the old colour is gone | `changingTheColourRepaintsIt` |
| sibling paint mode | legacy and non-legacy both paint the chosen colour | `bothPaintModesUseTheChosenColour` |
| exhaustion | not applicable: the widget owns no buffer, queue or limit; nothing to exhaust | - |
| audio thread | not applicable: only `paintIndicator()`/`setLedColor()` (GUI thread) changed; no allocation, lock, wait, I/O or log added | - |
| platform build | Qt 5.15-safe API only (`QColor::lighter`, `QPainter`); nothing Qt-6-only | - |

The regression renders the widget (`QWidget::render`) onto a sentinel-filled image and reads the pixels
back, under the live `tokens::palette()`, with the real icon set (`guitest::startGui`). No timing, sleep
or ordering is involved: the state is set through the widget's own `BoolModel` and `setLedColor()`.

## Evidence (logs in `~/.config/kads/zene/state/runs/new-p18-45.r1/logs/`)

| Step | Command | Log | Exit |
|---|---|---|---|
| RED (test first, product not yet fixed) | `cmake --build build --target LedCheckBoxColorTest -- -j4` | `build-4-test-red.log` | `BUILD_EXIT=0` |
| RED run | `cd build/tests && ctest -R '^LedCheckBoxColorTest$' --output-on-failure` | `test-1-red.log` | **8** (5 failures: yellow/green/red rows, the runtime recolour, both paint modes) |
| GREEN build | `cmake --build build --target zene LedCheckBoxColorTest -- -j4` | `build-5-green.log` | `BUILD_EXIT=0` |
| GREEN run | `cd build/tests && ctest -R '^LedCheckBoxColorTest$' --output-on-failure` | `test-2-green.log` | 0 |
| GUI capture build | `cmake --build build --target zene -- -j4` then `--target LedCheckBoxColorCaptureTest` | `build-6-capture.log` | `ZENE_EXIT=0`, `BUILD_EXIT=0` |
| GUI capture run | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/captures ctest -R '^LedCheckBoxColorCaptureTest$' --output-on-failure` | `test-4-capture.log` | 0 |
| 4b: patch out | `git diff -- include/LedCheckBox.h src/gui/widgets/LedCheckBox.cpp > <logs>/fix.patch` | `fix.patch` (74 lines) | `DIFF_EXIT=0` |
| 4b: reverse | `git apply -R <logs>/fix.patch` | - | `REVERSE_APPLY_EXIT=0` |
| 4b: rebuild reversed | `cmake --build build --target zene LedCheckBoxColorTest LedCheckBoxColorCaptureTest -- -j4` | `build-8-redproof.log` | `BUILD_EXIT=0` |
| 4b: RED run | `cd build/tests && ctest -R '^LedCheckBoxColor(Test\|CaptureTest)$' --output-on-failure` | `test-5-redproof.log` | **8** (both fail) |
| 4b: restore | `git apply <logs>/fix.patch` | - | `APPLY_EXIT=0` |
| 4b: rebuild restored | `cmake --build build --target zene LedCheckBoxColorTest LedCheckBoxColorCaptureTest -- -j4` | `build-9-greenproof.log` | `BUILD_EXIT=0` |
| 4b: GREEN run | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/captures ctest -R '^LedCheckBoxColor(Test\|CaptureTest)$' --output-on-failure` | `test-6-greenproof.log` | 0 (2/2) |
| callers rebuild | `cmake --build build --target xpressive waveshaper -- -j4` (the two plugins that pass a `LedColor`) | `build-12-plugins.log` | `BUILD_EXIT=0` |
| siblings | `cd build/tests && ctest -R '^(DesignTokensTest\|ThemeContrastTest\|WcagContrastTest\|TaskIndicatorTest\|DevicePanelTest\|InspectorChannelRoutingTest\|LmmsStyleTest\|NStateButtonActivationTest\|KnobKeyboardTest\|ShellTest)$' --output-on-failure` | `test-8-family.log` | 0 (10/10) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | **1** (fork-sources, all-sources-reproduce: the new test files were untracked, so the manifests' own recipe could not derive them) |
| gates, after `git add` of the two test files | same command | `feature-check-2.log` | **0**, all eight rows PASS |

`build-11-targets.log` exited 2 in that same session: I named the plug-in targets `Xpressive`/`WaveShaper`
(the real target names are lower case). The test targets in that batch built; the rebuild was redone as
`build-12-plugins.log` (exit 0).

### GUI artifact

`led-checkbox-after.png` (sha256
`18cbd267edec3bc0b05917b7bb7ff03fa0bed9dd41cae56bea859778222d978d`) and
`led-checkbox-before.png` (sha256 `f1f31e2fbaaf2bffc4943a6a914092e5fb886a336a0d801b1928ec8f665e4b74`),
both 1600 x 1000, in `logs/captures/`.

The harness drives the real interface: it opens the shell's Inspector panel, selects the master mixer
channel, finds the channel's own **Mono** LED check box (`src/gui/shell/InspectorChannelRouting.cpp:256`,
a default yellow `LedCheckBox`), renders the main window with the product's `window.screenshot` command,
**clicks the LED itself** (`led->click()`), and renders it again. Measured on the two PNGs: the amber role
(`#ffc24d`) occurs 0 times in the "before" image and 61 times in the "after" image, all of them inside the
LED's own rectangle at x 31-39, y 575-583 - the dot the click lit. Both images were opened and inspected
(zoomed crops `logs/captures/crop-before.png`, `crop-after.png`): "Mono" goes from the hollow ring to a
filled amber dot while "Solo safe" stays a ring.

## Self-check

- **Regression test fails reverted, passes restored.** Reverse-apply of `logs/fix.patch`, rebuild
  (`build-8-redproof.log` `BUILD_EXIT=0`), `ctest` **exit 8** (`test-5-redproof.log`: both
  `LedCheckBoxColorTest` and the capture harness fail); `git apply` back, rebuild (`build-9-greenproof.log`
  `BUILD_EXIT=0`), `ctest` **exit 0** (`test-6-greenproof.log`). The RED run before any product change was
  `test-1-red.log` **exit 8** with the three colour rows, the runtime recolour and the both-modes case
  failing.
- **Deterministic.** No clock, sleep or thread. The state is injected through the widget's own
  `BoolModel` (`model()->setValue(true)`), `setEnabled(false)` and `setLedColor()`; the assertion is a
  pixel comparison against `tokens::palette()` on an image produced by `QWidget::render()` into a
  sentinel-filled canvas, and the hover cue cannot fire because `cues::hovered()` is
  `widget->underMouse()`, false for a widget nobody points at. The capture harness uses no timer either:
  the click is synchronous (`QAbstractButton::click()` -> `nextCheckState()`/`toggle()` -> model) and the
  repaint is forced by `window.screenshot`'s own `grab()`.
- **Cause and completeness.** Every construction site of `LedCheckBox` was checked:
  `src/gui/Controls.cpp:101`, `src/gui/EffectView.cpp:96/309/314`, `src/gui/LadspaControlView.cpp:65`,
  `src/gui/widgets/*` users, `src/gui/shell/DeviceCard.cpp:122`,
  `src/gui/shell/InspectorChannelRouting.cpp:256`, `plugins/WaveShaper/WaveShaperControlDialog.cpp:103`,
  `plugins/Xpressive/Xpressive.cpp:559/563`, `plugins/BitInvader/BitInvader.cpp:450`. None passes a
  `legacyMode` other than the default, and both paint modes are covered by a test case. The only sibling
  that paints an LED bitmap - `src/gui/widgets/PixmapButton.cpp:43` - draws the pixmap itself and is
  untouched by this finding.
- **No collateral damage.** Nothing serialises, no project field, no command, no limit was added, so old
  projects load and render exactly as before. The theme roles keep their documented meaning
  (`DesignTokens.h:68`: `accent` stays "the one interaction colour" for everything but the LED dot);
  `DesignTokensTest`, `ThemeContrastTest`, `WcagContrastTest`, `LmmsStyleTest`, `TaskIndicatorTest`,
  `DevicePanelTest`, `InspectorChannelRoutingTest`, `KnobKeyboardTest`, `NStateButtonActivationTest` and
  `ShellTest` all pass (`test-8-family.log`, exit 0). Realtime: the diff touches only `paintIndicator()`
  and `setLedColor()`, both GUI-thread; no allocation, lock, wait, I/O or log is added. Undo: no undo
  step and no command is involved, so no `ControlCommandsSnapshot` change.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, on the code cited above.

## Registration

- `tests/CMakeLists.txt`: `list(APPEND LMMS_TESTS src/gui/LedCheckBoxColorTest.cpp)` and
  `.../LedCheckBoxColorCaptureTest.cpp`.
- `tests/all-sources.txt` and `tests/fork-sources.txt`: both new test files (fork-NEW).
- `tests/upstream-modifications.txt`: the two inherited files (`include/LedCheckBox.h`,
  `src/gui/widgets/LedCheckBox.cpp`) already had entries; each gained this change and its regression.
- `feature_check.py` exit 0, all eight rows PASS (`feature-check-2.log`).

## Other findings

- `tests/upstream-modifications.txt`'s `src/gui/widgets/LedCheckBox.cpp` reason carried a copy of the
  Knob/LCD text ("token colours replace fixed ones (fader trough and ticks, ...)"). Left as it is; it is
  another cluster's text and not this bug.
- `LedCheckBox::paintNonLegacy()` has no caller in the product (every construction site uses the default
  `legacyMode = true`). Not changed here; recorded because the test covers it.

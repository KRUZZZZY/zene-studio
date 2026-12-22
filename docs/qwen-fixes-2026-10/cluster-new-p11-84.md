FIXED

# cluster new-p11-84: Accessible spacing does not scale in custom layouts

## Verdict evidence (all read this session)

- `include/DesignTokens.h:160-162` documents `targetFactor()` as how much accessible mode
  "enlarges click targets and paddings"; `include/Appearance.h:69-74` sets
  `accessibleTargetPixels = 44`, `accessibleTargetSpacing = 8`,
  `accessibleTargetFactor = 44/24`.
- `src/gui/shell/DesignTokens.cpp:452` `applicationStyleSheet()` returns
  `scaleMetrics(resolveStyleSheet(...), targetFactor())` — only CSS metrics scale.
  `scaleMetrics` (:289-304) rewrites padding/min-height/min-width declarations; it cannot
  reach `QLayout` margins/spacing set in C++.
- `include/DesignTokens.h:99-106` `space::` constants are `constexpr int` with no factor.
- `src/gui/shell/DeviceCard.cpp:91` header buttons use
  `setMinimumSize(tokens::targetSize(), tokens::targetSize())` (44 px in accessible mode),
  while `:232-233` set the header row's margins/spacing from raw `space::sm/xs` (4 px gap).
  Same raw pattern at :206-207, :213, :328-329, :335-338 and in `comboCell` (:100).
- `src/gui/shell/DesignTokens.cpp:273-276` `targetSpacing(standard)` already returns
  `max(standard, 8)` in accessible mode; DeviceCard never called it for the header row.
- Correct precedent: `src/gui/shell/ShellChrome.cpp:224-226` uses
  `tokens::targetSpacing(tokens::space::xs)` with the Q050-141 comment.

Verdict: REAL. Scout's reading confirmed line-for-line on this branch.

## Fix

- New accessor `tokens::scaledSpace(int)` (`include/DesignTokens.h:175-177`,
  `src/gui/shell/DesignTokens.cpp:278-281`): `lround(space * targetFactor())`, the same
  rounding the ad-hoc callers (`LaneScale.cpp:183`, `NoteCanvas.cpp:78`) already used.
  Untouched when `targetFactor() == 1.0`.
- `DeviceCard.cpp`: card column bottom margin + spacing (:206-207), state-line margins
  (:213), header-row margins (:232-233) and gap — now
  `targetSpacing(scaledSpace(xs))`, so the 8 px floor wins over the scaled ~7 px, taking
  `max` rather than multiplying (no double-scale) — parameters body margins/spacing
  (:328-329), grid horizontal/vertical spacing (:335-338), switches row spacing (:338),
  and `comboCell` spacing (:100).
- Siblings kept consistent: `ModulatorCard.cpp:84-85` (same Device panel) and the
  `DevicePanel.cpp:136-137` card row now use `scaledSpace` too.
- Scope note: `MixerModeBar.cpp:108-109` and the other shell panels (Inspector, Browser)
  use the same raw pattern, but the finding names DeviceCard; widening to every custom
  widget is a follow-up sweep, not this unit. `scaledSpace` is the shared tool for it.

## Regression test

- `tests/src/gui/DevicePanelTest.cpp` `cardSpacingScalesInAccessibleMode`: runs in a fresh
  process with `ZENE_TEST_ACCESSIBLE=1` (accessible mode is read once at start,
  `DesignTokens.cpp:247`; the slot re-spawns itself, the `KnobKeyboardTest` shape).
  `initTestCase` now sets `ui/density=accessible` before `Engine::init` when the env var is
  present. Asserts: header spacing `>= targetSpacing(xs)` (8 px), header/column/body
  margins and spacings equal `lround(space * targetFactor())`, grid spacings likewise.
- Registered as ctest `DevicePanelAccessibleSpacingTest` (`tests/CMakeLists.txt`, after the
  `DevicePanelTest` properties), env `ZENE_TEST_ACCESSIBLE=1`, mirroring
  `KnobAccessibleTargetSizingTest`.
- `DesignTokensTest::theFocusRingIsStrongAndTargetsKeepTheirSize` also asserts
  `scaledSpace == space` at factor 1.0 (default run unchanged).

## Commands and EXIT codes (logs in .../runs/new-p11-84.r1/logs)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target DevicePanelTest -j4` (test first) | 0 | build-1.log |
| 2 | `cd build/tests && ZENE_TEST_ACCESSIBLE=1 ./DevicePanelTest cardSpacingScalesInAccessibleMode` — **RED** | 1 | test-01-red-accessible.log (`header spacing 4 < 8`) |
| 3 | `cmake --build build --target zene DevicePanelTest DesignTokensTest -j4` | 0 | build-2.log |
| 4 | `ctest -R DevicePanelAccessibleSpacingTest` (first attempt: body-layout selector picked the wrong layout; fixed the selector, not the assertion) | 8 | test-02-green-accessible.log |
| 5 | `ctest -R DevicePanelAccessibleSpacingTest` | 0 | test-03-green-accessible.log |
| 6 | `ctest -R 'DevicePanelTest|DesignTokensTest'` | 0 | test-04-family.log |
| 7 | Revered-product proof: `git diff -- <5 product files> > fix.patch && git apply -R fix.patch`, rebuild, `ctest -R DevicePanelAccessibleSpacingTest` — **RED again** | 8 | test-05-red-reversed.log |
| 8 | `git apply fix.patch`, rebuild, `ctest -R 'DevicePanelAccessibleSpacingTest|DevicePanelTest|DesignTokensTest'` — **GREEN** | 0 | test-06-green-final.log |
| 9 | `python3 feature_check.py <worktree>` | 0 | feature-check.log (RESULT: PASS) |
| 10 | GUI drive: `python3 drive-accessible-card.py` (real `build/zene`, config `ui density="accessible"`, track + Amplifier effect loaded over the socket, `window.select`, `window.screenshot`) | 0 | drive-2.log; screenshot `accessible-device-card.png` sha256 694b76aa051bc2ee4bd5069970050d1aa6e4b6e3712bca8cd55c4b0726022a95 |

Step 7 note: the DesignTokensTest `scaledSpace` assertions cannot compile against the
reversed product (the symbol is gone), so during the reversed build those two lines were
temporarily removed and restored with `git apply` before the final GREEN run; the
DevicePanel accessible test is the load-bearing RED/GREEN proof and needs no such
adjustment.

Screenshot check: the captured frame shows the Devices panel with the Amplifier card —
44 px header targets (power button boxed in accent) separated by the scaled gap, titles
and knob grid clear of each other. Before the fix the same drive leaves the header
spacing assertion failing at 4 px (test-01/test-05).

## Self-check

- Tester-suggested fix shape followed (`scaledSpace` accessor beside
  `targetFactor()/targetSpacing()`, `lround(value * targetFactor())`).
- Header gap: `targetSpacing(scaledSpace(xs))` = max(7, 8) = 8 px — floor and scale both
  honoured, no multiplicative double-scale. At factor 1.0 every value is byte-identical to
  before (`lround(x * 1.0) == x`; `targetSpacing` returns standard outside accessible mode).
- Read-once semantics preserved: cards are built after startup, exactly like the palette;
  a runtime `window.appearance` toggle still applies from the next start. No saved data,
  undo, realtime-thread or control-command impact (pure constructor layout values).
- No test weakened: existing `DevicePanelTest`/`DesignTokensTest` pass unchanged; the new
  test has no skip, no timing, no sleeps (process spawn is bounded by `waitForFinished`).
- Siblings: ModulatorCard and the DevicePanel card row scaled consistently; the wider
  raw-`space::` sweep (MixerModeBar etc.) is recorded above as a follow-up, not silently
  expanded.
- Registration: no new product file; `tests/CMakeLists.txt` gains one `add_test` +
  properties (not a product source, so no fork-sources/upstream-modifications entry needed;
  feature_check's fork-sources gate passes).
- Header changed (`DesignTokens.h`): rebuilt `zene`, `DevicePanelTest`, `DesignTokensTest`.

## Other findings

- `MixerModeBar.cpp:108-109`, `BrowserPanel.cpp:104-105`, `DevicePicker.cpp:129`,
  `InspectorPanel.cpp` (multiple), `InspectorChannelRouting.cpp` use raw `tokens::space::*`
  in custom layouts and do not scale in accessible mode. Same root cause; candidate for a
  follow-up sweep now that `scaledSpace` exists.

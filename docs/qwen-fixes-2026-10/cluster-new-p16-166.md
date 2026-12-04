FIXED

Cluster `new-p16-166`: **REAL**. `PinConnector::MatrixView::getPin()` refused the one-pixel grid line but
accepted the one-pixel inner margin on each side of a pin's square, so a left click just beside a pin
toggled that pin, and a hover there offered the pointing hand. Logs are in
`~/.config/kads/zene/state/runs/new-p16-166.r1/logs/` (named per command below).

## Evidence for REAL (before the fix)

- Geometry, `include/PinConnector.h:137-143`: `cellSize() = s_pinSize (13) + 2 * s_pinInnerMargin (1) +
  s_lineThickness (1) = 16`, `BorderWidth = 1`. The square is painted at `drawX + s_pinInnerMargin`
  (`src/gui/PinConnector.cpp:546-548`), so inside a cell relative 1..13 is the square, 0 and 14 are the
  inner margins, and 15 is the next grid line.
- `src/gui/PinConnector.cpp:625-641` before the fix: the check was
  `relPos >= (cellSize() - s_lineThickness) || relPos < 0`, i.e. relative 0..14 per axis was accepted —
  both margins, only the grid line refused.
- Both hit tests read it: `mouseMoveEvent` (`:569`, sets the hand cursor) and `mousePressEvent` (`:586`,
  toggles the pin through `dispatchPin` / `Matrix::setPin`).
- Reproduced on the unfixed product in this session:
  `FAIL!  : PinConnectorTest::aClickInACellMarginDoesNotToggleThePin() 'pinsOf(model) == before' returned
  FALSE. (a click in a pin cell's margin toggled that pin)` at `tests/src/gui/PinConnectorTest.cpp(132)`,
  ctest EXIT=8 (`test-11-4b-unpatched.log`).

## Fix

`src/gui/PinConnector.cpp:635-644`: the margin test is replaced by a check against the square itself. For
each axis, `relX`/`relY` (the position relative to the cell) must be `>= s_pinInnerMargin` and
`< s_pinInnerMargin + s_pinSize`; anything else — the leading margin, the trailing margin and the grid
line — returns `std::nullopt`, so neither the toggle nor the hand cursor reaches a pin. The accepted area
only shrinks and the widget is fixed at `sizeHint()` (`trackChannels * cellSize + line + 2 * BorderWidth`,
`PinConnector.cpp:494-506`, `setFixedSize` in `updateProperties` at `:603-620`), so no index outside the
matrix can be produced. The old trailing `// NOLINT` went with the line it annotated; the file's remaining
expressions are unchanged.

## Test matrix

| path | case | how it is covered |
| --- | --- | --- |
| normal | a press on the pin's own square still toggles it | `pressPinSquare()` in `aClickInACellMarginDoesNotToggleThePin` (both matrices, each axis cell 0) |
| failure | a press in either margin of a pin cell toggles nothing | `marginsMustNotTouchThePin()` on all four margins (2,9) (16,9) (9,2) (9,16), run with the pin on (diagonal defaults) and with it off (after the square press) |
| failure | a hover in a margin offers no hand cursor | same helper, `cursor().shape() != PointingHandCursor` per margin |
| exhaustion | last cell / widget border | nothing allocated; the widget border is refused by the existing `rect().adjusted(...)` check and the grid line at 17 by the new one (`AccessibilityWalkTest::pinConnectorGridSeparatorsDoNotTogglePins` still passes) |
| reconfiguration | channel-count changes | `cellSize()` is `constexpr` and the checks are per-cell arithmetic, so a resize cannot shift the accepted area; `updateProperties()` re-fixes the widget size |
| audio thread | not on the audio path | `getPin()` is a `QWidget` event handler on the GUI thread; the change compares four ints, no allocation, lock, log or signal |
| platform | Qt 5.15 / MSVC | integer arithmetic only; the test uses the 6-argument `QMouseEvent` constructor the file already used |

## Commands and exit codes (copied from the logs)

| what | command | log | exit |
| --- | --- | --- | --- |
| baseline gates, before any change | `python3 .../feature_check.py <worktree>` | `gates-0-baseline.log` | 0 |
| RED build | `cmake --build build --target zene PinConnectorTest -j4` | `build-2-red.log` | 0 |
| RED, first version of the test | `cd build/tests && ctest -R '^PinConnectorTest$' --output-on-failure` | `test-1-red.log` | 8 |
| GREEN build | `cmake --build build --target zene PinConnectorTest -j4` | `build-3-green.log` | 0 |
| family build | `cmake --build build --target zene AccessibilityWalkTest -j4` | `build-4-green-family.log` | 0 |
| family run | `cd build/tests && ctest -R '^(PinConnectorTest\|AccessibilityWalkTest)$' --output-on-failure` | `test-2-green-family.log` | 0 |
| 4b: product patch out | `git diff -- src/gui/PinConnector.cpp > logs/fix.patch` | `fix.patch` (27 lines, sha256 `bccab715e4be20e9cd62c1711dcabca35877eb2f3fe0466c6ca8e467dae31a72`) | 0 |
| 4b: reverse it | `git apply -R logs/fix.patch` | | 0 |
| 4b: rebuild | `cmake --build build --target zene PinConnectorTest -j4` | `build-10-4b-unpatched.log` | 0 |
| 4b: the test must fail | `cd build/tests && ctest -R '^PinConnectorTest$' --output-on-failure` | `test-11-4b-unpatched.log` | **8** |
| 4b: restore it | `git apply logs/fix.patch` | | 0 |
| 4b: rebuild | `cmake --build build --target zene PinConnectorTest -j4` | `build-11-4b-repatched.log` | 0 |
| 4b: the test must pass | `cd build/tests && ctest -R '^PinConnectorTest$' --output-on-failure` | `test-12-4b-repatched.log` | **0** |
| GUI harness, with the capture | `cd build/tests && PINCONNECTOR_MARGIN_SHOT=<logs>/pin-cell-margin ctest -R '^PinConnectorTest$' -V --output-on-failure` | `test-10-gui-shot.log` | 0 |
| final family build | `cmake --build build --target zene AccessibilityWalkTest -j4` | `build-12-family-final.log` | 0 |
| final family run | `cd build/tests && ctest -R '^(PinConnectorTest\|AccessibilityWalkTest)$' -V --output-on-failure` | `test-13-family-final.log` | 0 |
| gates with the fix | `python3 .../feature_check.py <worktree>` | `gates-1-with-fix.log` | 0 |

`test-13-family-final.log` shows every case by name: `AccessibilityWalkTest::pinConnectorGridSeparatorsDoNotTogglePins`
PASS (the grid-line sibling), `PinConnectorTest::aClickInACellMarginDoesNotToggleThePin` PASS,
`aDragDoesNotOfferTheHoverCursor`, `pinEditsRunUnderTheEngineModelChangeGuard` and
`theCardsPinsButtonOpensOneWindowHoldingTheConnector` PASS, `100% tests passed out of 2`.
`gates-1-with-fix.log` is `RESULT: PASS` with all eight rows PASS (fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## GUI evidence (the changed entry point driven, then captured)

The changed entry point is the pin matrix widget: `PinConnector::MatrixView`'s press and move handlers. It is
driven by `PinConnectorTest` - the registered GUI test, `QT_QPA_PLATFORM=offscreen`, which sends real
`QMouseEvent`s into the widget (`QApplication::sendEvent(view, ...)`) rather than calling a handler or a
control command. With `PINCONNECTOR_MARGIN_SHOT` set, the test writes four PNGs of the pin connector's own
window through `captureWindow()`: the product's `window.screenshot` (`window: "active"`) when the platform
reports that window active, else the window's `grab()` - the offscreen plugin keeps no active-window
bookkeeping, the same fallback the file's existing capture documents, and the window captured is the pin
connector's in both paths. One file per drive, in drive order:

| file | sha256 | bytes | state |
| --- | --- | --- | --- |
| `pin-cell-margin-1-before.png` | `68a03da2c6b3965b4429870ab2795cbc57605064da32ecaae9f233100b7d2620` | 3825 | before any press: each 2x2 matrix with its diagonal pins on |
| `pin-cell-margin-2-margins.png` | `68a03da2c6b3965b4429870ab2795cbc57605064da32ecaae9f233100b7d2620` | 3825 | after four margin presses per matrix - **byte-identical** to 1 |
| `pin-cell-margin-3-square.png` | `69a10322968b169149fd64faac55015906d8ee16de172926816f7c1c8b4c116f` | 5005 | after one press on each matrix's pin (0,0) square: that pin is off, the other stays on - **different from 2** |
| `pin-cell-margin-4-margins.png` | `69a10322968b169149fd64faac55015906d8ee16de172926816f7c1c8b4c116f` | 5005 | after four margin presses on the pins it changed - **byte-identical** to 3 |

I opened 1 and 3: 1 shows four green pin squares (the diagonal), 3 shows two. Read as pixel counts, 1 has
676 pixels of the enabled colour and 676 of the disabled one (4 squares on, 4 off); 3 has 338 and 1014
(2 on, 6 off) - so the capture is sensitive to the pin state, and the margin presses left the window
unchanged in both directions. No theme in this tree sets `MatrixView`'s `enabledColor`/`disabledColor`
(grep of `data/themes/*` finds no such property), so a pin would paint with an invalid colour whether it is
on or off; the capture sets those two properties (`showPinColours()`, capture path only - nothing asserted
reads them) so the picture can show which pins are on. See "Other findings".

## Completeness and collateral checks

- Callers: `getPin()` has exactly two (`mouseMoveEvent`, `mousePressEvent`); both take the whole fix.
- Sibling: the grid-line case (`AccessibilityWalkTest::pinConnectorGridSeparatorsDoNotTogglePins`) and the
  drag/hover case (`PinConnectorTest::aDragDoesNotOfferTheHoverCursor`) still pass.
- Undo: untouched. The click still goes through `dispatchPin()` (`port.set_pins`, one undo step) when the
  view knows its device, else `Matrix::setPin`; no command was added or changed, and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` is not touched.
- Saved data: no model, save or load path is in the diff - only the widget's hit test - so old projects
  load exactly as before.
- Realtime: not on the audio thread; nothing new allocates, frees, locks, waits, logs or emits.

## Other findings (not fixed here)

- `PinConnector::MatrixView`'s `enabledColor`/`disabledColor`/`lineColor`/`passthroughLineColor` are
  `Q_PROPERTY`s that no theme sets (`data/themes/zene/zene.qss`, `default/style.css`, `classic/style.css`),
  so in the shipped application the pins paint with an invalid `QColor` and a pin's on/off state is not
  visible. That is a theming defect of its own, outside this finding.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (patch
  reverse-applied, `git apply -R logs/fix.patch` EXIT=0, rebuilt `build-10-4b-unpatched.log` EXIT=0):
  `test-11-4b-unpatched.log` EXIT=**8** with
  `FAIL!  : PinConnectorTest::aClickInACellMarginDoesNotToggleThePin() 'pinsOf(model) == before' returned
  FALSE. (a click in a pin cell's margin toggled that pin)` at `tests/src/gui/PinConnectorTest.cpp(132)`.
  Restored (`git apply logs/fix.patch` EXIT=0, rebuilt `build-11-4b-repatched.log` EXIT=0):
  `test-12-4b-repatched.log` EXIT=**0**. The first RED of the same test on the unfixed product was
  `test-1-red.log` EXIT=8 at `PinConnectorTest.cpp(255)` (the pre-restructure line).
- **Deterministic, no timing.** The test sends `QMouseEvent`s with `QApplication::sendEvent` and reads the
  model's pin state and the widget's cursor shape immediately; no `QTest::qWait`, sleep, timer, thread or
  wall clock, no injection seam needed. The captures happen at four fixed points of the same drive.
- **Fix at the cause and complete.** The single check in `getPin()` (`src/gui/PinConnector.cpp:635-644`) is
  what both event handlers consult; the square geometry it now enforces (`s_pinInnerMargin`,
  `s_pinInnerMargin + s_pinSize`) is the geometry `paintEvent` draws (`:546-548`) and `cellSize()`
  (`include/PinConnector.h:137-141`) composes. Callers and the grid-line sibling are listed above and pass.
- **No collateral damage.** The accepted area only shrinks, and only for positions that paint nothing; the
  square, the hover on a pin and the drag behaviour are unchanged; the file's `rect()` bound and the fixed
  widget size still keep every returned index inside the matrix. No model, save or load path changed, so
  saved projects are untouched. `getPin` CCN is 6 (lizard, `-l cpp src/gui/PinConnector.cpp`); the highest
  CCN in `src/gui/PinConnector.cpp` is the pre-existing `paintEvent` at 14, and every function added to the
  test file is CCN <= 4 (`lizard -l cpp -C 10 tests/src/gui/PinConnectorTest.cpp` reports "No thresholds
  exceeded").
- **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply. No file outside
  `src/gui/PinConnector.cpp` and `tests/src/gui/PinConnectorTest.cpp` changed; both are already registered
  in `tests/fork-sources.txt` (`src/gui/PinConnector.cpp` line 2457, `include/PinConnector.h` line 1352,
  `tests/src/gui/PinConnectorTest.cpp` line 3370), so no list change was needed.

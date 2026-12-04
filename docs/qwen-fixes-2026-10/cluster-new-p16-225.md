FIXED

# cluster new-p16-225 - overflow rows clipped the More button after hiding every control

## Verdict

REAL, fixed at the cause. `ShellOverflowRow::addSpacing()` inserts a fixed `QSpacerItem` and `shelloverflow::fit()`
measures the row without it: the fitting only hides buttons, so a row narrower than its gaps plus the More button
squeezes More with the gap instead of giving the gap up.

Evidence seen this session, with the product change reverted (`test-red-2.log`):

```
FAIL!  : ShellHomesTest::aGapGivesWayBeforeMoreIsClipped() 'row->rect().contains(placed) && placed.width() >= wanted' returned FALSE. (More is 14x24 at 14,4 on a 28 px row (its own width 28, widest gap 120))
FAIL!  : ShellHomesTest::aGapGivesWayBeforeMoreIsClipped() Compared values are not the same
   Actual   (row->fitting())             : 2
   Expected (shelloverflow::Fit::Compact): 1
```

More asks for 28 px and is given 14 px on a 28 px row: the 120 px gap and More split the row evenly, so the only way
to the controls More holds was cut to a sliver. The row's own minimum did not save it either: `minimumSizeHint()`
added every gap (`src/gui/shell/ShellOverflow.cpp:236-237` at the base commit), and the layout adds spacing on top of
that, so even a row at its claimed minimum was over budget.

## The fix

- `src/gui/shell/ShellOverflow.cpp:190-203` - `addSpacing()` records the `QSpacerItem` it inserted and its width, and
  `sizeGaps(bool)` lays those gaps out at the width they were added with or collapses them to zero
  (`QSpacerItem::changeSize`, plus `QLayout::invalidate()` as Qt's documentation requires).
- `src/gui/shell/ShellOverflow.cpp:235-250` - `refit()` fits once with the gaps as added; when the row still does not
  fit (`measure() > width()`, i.e. the buttons alone cannot make room), the gaps give way and the fitting runs again,
  so a gap never costs a button its place on the row nor More its width.
- `src/gui/shell/ShellOverflow.cpp:255-258` - `minimumSizeHint()` is the More button and the fixed widgets, as the
  header already documents ("Its minimum is the More button and the fixed widgets"), because the gaps are now
  collapsible decoration and a row can no longer demand width it gives up.
- `include/ShellOverflow.h` - `QSpacerItem` forward declaration, the `m_gaps` list with the widths it was given, the
  `sizeGaps()` declaration and the `addSpacing()` contract in words.

## Regression test

`tests/src/gui/ShellHomesTest.cpp`, `ShellHomesTest::aGapGivesWayBeforeMoreIsClipped` (existing file for this row; the
finding's own reproduction): two panel buttons, `addSpacing(120)`, then the row is narrowed to the More button's own
minimum and the test asserts the panel buttons are in More and More keeps the width it asks for, then 40 px wider
where both buttons must stay on the row at full size, then wide again (gap back, More gone), then 4 px (nothing left to
give: the controls are still in More, not lost). Deterministic: `resize()` -> `resizeEvent` -> `refit()` is
synchronous, `QLayout::activate()` lays the children out, and every assertion reads geometry/state - no timer, sleep,
timestamp or second thread.

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/new-p16-225.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED reproduce (first assertion, before the fix was written) | build `ShellHomesTest` | 0 | `build-1.log` |
| RED reproduce | `ctest -R '^ShellHomesTest$' --output-on-failure` (from `build/tests`) | 0 (test passed: the first assertion only checked position, so it was replaced by the width oracle above) | `test-red-1.log` |
| GREEN build | `cmake --build build --target ShellHomesTest AccessibleShellSizingTest -j4` | 0 | `build-3.log` |
| GREEN | `ctest -R '^(ShellHomesTest\|AccessibleShellSizingTest)$' --output-on-failure` | 0 | `test-green-3.log` |
| 4b patch | `git diff -- src/gui/shell/ShellOverflow.cpp include/ShellOverflow.h > .../logs/fix.patch` | 0 | - |
| 4b revert | `git apply -R .../logs/fix.patch` | 0 | - |
| 4b RED build | `cmake --build build --target ShellHomesTest -j4` | 0 | `build-6-red.log` |
| 4b RED test | `ctest -R '^ShellHomesTest$' --output-on-failure` | 8 (1 case FAIL, output above) | `test-red-2.log` |
| 4b restore | `git apply .../logs/fix.patch` | 0 | - |
| 4b GREEN build | `cmake --build build --target ShellHomesTest AccessibleShellSizingTest -j4` | 0 | `build-7-green.log` |
| 4b GREEN test | `ctest -R '^(ShellHomesTest\|AccessibleShellSizingTest\|TouchLayoutTest\|ShellTest)$' --output-on-failure` | 0 (4/4) | `test-green-5.log` |
| family again, final code | same `ctest` selection | 0 (4/4) | `test-green-6.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) | `gates-1.log` |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-harness.py build/zene .../shots/new-p16-225-shell.png` | 0 | `gui-harness-1.log` |

`gates-1.log`:

```
feature-check kads-new-p16-225 (base 8e48d6bd3, 3 changed files; logs in .../logs/gates)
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

## GUI artifact and its limitation

`shots/new-p16-225-shell.png` (1600x1000, 63809 bytes, sha256
`cd27c1deedf9141c3d29b6506ac8de80fe5bf7145d1bed3aa18e111b9704fdb0`) is the product's own `window.screenshot` of the
real `build/zene` window, driven over the control socket (`window.get_state` then `window.screenshot`), from the GUI
harness above. It renders the shell with the changed entry point - the footer's switch row - in it, at 1600x1000.

What it cannot show, and why: the state this fix changes only exists in a row narrower than its gaps plus More
(a row at or below ~64 px for the footer's three `space::lg` gaps). The full window never hands a row that little, and
the control surface has no window-resize command (the `window.*` ids in
`tools/mcp-zene-control/zene_control/commands_snapshot.json` are listed by `window.get_state`, `window.screenshot`,
`window.toggle`, ... - none resizes the window). Three attempts were made and are recorded here rather than hidden:

1. A widget-level capture of the driven row inside `ShellHomesTest` rendered unthemed (a near-blank strip: that suite
   has no `GuiApplication`, so the shell palette is not applied). It was removed rather than offered as proof.
2. A new real-GUI test target could not be built: the lane build tree refuses reconfiguration -
   `cmake -S . -B build` -> `bunny-guard: configuring is the parent's job; the lane build tree is already configured.`
   (`configure-1.log`, EXIT 97).
3. Driving the layout-managed toolbar row inside `TouchLayoutTest` (a real `GuiApplication`) does not hold: the
   toolbar's layout restores the row before it renders - the captured row was 1152x44, not the 44 px it was set to -
   so that case would have passed without the fix. It was reverted, not shipped.

The behaviour itself is proven by the regression test above (red/green exit codes) and by the same row being the one
the footer and the note editor's toolbar build (`ShellChrome.cpp:474-493`, `NoteEditorToolbar.cpp:177`).

## Self-check

- **The regression test fails with the product change reverted and passes with it (exit codes).** Reverted
  (`test-red-2.log`, EXIT 8): `More is 14x24 at 14,4 on a 28 px row (its own width 28, widest gap 120)` and
  `Actual (row->fitting()) : 2 / Expected (Fit::Compact) : 1`. Restored (`test-green-5.log`, EXIT 0; final code
  `test-green-6.log`, EXIT 0). `fix.patch`, `git apply -R` and `git apply` all EXIT 0.
- **The test is deterministic.** No wall clock, no sleeps, no threads: `QWidget::resize()` delivers the resize event
  synchronously, `ShellOverflowRow::resizeEvent` -> `refit()` runs in it, `QLayout::activate()` places the children,
  and the oracle is the row's `fitting()` plus the widgets' geometry and the `QSpacerItem` size hints. The row lives
  in a host with no layout, so no second pass of the parent layout can move it.
- **The fix is at the cause and complete; callers and siblings checked.** The gap is the cause: it is now collapsible
  data (`m_gaps`) the fitting can give up, and the minimum stops claiming it. The two paths into `shelloverflow::fit()`
  were checked: `ShellOverflowRow::refit()` (fixed, `ShellOverflow.cpp:223`) and `ShellHeader::refit()`
  (`ShellChrome.cpp:346`), which passes its own `available` and sets its strip's floor from the layout's real
  `minimumSize()` (`stripFloor`) - it has no `addSpacing()` gaps of its own and is unchanged. Consumers of
  `ShellOverflowRow::addSpacing()`: `ShellChrome.cpp:477,479,481,493` (footer switches) and
  `NoteEditorToolbar.cpp:174,243,275,326` / `NoteEditorMenus.cpp:223` (note editor toolbar); all keep their gaps when
  there is room and lose them only when the row cannot hold them plus More. `minimumSizeHint()`'s only other reader is
  the parent layout (`AccessibleShellSizingTest::theAccessibleShellsMinimumFitsA1600PixelScreen` still passes).
- **No collateral damage.** No file format, save, load or undo path is touched (GUI layout only); no command id,
  schema, snapshot or manual changes, so `ControlCommandsSnapshot` and the canary are untouched. Existing tests of the
  same row and of the shell still pass: `ShellTest`, `ShellHomesTest`, `TouchLayoutTest`,
  `AccessibleShellSizingTest` - 4/4, EXIT 0 (`test-green-6.log`). Rows that have room keep their gaps
  (`widestGap(row) == 120` asserted at 1000 px in the new case); a row below More's own width still shows More with
  every control in its menu (asserted at 4 px).
- **Realtime.** No audio-thread code is touched: the change is `src/gui/shell/ShellOverflow.cpp` layout code, on the
  GUI thread, in `resizeEvent`. No allocation, lock, wait, log or signal is added anywhere on a render path.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed: the verdict is FIXED, with the failing run above as the evidence.

## Other findings

- `ShellHeader::refit()` (`src/gui/shell/ShellChrome.cpp:338-360`) has the same shape of risk for the strip spacings
  added by `ShellHeader::addStripSpacing()` (they sit before the stretch, so a squeezed strip squeezes them against
  the later buttons), but its floor comes from `m_stripLayout->minimumSize()` and the finding is about
  `ShellOverflowRow`; not changed here.
- `ShellOverflowRow::minimumSizeHint()` ignores the layout spacing between the More button and the fixed widgets, so a
  row placed exactly at that minimum is still a few pixels short. The gaps no longer take part, so the squeeze the
  finding reports is gone; making the hint equal the layout's real minimum would change every consumer's minimum and
  is left alone.

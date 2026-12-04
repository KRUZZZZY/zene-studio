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

## GUI artifact: the driven narrow row (round 2)

The finding's state is a row narrower than its gaps plus More. Two drivers ran, both logged:

- **The real note editor's toolbar row** (`TouchLayoutTest::aNarrowEditorKeepsTheToolbarsMoreButton`, added this round):
  the case narrows a real `NoteEditor` in 20 px steps, as a person drags its edge, until its toolbar row is narrower
  than the group gaps it added plus its More button; the editor stops at its own minimum (466 px with the fix, 498 px
  without it, because the row's minimum used to claim the gaps) and the row's fitting gives the gaps up.
  `shots/after/new-p16-225-toolbar-narrow.png` (466x52, sha256
  `ca0147c37f69cd24324f3f15572577f11dde29a7c364649695d950d107e167db`) is that toolbar, opened and checked: the grid
  field (1/16), NO SCALE and NOTES keep their size and the More button (the chevron, 48 px, in its focus ring) is
  visible at full width on a 318 px row whose group gaps are gone - `CAPTURE bar=466 row=318 more=48/48 gap=0`.
- **The same driver with the product change reversed** (`gui-capture-before-2.log`, EXIT 1):
  `shots/before/new-p16-225-toolbar-narrow.png` (498x52, sha256
  `84344be0d3273a1de58c89322328f06bf947e57d175c0b82a7241e253771aa7b`) - the editor cannot get narrower than 498 px and
  the gaps are still there (`CAPTURE bar=498 row=350 more=48/48 gap=8`), then
  `'widestGap(row) == 0 && row->moreButton()->isVisible()' returned FALSE` fails. That is the state the fix changes.
- **The product's own `window.screenshot`** of the real window, taken by the same test run through the control
  registry: `shots/after/new-p16-225-window.png` (1600x1000, sha256
  `43cdbe4d421428f10bdbc46f1e723de832fabce6f2dfb3df2066e789d4bc0322`).

Why the toolbar bar and not the whole window: the main window clamps at 949 px (`PROBE window=949 row=630 more=100/48
gap=12`, `probe-1.log`) and a bare `Shell` at 689 px (`PROBE2 shell=689 row=370 ... gap=12`, `probe-2.log`), so a
resizable window never gives the footer's switch row less than ~370 px. The note editor is the surface whose row
reaches the finding's state; its 466 px width is the editor's own minimum, reached by dragging the editor's edge.

## Round-2 commands and exit codes

| Step | Command | EXIT | Log |
|---|---|---|---|
| GUI driver, green | `QWEN_CAPTURE_DIR=.../shots/after ./TouchLayoutTest aNarrowEditorKeepsTheToolbarsMoreButton` | 0 | `gui-capture-green-3.log` |
| GUI driver, product change reversed | `git apply -R .../logs/fix.patch` then rebuild, same run into `shots/before` | 1 (1 case FAIL) | `gui-capture-before-2.log` |
| restore | `git apply .../logs/fix.patch` | 0 | `gui-capture-before-2.log` |
| rebuild after restore | `cmake --build build --target TouchLayoutTest ShellHomesTest AccessibleShellSizingTest -j4` | 0 | `build-12-green.log` |
| family | `ctest -R '^(ShellHomesTest\|AccessibleShellSizingTest\|TouchLayoutTest\|ShellTest)$' --output-on-failure` (from `build/tests`) | 0 (4/4) | `test-family-2.log` |
| whole TouchLayoutTest binary, three runs | `./TouchLayoutTest` | 0, 0, 0 (13 cases) | `test-touch-mine-1..3.log` |
| whole cycle re-run on the final file | `bash .../logs/run-red-green.sh` | 0 | `run-red-green-2.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) | `gates-1.log` |

## Self-check

- **The regression test fails with the product change reverted and passes with it (exit codes).** Reverted
  (`test-red-2.log`, EXIT 8): `More is 14x24 at 14,4 on a 28 px row (its own width 28, widest gap 120)` and
  `Actual (row->fitting()) : 2 / Expected (Fit::Compact) : 1`. Restored (`test-green-5.log`, EXIT 0; final code
  `test-green-6.log`, EXIT 0). `fix.patch`, `git apply -R` and `git apply` all EXIT 0.
- **The test is deterministic.** No wall clock, no sleeps, no threads: `QWidget::resize()` delivers the resize event
  synchronously, `ShellOverflowRow::resizeEvent` -> `refit()` runs in it, `QLayout::activate()` places the children,
  and the oracle is the row's `fitting()` plus the widgets' geometry and the `QSpacerItem` size hints. The row lives
  in a host with no layout, so no second pass of the parent layout can move it. The GUI case is deterministic the
  same way: a bounded loop of `resize()` + `processEvents()` (no sleep, timer or thread) that ends at the editor's
  own minimum width, and the same geometry/size-hint oracle read synchronously afterwards.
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
- **The GUI artifact shows the driven state (round 2).** The driver is the new `TouchLayoutTest` case
  `aNarrowEditorKeepsTheToolbarsMoreButton`: it narrows the real note editor (real chrome, real theme,
  `GuiApplication`) until its toolbar row is narrower than its gaps plus More, then asserts (gaps given up, More
  visible, More at its full size and inside the row, targets still 8 px apart) and renders. Both pictures were opened and checked: the fixed one shows the row's controls
  adjacent (no group gaps) with the More chevron at its full 48 px on a 318 px row; the reversed one, same driver,
  stops 32 px wider with the gaps still present (`gap=8`) and fails. The measured figures are in the logs
  (`CAPTURE ...`). The whole window cannot reach the state - probed: main window 949 px floor, bare shell 689 px floor.

## Other findings

- `ShellHeader::refit()` (`src/gui/shell/ShellChrome.cpp:338-360`) has the same shape of risk for the strip spacings
  added by `ShellHeader::addStripSpacing()` (they sit before the stretch, so a squeezed strip squeezes them against
  the later buttons), but its floor comes from `m_stripLayout->minimumSize()` and the finding is about
  `ShellOverflowRow`; not changed here.
- `ShellOverflowRow::minimumSizeHint()` ignores the layout spacing between the More button and the fixed widgets, so a
  row placed exactly at that minimum is still a few pixels short. The gaps no longer take part, so the squeeze the
  finding reports is gone; making the hint equal the layout's real minimum would change every consumer's minimum and
  is left alone.

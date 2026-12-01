FIXED

# gui-1201-session-open-the-command-palette-and-run-e7d694fc07a6 - the palette stays open after a command

## Verdict: REAL, fixed at the cause

The finding is right about the mechanism and about the line. `CommandPalette::runRow` decided whether the
palette closes from the entry's KIND, not from whether the entry ran anything:

    // (as found) src/gui/CommandPalette.cpp:421
    const bool leaves = !entry.action.isNull() || (entry.form && !withDefaults);

A menu action (`action` set) closes the palette; a form entry closes it too (the form is where the work
is). A **command** entry - a registry command nothing else in the menu bar carries
(`paletteRegistryEntries`, `src/gui/CommandPalette.cpp:177`) - kept it open, and the run's one-line
outcome (`outcomeOf`, `:211-214`) was written to the palette's own status label. So the sweep's
`Undo: done` is exactly `runNow` returning `"%1: done"` with the palette still on screen.

Why the sweep saw the command entry and not the Edit > Undo action: `MainWindow` declares those two
actions through `data()`, not the property the palette reads -
`m_undoAction->setData(QStringLiteral("control.undo"))` (`src/gui/MainWindow.cpp:407`), while
`walk()` reads `action->property("controlCommand")` (`src/gui/CommandPalette.cpp:96`). With an empty
journal the Undo action is also disabled (`src/gui/MainWindow.cpp:1597`,
`m_undoAction->setEnabled(Engine::projectJournal()->canUndo())`), and `walk` skips a disabled action
(`src/gui/CommandPalette.cpp:91`). The row that answered "undo" was therefore the registry command
`control.undo`, and it was the one that did not close. The capture below shows exactly that row.

The owner's contract (the finding) is that Enter runs the highlighted entry and the palette closes. The
palette is a launcher: it is not a window in which to read a result, and the same key already closed it
for a menu action. Nothing in the tree documents the stay-open as intended - the only statement of it was
the comment above that line - and the product's own limitation list says results "still float briefly"
(`docs/KNOWN-LIMITATIONS.md:3036`), not that the palette holds them.

## Fix

`src/gui/CommandPalette.cpp`:

- `bool runsNow(const PaletteEntry& entry, bool withDefaults)` - new, `:421-426`, under the comment at `:417-420`: a menu action runs; an
  argument-free command runs; a form entry runs only for "Run with defaults" **and** when the selection
  fills its required arguments (`paletteCanRunWithDefaults`, `:263`, the same predicate the secondary
  button's visibility already uses, `:396`). Anything else dispatches nothing.
- `runRow` `:438`: `const bool leaves = runsNow(entry, withDefaults);` replaces the kind test at the old
  `:421`. The hide-before-run and close-after-run order is untouched, so a menu action's dialog is still
  not stacked under the palette, and the palette still goes before a form opens.

The boundary is deliberate and is the half that keeps the change honest: a run that dispatches **nothing**
- a form left to configure, or a "Run with defaults" refused for a missing argument - leaves the palette
open, because the refusal string ("`X needs Fields: use Configure`", `:271-281`) is the only place that
reason exists. Closing on those would have changed behaviour outside the bug and hidden a refusal.
`runRow`'s own complexity fell (CCN 8 -> 6, lizard 1.24.0, `ccn-1.log` / `ccn-2-before.log`); the helper is CCN 5.

Siblings checked and deliberately unchanged: `paletteActivate` / `paletteRunWithDefaults` keep their
contract (they still return the outcome string, and `ShortcutsPage::runRow`
(`src/gui/ShortcutsPage.cpp:169-174`) keeps that reference page open on purpose and only ever runs menu
actions - `m_entries.at(row).action.isNull()` returns false first); `m_status` still shows the outcome for
the refusal path; `itemFor`, the ranking, the confirmation question and the registry contract are not
touched. Every caller of `runRow` (the Run button, `itemActivated`, and Return/Enter from the filter or
the list, `:353-357` and `:462`) now follows the one rule.

No header changed, so no other target includes anything new. Nothing runs on the audio thread (all of this
is GUI-thread dispatch), no undo step is added, no command was registered or changed, and no saved data or
file format is involved.

## Tests

`tests/src/gui/CommandPaletteTest.cpp` (the existing file for this area - no new target; see "Other
findings" on why):

- `enterOnACommandEntryRunsItAndClosesThePalette` (`:486`) - the reported bug. A real `CommandPalette`
  over the test's menu bar, queried for the argument-free command `palettetest.noop`, is shown, and Return
  is sent to its filter field with `QTest::keyClick` (the key the sweep pressed). It asserts the row is a
  command entry (`action.isNull()`), that the handler ran exactly once (`g_noopRuns`), and that the
  palette is no longer visible. **Fails without the fix** (see RED logs).
- `aRefusedRunWithDefaultsLeavesThePaletteOpen` (`:504`) - the boundary. Shift+Enter on the form command
  `palettetest.needs_arg`, whose required `x` the selection cannot fill: `paletteCanRunWithDefaults` is
  false and the palette must stay visible. It fails if the fix over-closes (an "always close"
  implementation).
- `thePaletteClosesAfterTheCommandItRan` (`:522`) - the GUI artifact. The REAL `GuiApplication`: the
  product's own View > Command Palette... action (`window.command_palette`, found by the property it
  declares) is triggered, "undo" is typed into the palette's filter with `QTest::keyClicks`, the row whose
  ID column is `control.undo` is selected, and Return goes to the list. The palette must be gone
  afterwards. Both states are rendered with the product's own `window.screenshot` command
  (`src/gui/ControlCommandsShell.cpp:393-432`): the palette in its `window: "active"` form, the main
  window in its default form. No wall clock, no sleep: `QTest::keyClicks`/`keyClick` deliver the events
  synchronously and the assertions read the state they leave.

Test matrix: normal path - an argument-free command entry runs and the palette closes (the regression);
failure path - a "Run with defaults" that would be refused dispatches nothing, so the palette stays and
the reason is readable (the boundary slot); exhaustion - the palette with no match is unchanged
(`aPrefixRanksFirstAndNothingMatchesNothing` still asserts `paletteMatches(entries, "zzqq")` is empty, and
`runRow` keeps its `row < 0 || row >= m_shown.size()` guard, so an empty list still answers false);
reconfiguration path - the same rule covers the list's "Run with defaults" (a form whose selection does
fill its arguments runs and closes, `shiftEnterWithListFocusRunsFormDefaults` still passes with its
handler count asserted); audio-thread constraints - nothing was added there, the whole change is GUI-thread
dispatch; supported platforms - Qt 5.15 and Qt 6 (`QMetaObject::invokeMethod`, `QTest::keyClicks`,
`QApplication::topLevelWidgets`, `QWidget::grab` - no Qt-6-only API), MSVC-safe (no new headers in the
product, `LMMS_EXPORT` untouched).

## Evidence

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-open-the-command-palette-and-run-e7d694fc07a6.r1/logs/`.
Commands were run from the worktree unless the working directory is stated as `build/tests`.

| Step | Command | Exit | Result |
| --- | --- | --- | --- |
| baseline build (before the test edit, old binary) | `cmake --build build --target CommandPaletteTest -j4` (`build-1-baseline.log`) | 0 | builds; `./CommandPaletteTest -functions` shows the 13 old slots, so this binary does not count as a run of the new ones |
| RED build | `cmake --build build --target CommandPaletteTest -j4` (`build-2-red.log`) | 0 | recompiles the test with the two new slots |
| RED test (product unfixed) | `cd build/tests && ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-2-red.log`) | **8** | `FAIL! : ...enterOnACommandEntryRunsItAndClosesThePalette() '!palette.isVisible()' returned FALSE. (the palette stayed open after the command it ran reported its result) Loc: [../../tests/src/gui/CommandPaletteTest.cpp(451)]`; `Totals: 16 passed, 1 failed` |
| GREEN build | `cmake --build build --target zene CommandPaletteTest -j4` (`build-3-green.log`) | 0 | `Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/CommandPalette.cpp.o`, `Linking CXX executable ../zene`, `Linking CXX executable CommandPaletteTest` |
| GREEN test | the same ctest command (`test-3-green.log`) | **0** | `100% tests passed out of 1` |
| 4b reverse | `git diff -- src/gui/CommandPalette.cpp > <logs>/fix.patch` (`red-1-apply.log`) | **0** | 40-line patch, product hunk only |
| 4b reverse | `git apply -R <logs>/fix.patch` (`red-1-apply.log`) | **0** | `git status` shows only the test file modified |
| 4b RED build | `cmake --build build --target zene CommandPaletteTest -j4` (`build-8-redproof.log`) | **0** | `Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/CommandPalette.cpp.o` - the reverted product really was rebuilt |
| 4b RED test | the same ctest command (`test-6-redproof.log`) | **8** | `Totals: 16 passed, 2 failed`: `...enterOnACommandEntryRunsItAndClosesThePalette() ... Loc: [...(451)]` **and** `...thePaletteClosesAfterTheCommandItRan() 'openPalette() == nullptr' returned FALSE. (the palette stayed open after control.undo ran) Loc: [...(547)]` |
| 4b RED capture | `QWEN_CAPTURE_DIR=<logs>/shots-red ./CommandPaletteTest thePaletteClosesAfterTheCommandItRan` (`test-7-redproof-capture.log`) | **1** | the same failure; only `palette-open-typed-undo.png` is written, because the run stops at the assertion |
| 4b restore | `git apply <logs>/fix.patch` (`green-1-apply.log`) | **0** | both files modified again |
| 4b GREEN build | `cmake --build build --target zene CommandPaletteTest -j4` (`build-9-greenproof.log`) | **0** | rebuilt |
| 4b GREEN test | the same ctest command (`test-8-greenproof.log`) | **0** | `100% tests passed out of 1` |
| 4b GREEN capture | `QWEN_CAPTURE_DIR=<logs>/shots ./CommandPaletteTest thePaletteClosesAfterTheCommandItRan` (`test-9-greenproof-capture.log`) | **0** | `Totals: 3 passed, 0 failed`; both PNGs written |
| family build | `cmake --build build --target CommandPaletteTest ShortcutsPageTest CommandFormTest -j4` (`build-10-family-final.log`) | **0** | the three targets, after the restore |
| family test | `cd build/tests && ctest -R '^(CommandPaletteTest\|ShortcutsPageTest\|CommandFormTest)$' --output-on-failure` (`test-10-family-final.log`) | **0** | `100% tests passed out of 3` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`) | **0** | `RESULT: PASS`, 8/8: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length ("no new item in your files") |

The captures (the interaction driven and the state it leaves):

- `logs/shots/palette-open-typed-undo.png`, 76480 bytes,
  `sha256 7437e0711ba49a62a1b330b151c8d1f9a20f76053f0067e38a9439a98e639d8e` - the real palette with
  `undo` typed in its filter and the green-highlighted row reading ID `control.undo`, Where `Control`
  (the sweep's row, and the one the bug was about). Rendered by `window.screenshot {window: "active"}`.
- `logs/shots/palette-closed-after-undo.png`, 121367 bytes,
  `sha256 12e555d42899821e54a36b7fa9383d1398690dd00e6a91e0432457a7999cff9a` - the same session after
  Enter on that row: the main window, View menu present, no palette. Rendered by `window.screenshot`
  (default `main`). The identical file is red-side absent: with the fix reverted only the first PNG
  exists, because the run fails at `openPalette() == nullptr`.

Files committed: `src/gui/CommandPalette.cpp`, `tests/src/gui/CommandPaletteTest.cpp`, this report. Both
changed files are fork-NEW sources already listed in `tests/fork-sources.txt` (`src/gui/CommandPalette.cpp`,
`tests/src/gui/CommandPaletteTest.cpp`), so `tests/upstream-modifications.txt` needs no entry and
`tests/all-sources.txt` does not change - the `fork-sources`, `all-sources-reproduce` and
`no-upstream-regression` gates above say so.

## Self-check

Five pre-submit ASK items, each answered with the evidence; `submit_check.py` (`submit-1.log`, EXIT 0)
printed them in this order.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   RED with the product change reverted by the reverse patch: `red-1-apply.log` `git diff -- ...
   src/gui/CommandPalette.cpp` DIFF_EXIT=0, `git apply -R .../fix.patch` REVERT_EXIT=0, rebuild
   `build-8-redproof.log` EXIT=0 (its own log shows `Building CXX object
   src/CMakeFiles/lmmsobjs.dir/gui/CommandPalette.cpp.o`), then `test-6-redproof.log` **EXIT=8** -
   `'openPalette() == nullptr' returned FALSE` and `'!palette.isVisible()' returned FALSE`, `Totals: 16
   passed, 2 failed`. GREEN with it re-applied: `green-1-apply.log` APPLY_EXIT=0, `build-9-greenproof.log`
   EXIT=0, `test-8-greenproof.log` **EXIT=0**. The standalone capture run is red at
   `test-7-redproof-capture.log` **EXIT=1** and green at `test-9-greenproof-capture.log` **EXIT=0**. The
   first RED (`test-2-red.log`, **EXIT=8**) was taken before the fix was ever written, so the test was
   never merely describing the code.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No timer, sleep or clock is
   used anywhere in the three slots. The seams are the widget itself and the public palette API:
   `QTest::keyClick`/`QTest::keyClicks` deliver a key press to the filter field or the list synchronously
   (`QApplication::notify` -> the palette's `eventFilter`), the run is a synchronous
   `ControlRegistry::invoke`, and every assertion reads the state that call left (`QCOMPARE(g_noopRuns,
   before + 1)`, `palette.isVisible()`, `openPalette() == nullptr`). The capture's two states come from
   the product's own `window.screenshot` command, with no readiness polling; the only event-loop turns are
   `QCoreApplication::processEvents()` after `show()`, which coalesces pending posted events rather than
   waiting for a time, and `WA_DeleteOnClose`-deleted palette is asserted through
   `QApplication::topLevelWidgets()`, so the check does not depend on when the delete lands. No skip
   (`QSKIP`, `QEXPECT_FAIL` or any other) was added.
3. **"The fix is at the cause and complete: every caller and sibling was checked."** The cause is the
   decision rule in `runRow` (`src/gui/CommandPalette.cpp:421` as found, now `:438` through
   `runsNow`, `:421-426`). Callers of `runRow`: the Run button (`:356`), `itemActivated` (`:353`), the
   Return/Enter arm of `eventFilter` (`:462`), `activateRow` (`:404-407`) and `runRowWithDefaults`
   (`:409-412`) - all of them go through the one rule, so the mouse and both keys behave alike. Siblings:
   `paletteActivate` and `paletteRunWithDefaults` keep their documented contract (they still return the
   outcome string, `include/CommandPalette.h:88-101`, the declarations at `:92` and `:101`), and `ShortcutsPage::runRow`
   (`src/gui/ShortcutsPage.cpp:169-174`) - the other path into `paletteActivate` - is unchanged and stays
   consistent, because it only ever runs menu actions (`action.isNull()` returns false first) and its own
   page stays open by design. The wider type checked: `entry.irreversible`, `entry.form` and
   `entry.command` are read, none is written; the capture's real-application run covers the
   `window.command_palette` path (`src/gui/ControlCommandsShell.cpp:198-217`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** No limit or check was added at all -
   the change replaces one boolean expression and adds a predicate over the same fields. Nothing in the
   save or load path is touched: no header, no `Song`/record/undo/transport file, no file format, no
   `z:provenance` journal, no command id, no registry entry, no undo step. Old projects therefore load
   exactly as before, and the only behaviour that changes is whether the palette window hides after a run
   that dispatched something. The family run
   `^(CommandPaletteTest|ShortcutsPageTest|CommandFormTest)$` is **EXIT=0**, 3/3
   (`test-10-family-final.log`), and the 8 gates pass (`gates-1.log`, EXIT 0). Audio thread: nothing was
   added there - the change is GUI-thread dispatch and allocates, locks, waits and logs nothing.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."** Not
   claimed: the verdict is REAL and fixed, and the "Verdict" and "Fix" sections above give the
   file:line cause and the change. (The one judgement call, recorded rather than hidden: the product's
   comment at the old `:420` said a command "stays open to report its result", and no other document
   repeats it - the owner's expected use and the palette's own behaviour for every other kind of entry
   are the contract this fix follows.)

**Unverified:** the palette's own `m_status` line is no longer visible after a successful run (it never
was after a menu action). A command that FAILS from the palette therefore closes with its reason
unwritten - the product's channel for that is the main window status bar (`dispatchShellCommand`,
`src/gui/ControlCommandsShell.cpp:504-517`), which this change does not use. Recorded under Other
findings rather than fixed here, since it is a second entry point.

## Other findings

- **The same command is listed twice.** `Edit > Undo` and `Edit > Redo` declare their command through
  `QAction::data()` (`src/gui/MainWindow.cpp:407-408`) while `CommandPalette::walk` reads the dynamic
  property `controlCommand` (`src/gui/CommandPalette.cpp:96`), so `control.undo`/`control.redo` are not
  recognised as "already carried by a menu" and appear again as registry rows. The capture shows it from
  the other side: with the journal empty the menu action is disabled and only the registry row remains.
  Not fixed here - which channel an action declares with is the agent-surface gate's subject
  (`src/core/ControlCommandsSurface.cpp:151-156` accepts `data()` as a weaker channel), and it is outside
  this finding.
- **A failed command's reason is lost on close** (`m_status`, described above). The palette could route it
  to the status bar the way `dispatchShellCommand` does for menus; that is a second change and needs its
  own decision.
- **No new test target.** This lane's build tree refuses a reconfigure (`bunny-guard: configuring is the
  parent's job ... exit 97`, `build-5-reconfigure.log`), so the GUI capture lives in the already-registered
  `CommandPaletteTest` target instead of a `*CaptureTest` of its own. Nothing is lost: that binary already
  runs the real `GuiApplication` (`guitest::startGui`, `tests/src/gui/GuiTestApplication.h`), and the slot
  drives the product's own View menu entry.

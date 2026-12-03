FIXED

# gui-1201-session-open-the-command-palette-and-run-e7d694fc07a6 - the palette stays open after a command

## Verdict: REAL, fixed at the cause; round 2 repairs the two regressions round 1 introduced

The finding is right about the mechanism. `CommandPalette::runRow` decided whether the palette closes from
the entry's KIND, not from what the run did:

    // as found, src/gui/CommandPalette.cpp:421
    const bool leaves = !entry.action.isNull() || (entry.form && !withDefaults);

A menu action closed the palette; a form entry closed it too (the form is where the work is); a **command**
entry - a registry command no menu carries (`paletteRegistryEntries`, `:177`) - kept it open and wrote the
run's one-line outcome to its own label (`outcomeOf`, `:213`). The sweep's `Undo: done` with the palette
still on screen is exactly that path. It was reached because `Edit > Undo` declares its command through
`QAction::data()` (`src/gui/MainWindow.cpp:407`) while `walk()` reads the property `controlCommand`
(`src/gui/CommandPalette.cpp:96`), and with an empty journal that action is disabled and skipped (`:91`);
so "undo" landed on the `control.undo` registry row, the one that did not close. The capture shows it.

**What round 1 got wrong, and this round repairs.** Round 1 made the close follow `runsNow()` = "did the
entry dispatch?", which (a) sent a *Configure* form back to "stay open", so the palette sat under the form
it opened, and (b) closed the palette over a failed command and over a declined confirmation, hiding the
only place those reasons are written. Both are named in the review, both are now covered by a test, and
both are proved red against the round-1 code below.

## The fix (round 2), `src/gui/CommandPalette.cpp`

- `opensItsOwnWindow(entry, withDefaults)` - `:447-450` - is the ORIGINAL hide-before-run rule: a menu
  action (it triggers its own dialog) or a form opened to configure. The form case is therefore back to
  hide-and-close before `CommandRun.cpp:139` shows the form, exactly as it was before round 1.
- `activate(entry, withDefaults, parent, bool& ran)` - `:272-286` - is now the ONE implementation behind
  `paletteActivate` (`:290`) and `paletteRunWithDefaults` (`:304`): action, argument-free command, form,
  and the "Run with defaults" argument gathering, in the same order and with the same strings. It reports,
  through `ran`, whether something was dispatched **and reported success**: `outcomeOf` (`:213`) sets it
  from `result.ok`, `runNow` (`:221`) from the dispatch, `activateAction` (`:247`) from the trigger, and
  `openForm` (`:260`) keeps it false (the form answers, not the palette).
- `runRow` - `:454-469` - hides first when `opensItsOwnWindow`, then closes on `if (hides || ran)` (`:467`).
  So: a successful command closes the palette (the reported bug); a form still leaves it for the form; and
  a run that dispatched nothing (a missing argument, a declined confirmation) or that FAILED keeps the
  palette with its line on screen.

Complexity (lizard 1.24.0, `ccn-2-final.log`): `runRow` 6, `activate` 6, `enterTopRow` 4,
`opensItsOwnWindow` 3, `activateAction` 3, `openForm` 2, `outcomeOf` 2, `answerWhileRunning` 3,
`statusText` 3, `undoDepth` 1 - all at or under 10. `tests/src/gui/CommandPaletteTest.cpp` is now under the 500-code-line
cap (`gate-filelength-1.log` reported 574 before the compaction; `gate-filelength-2.log` is `PASS`), after the new coverage was compacted onto one driver and
two pre-existing hand-rolled row scans were replaced with the shared `rowOfId`.

Siblings and callers checked: `paletteActivate` / `paletteRunWithDefaults` keep their documented contract
(`include/CommandPalette.h:88-101`) and their exact strings; `ShortcutsPage::runRow`
(`src/gui/ShortcutsPage.cpp:169-174`) - the other path into `paletteActivate` - is untouched and stays
consistent (it only ever runs menu actions, and that reference page stays open by design); every caller of
`runRow` (the Run button `:383`, `itemActivated` `:380`, Return/Enter in `eventFilter` `:487`,
`activateRow` `:431-434`, `runRowWithDefaults` `:436-439`) goes through the one rule. No header changed, so no other target
includes anything new. GUI thread only: nothing added on the audio path, no undo step added, no command
registered or changed, no saved data or file format touched.

## Tests, and what each one holds

`tests/src/gui/CommandPaletteTest.cpp`, all driving the widget with real keys through one driver,
`enterOnTopRow` (`:211`) - a real `CommandPalette` over the test's menu bar, filtered, shown, Return on the
top row with the person's modifiers; it answers whether the palette is still on screen and leaves the
result line:

- `enterOnACommandEntryRunsItAndClosesThePalette` (`:502`) - **the reported bug**. The argument-free
  command `palettetest.noop` runs once and the palette is gone. PROOF A below is red on it.
- `openingAFormHidesThePaletteFirst` (`:522`) - **review point 1**. Enter on the form command
  `palettetest.needs_arg` (parented to a host widget) leaves the palette hidden AND a real `CommandForm`
  with field `x` open under that host. PROOF B below is red on it.
- `aFailedCommandLeavesItsReasonOnScreen` (`:533`) - **review point 2, failure**. The new fake
  `palettetest.fails` (a flag on the existing `registerFakes` registrar) refuses with "the fake refuses on
  purpose"; the palette stays and that line is on its label. PROOF B is red on it.
- `aDeclinedConfirmationLeavesItsCancellationOnScreen` (`:542`) - **review point 2, cancellation**. The
  real irreversible `safestart.clear`, answered **No** through `answerWhileRunning` (`:192`, a zero-delay
  timer that clicks the modal button from inside its own event loop - no wall clock, no sleep); the palette
  stays and its label reads "cancelled". PROOF B is red on it.
- `aRefusedRunWithDefaultsLeavesThePaletteOpen` (`:512`) - the exhaustion/refusal edge: Shift+Enter on a
  form whose required argument the selection cannot fill dispatches nothing, so the palette stays with
  "use Configure".
- `thePaletteClosesAfterTheCommandItRan` (`:562`) - **review point 3**, the GUI artifact with a real undo:
  `track.add` puts a "Bass" instrument track in the project, `capture` (`:603`) renders the arranger, the
  product's own View > `Command Palette...` entry (`window.command_palette`, found by the property it
  declares, `paletteEntry` `:147`) opens the palette, "undo" is typed into its filter with
  `QTest::keyClicks`, the row whose ID column is `control.undo` is selected, and Return goes to the list.
  Then: no visible `CommandPalette` (`openPalette`, `:157`) **and `control.undo_depth` fell** - the undo
  really happened - and the arranger is captured again with no Bass track.

Test matrix: normal path (a command runs and the palette closes); failure (a refused command keeps its
line); cancellation (a declined confirmation keeps its line); form/config (the palette leaves before the
form opens, and a missing argument keeps the palette with its reason); exhaustion (an unmatched query
still answers `rowOfId` -1 / `enterOnTopRow` false, and `runRow` keeps its `row < 0 || row >= m_shown.size()`
guard, so an empty list still answers false - `aPrefixRanksFirstAndNothingMatchesNothing` unchanged);
reconfiguration (the same rule covers "Run with defaults" from the list, and
`shiftEnterWithListFocusRunsFormDefaults` still passes with its handler count asserted); audio thread
(nothing added - the whole change is GUI-thread dispatch); platforms (Qt 5.15 and Qt 6: `QTest::keyClick`,
`QMetaObject::invokeMethod`, `QApplication::topLevelWidgets`, `QWidget::grab`; no Qt-6-only API, no new
header on the product side, MSVC-safe).

## Evidence

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-open-the-command-palette-and-run-e7d694fc07a6.r2/logs/`.
Commands ran from the worktree unless the working directory is stated as `build/tests`.

| Step | Command | Exit | Result |
| --- | --- | --- | --- |
| build (round-2 fix) | `cmake --build build --target zene CommandPaletteTest -j4` (`build-1.log`) | **0** | `Building CXX object src/CMakeFiles/lmmsobjs.dir/gui/CommandPalette.cpp.o`, relink `zene` and the test |
| first run of the new slots | `cd build/tests && ./CommandPaletteTest` (`test-1-new-slots.log`) | **1** | 20 passed, 1 failed: my `undoDepth()` read the wrong reply key (`undo`); the product was right, and the helper was corrected to `control.undo_depth`'s `depth` (`UndoCommandsUndo.cpp` result schema) |
| rebuilt + full run | `cmake --build build --target CommandPaletteTest -j4` (`build-2.log`), `./CommandPaletteTest` (`test-2-new-slots.log`) | **0** | `Totals: 21 passed, 0 failed`; the three PNGs written |
| *(the round restart reverted uncommitted work)* | - | - | the prepare step saved it as `pre-leftover.patch` and restored the tree; `git apply` of that patch (`reapply-1.log`, **REAPPLY_EXIT=0**) put the identical change back |
| rebuilt + full run after the restore | `cmake --build build --target zene CommandPaletteTest -j4` (`build-3-restored.log`), `./CommandPaletteTest` (`test-3-restored.log`) | **0**, **0** | `Totals: 21 passed, 0 failed` - committed as `bd8282adcc` so it cannot be lost again |
| **PROOF B** (round-1 product code) diff/revert | `git diff d23d6ee973 HEAD -- src/gui/CommandPalette.cpp > <logs>/fix-round1.patch && git apply -R <logs>/fix-round1.patch` (`proof-B2.log`) | **0**, **0** | the file then holds round 1's `runsNow` (`PRODUCT_NOW_runsNow=bool runsNow(...)` in the log) |
| PROOF B build + test | `cmake --build build --target zene CommandPaletteTest -j4` (`build-9-proofB.log`), `cd build/tests && ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-10-proofB-red.log`) | **0**, **8** | `Totals: 18 passed, 3 failed`: `openingAFormHidesThePaletteFirst` ("the palette stayed on screen while it opened a form"), `aFailedCommandLeavesItsReasonOnScreen` ("the palette closed over a command that failed"), `aDeclinedConfirmationLeavesItsCancellationOnScreen` ("the palette closed on a declined confirmation") - **exactly the two regressions the review names** |
| PROOF B restore | `git apply <logs>/fix-round1.patch` (`proof-B2.log`) | **0** | |
| **PROOF A** (pristine base product code) diff/revert | `git diff e7d694fc07 HEAD -- src/gui/CommandPalette.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` (`proof-A2.log`) | **0**, **0** | |
| PROOF A build + test | `cmake --build build --target zene CommandPaletteTest -j4` (`build-10-proofA.log`), same ctest (`test-11-proofA-red.log`) | **0**, **8** | `Totals: 19 passed, 2 failed`: `enterOnACommandEntryRunsItAndClosesThePalette` ("the palette stayed open after a command entry ran") and `thePaletteClosesAfterTheCommandItRan` ("the palette stayed open after control.undo ran") - **the reported bug** |
| PROOF A restore + rebuild | `git apply <logs>/fix.patch` (`proof-A2.log`), `cmake --build build --target zene CommandPaletteTest -j4` (`build-11-restored.log`) | **0**, **0** | |
| GREEN, capture | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/shots ./CommandPaletteTest thePaletteClosesAfterTheCommandItRan` (`test-12-capture-green.log`) | **0** | `Totals: 3 passed, 0 failed`; three PNGs, hashes in `shots-sha256.log` |
| GREEN, whole suite | same ctest command (`test-13-green.log`) | **0** | `100% tests passed out of 1` |
| family build + test | `cmake --build build --target CommandPaletteTest ShortcutsPageTest CommandFormTest -j4` (`build-12-family.log`), `cd build/tests && ctest -R '^(CommandPaletteTest\|ShortcutsPageTest\|CommandFormTest)$' --output-on-failure` (`test-14-family.log`) | **0**, **0** | `100% tests passed out of 3` |
| file-length, honest first run | `bash tests/file-length-gate.sh --check` (`gate-filelength-1.log`) | **1** | `REGRESSION: new file over 500 lines: tests/src/gui/CommandPaletteTest.cpp (574)` - my round-2 coverage pushed the file over the cap; compacted (one driver, shared confirmation helper, shared row finder) |
| file-length after compacting | the same command (`gate-filelength-2.log`) | **0** | `PASS` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log` then `gates-2-final.log`) | **1** then **0** | `gates-1.log` is the same file-length FAIL; `gates-2-final.log` is `RESULT: PASS`, 8/8: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length ("no new item in your files") |
| tree clean | `git status --short` (`final-status.log`) | **0** | only the test file modified before the last commit; clean after it |

The three captures (the driven interaction and the state it leaves), all rendered by the product's own
`window.screenshot` command (`src/gui/ControlCommandsShell.cpp:393-432`):

- `logs/shots/arranger-before-undo.png`, `sha256 9b8271ad405b1f06584dd2da06893bfddfe0cde188feb5d2a5af09d9f8556534`
  - the real arranger with the "Bass" instrument track the run put there (`track.add`), before the palette
  is opened. `window.screenshot` default form.
- `logs/shots/palette-open-typed-undo.png`, `sha256 52bd3cb31d6a90fb19fad4ff43f8b0ac9d28d4939d9baec740800dc2dbc32677`
  - the real palette, `undo` typed in its filter, the selected row reading ID `control.undo`, Where
  `Control` - the sweep's row. `window.screenshot` with `window: "active"`.
- `logs/shots/palette-closed-after-undo.png`, `sha256 c64438c633d626ffd99cb7363bdcfc3c348a7829e4b6c2baebf3df9ec684cef0`
  - after Enter on that row: the same window with **no palette and no Bass track**. `window.screenshot`
  default form. The pair with the first PNG is the undo state change the review asked to see, and
  `control.undo_depth` falling is asserted in the slot itself.

Files committed: `src/gui/CommandPalette.cpp`, `tests/src/gui/CommandPaletteTest.cpp`, this report. Both
code files are fork-NEW sources already listed in `tests/fork-sources.txt`, so
`tests/upstream-modifications.txt` needs no entry and `tests/all-sources.txt` does not change - the
`fork-sources`, `all-sources-reproduce` and `no-upstream-regression` gates above say so.

## Self-check

The five pre-submit ASK items, each with the evidence; `submit_check.py` prints them in this order.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   PROOF A (pristine base, `test-11-proofA-red.log`) **EXIT=8** with the reported-bug slots failing; GREEN
   (`test-13-green.log`) **EXIT=0**. The reverse-patch commands and their exits are in the table
   (`proof-A2.log`: DIFF 0, REVERT 0, APPLY 0) and the rebuild after each (`build-10-proofA.log` 0,
   `build-11-restored.log` 0). PROOF B additionally shows the new guard slots red (**EXIT=8**,
   `test-10-proofB-red.log`) against the round-1 product code and green after.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No timer with a non-zero
   interval, no sleep, no clock read anywhere. The seams: `QTest::keyClick` / `QTest::keyClicks` deliver
   the key synchronously to the filter field or the list (`QApplication::notify` → the palette's
   `eventFilter`), the run is a synchronous `ControlRegistry::invoke`, and the modal confirmation is
   answered from inside its own event loop by a **zero-delay** `QTimer` (`answerWhileRunning`, `:192`) -
   the same seam the pre-existing `anIrreversibleMenuActionRequiresConfirmation` slot used, now shared by
   both. The captures are driven by the product's `window.screenshot` and their readiness is not polled;
   the "gone" assertion reads `QApplication::topLevelWidgets()`, so it does not depend on when a
   `WA_DeleteOnClose` delete lands. No skip of any kind (`QSKIP`, `QEXPECT_FAIL`, …) was added.
3. **"The fix is at the cause and complete: every caller and sibling was checked."** The cause was the
   decision input in `runRow` (kind, then in round 1 "did the entry dispatch", now "did the run succeed").
   Callers of `runRow`: Run button (`:383`), `itemActivated` (`:380`), Return/Enter in `eventFilter`
   (`:487`), `activateRow` (`:431-434`), `runRowWithDefaults` (`:436-439`) - one rule for all five.
   Siblings: `paletteActivate` (`:290`) and `paletteRunWithDefaults` (`:304`) now delegate to the single
   `activate` (`:272`) and return exactly what they returned before (their callers are `ShortcutsPage` and
   the tests, all still green); `paletteCanRunWithDefaults` (`:296`) is untouched and still drives the
   secondary button's visibility (`:423`); `openForm` keeps its `Busy` reading ("fill in its form") and
   `outcomeOf`'s strings are unchanged, so the visible text of every path is the same as before.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** No limit or check was added; the change
   is one predicate plus threading a success flag. Nothing in the save/load path is touched: no header, no
   `Song`/record/undo/transport file, no file format, no `z:provenance` journal, no command id, no registry
   entry, no undo step (the capture proves the undo is still ONE honest step: `control.undo_depth` drops by
   one and the track is gone). Old projects therefore load exactly as before. The file-length ratchet is
   satisfied by shrinking my own test file, not by moving the limit: `gate-filelength-2.log` **EXIT=0** and
   the gate's own `PASS` line, and the family run (`test-14-family.log`) is **EXIT=0**, 3/3.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."** Not
   claimed: REAL and fixed, with the file:line cause and the change above.

The four review points, each answered:

- **Form hide-and-close restored.** `opensItsOwnWindow` (`:447`) puts the Configure form back on the
  hide-and-close path; `openingAFormHidesThePaletteFirst` (`:522`) asserts the palette is hidden and a real
  `CommandForm` is open, and is red against the round-1 code (`test-10-proofB-red.log`).
- **Failure and cancellation feedback preserved.** `ran` is false for both, so `hides || ran` (`:467`)
  leaves the palette up with its line; `aFailedCommandLeavesItsReasonOnScreen` (`:533`) and
  `aDeclinedConfirmationLeavesItsCancellationOnScreen` (`:542`) assert the visible text, and both are red
  against the round-1 code.
- **The Undo interaction still closes the palette, with the red/green proof retained.** PROOF A above
  (`test-11-proofA-red.log` **8** / `test-13-green.log` **0**) is the retained proof for exactly that.
- **The screenshots now demonstrate an undo state change.** The capture slot adds a track, captures it,
  runs `control.undo` from the palette, and captures the window again with the track gone, while asserting
  `control.undo_depth` fell - so the state change is both asserted and visible (`arranger-before-undo.png`
  vs `palette-closed-after-undo.png`).

I could not reproduce the reviewer's "read-only proof log directory": this round's log directory accepted
writes from the first command (`build-1.log`, and `gate-filelength-2.log` etc. were all written here).

## Other findings

- **The same command is listed twice.** `Edit > Undo`/`Redo` declare through `QAction::data()`
  (`src/gui/MainWindow.cpp:407-408`) while `CommandPalette::walk` reads the property `controlCommand`
  (`src/gui/CommandPalette.cpp:96`), so `control.undo`/`control.redo` also appear as registry rows. Not
  fixed here: which channel an action declares with is the agent-surface gate's subject
  (`src/core/ControlCommandsSurface.cpp:151-156` accepts `data()` as a weaker channel).
- **No separate capture target.** This lane's build tree refuses a reconfigure
  (`bunny-guard: configuring is the parent's job ... exit 97`), so the GUI capture lives as a slot of the
  already-registered `CommandPaletteTest` instead of a `*CaptureTest` target, and the file-length cap had
  to be met by compacting the test file rather than by splitting it.
- **A successful run's line is not shown anywhere after the close** (it never was for a menu action). A
  *failed* run keeps it, which is what the review asked for; if the product later wants failures to close
  too, the channel for the reason would be the main window status bar (`dispatchShellCommand`,
  `src/gui/ControlCommandsShell.cpp:504-517`) - a second entry point, out of scope here.

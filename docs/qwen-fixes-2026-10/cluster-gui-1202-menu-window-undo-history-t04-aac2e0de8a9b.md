FIXED

Cluster `gui-1202-menu-window-undo-history-t04-aac2e0de8a9b` (Luna's patrol, GUI sweep 050/m0-train-61): "Undo History help text exposes an internal command ID". One bug in this job.

## Verdict: REAL

The note under the Undo History list ended with the raw command key in parentheses, right after naming the
button:

* `src/gui/UndoHistoryPanel.cpp:187` at base `30e6778447` - `"Undo to Here, to undo it and every step after it (control.history_jump); Redo brings them back."`
* The RED run printed that exact text out of the panel this session (`test-1-red.log`): `The list shows edits
  made through commands ... press Undo to Here, to undo it and every step after it (control.history_jump); Redo
  brings them back.`
* Not already fixed, and not a false positive: the earlier cluster that fixed the panel's ROWS
  (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-undo-history-panel-t04-34b5e30a245f.md:28`, `:109`) saw
  this string and recorded it as deliberately left alone ("A later sweep may still want it reworded"), so the
  text was still there at HEAD.
* Not the intended contract either: a command is shown by a name a musician reads, with its id secondary
  (`include/CommandMetadata.h:36-44`), the panel's own rows follow that rule (`commandText`,
  `src/gui/UndoHistoryPanel.cpp:73-78`), the manual says the same thing with no id
  (`data/manual/index.html:1102`: "the undo history (double-click a command, or select it and press Undo to
  Here, to go back to before it)"), and the one place the panel must still show an id - a row's tooltip -
  keeps it (`transactionTip`, `src/gui/UndoHistoryPanel.cpp:82-87`).

## The fix

One line, at the cause: the parenthetical is gone, the note still names the button.

```diff
-		"Undo to Here, to undo it and every step after it (control.history_jump); Redo brings them back."), this);
+		"Undo to Here, to undo it and every step after it; Redo brings them back."), this);
```

Callers and siblings checked, and consistent:

* Every path into the panel opens the same dialog, so both are fixed by one change: Edit > Undo History...
  (`src/gui/MainWindow.cpp:440-441`) and the Window menu's entry (`src/gui/WorkspaceMenus.cpp:169`) both
  dispatch `window.undo_history`, whose handler builds one `UndoHistoryPanel` (`src/gui/ControlCommandsShell.cpp:245-262`).
* The other label texts in the panel take their wording from command RESULTS (`depthText` `:60-69`,
  `savedHistoryText` `:134-149`) and carry no id; the id a person may need stays in a row's tooltip
  (`transactionTip` `:82-87`) and in the `controlCommand` property the harness reads - both untouched.
* The button label itself is unchanged (`src/gui/UndoHistoryPanel.cpp:192`), so the note and the control it
  describes still agree.
* No control command, schema, reversibility row, journal record or project format changed: the
  `ControlCommandsSnapshot` canary is unmoved (`test-3-family.log`, it passes).

## The regression test

`tests/src/gui/UndoHistoryPanelTest.cpp:198` `theHelpNoteSpeaksOfTheButtonAndNotItsCommandId()`, over the helper
`labelTexts()` (`:75`). It builds the real panel on a fresh engine, collects every label a person reads, and
requires that

1. no label carries a command-id token (`\b[a-z_]+\.[a-z_]+\b` - a formatted number such as `0.0 KB` cannot
   match), and
2. the note still names "Undo to Here", so the fix cannot be "delete the sentence".

Deterministic: one dialog built on the calling thread, then string comparisons; no timer, no thread, no
injected clock, no skip. CCN 2 (one loop).

## Test matrix (procedure step 3)

| path | what it covers | evidence |
|---|---|---|
| normal | a fresh panel, every label free of id tokens, the button still named | `test-2-green.log` PASS |
| failure | the note as the sweep read it: reverted product code makes the slot FAIL with the old text | `test-1-red.log`, `test-4-red-reversed.log` EXIT=8 |
| exhaustion / reconfiguration | not applicable: the note is static text built once in the constructor - no cap, no bound, no setting feeds it. The panel's caps, merge window and saved-history rows are covered by the existing slots in the same binary and pass | `test-3-family.log` 8/8 |
| audio thread | nothing new runs there: a `QLabel` string in a dialog built on the GUI thread when the menu entry opens it; no allocation, lock, wait or log is added to any process/render path | diff is one string literal |
| platforms | `QLabel::text`, `QString::contains(QRegularExpression)` and `QStringList::filter(QString)` exist in Qt 5 and Qt 6 (no Qt-6-only API); no POSIX-only code, no path literals in the test | builds here on Qt 6 |

## RED / GREEN, copied from the logs

| step | command | log | exit |
|---|---|---|---|
| RED: test added, product code untouched | `cmake --build build --target UndoHistoryPanelTest -j4` | `build-1-red.log` | 0 |
| RED run | `ctest -R UndoHistoryPanelTest --output-on-failure` (from `build/tests`) | `test-1-red.log` | **8** |
| GREEN build | `cmake --build build --target zene UndoHistoryPanelTest -j4` | `build-2-green.log` | 0 |
| GREEN run | `ctest -R UndoHistoryPanelTest --output-on-failure` | `test-2-green.log` | **0** |
| family build | `cmake --build build --target UndoHistoryPersistenceTest UndoHistoryOptionsTest ControlRegistryNestingTest UndoBoundsTest CustomAccessTest ReversibilityContractTest -j4` | `build-3-family.log` | 0 |
| family run | `ctest -R '^(UndoHistoryPanelTest\|UndoHistoryPersistenceTest\|UndoHistoryOptionsTest\|ControlRegistryNestingTest\|UndoBoundsTest\|CustomAccessTest\|ReversibilityContractTest\|ControlCommandsSnapshot)$' --output-on-failure` | `test-3-family.log` | **0** (8/8 passed) |
| 4b patch saved | `git diff -- src/gui/UndoHistoryPanel.cpp > logs/fix.patch` | `fix.patch` (only that file) | 0 |
| 4b reversed | `git apply -R logs/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene UndoHistoryPanelTest -j4` | `build-4-red2.log` | 0 |
| 4b RED again | `ctest -R UndoHistoryPanelTest --output-on-failure` | `test-4-red-reversed.log` | **8** |
| 4b re-applied | `git apply logs/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene UndoHistoryPanelTest -j4` | `build-5-green2.log` | 0 |
| 4b GREEN again | `ctest -R UndoHistoryPanelTest --output-on-failure` | `test-5-green-reapplied.log` | **0** |

The RED text (`test-4-red-reversed.log`):

```
FAIL!  : UndoHistoryPanelTest::theHelpNoteSpeaksOfTheButtonAndNotItsCommandId() '!text.contains(idLike)' returned FALSE. (1 step(s) to undo, 0 to redo - kept within 100 steps and 16 MB ...
   Loc: [../../tests/src/gui/UndoHistoryPanelTest.cpp(206)]
0% tests passed, 1 tests failed out of 1
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1-feature-check.log`,
**EXIT=0**, unpiped):

```
RESULT: PASS
feature-check kads-gui-1202-menu-window-undo-history-t04-aac2e0de8a9b (base 30e677844, 2 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
```

No registration change: `src/gui/UndoHistoryPanel.cpp` is already a fork file (`tests/fork-sources.txt:2512`),
and the test file is already registered (`tests/CMakeLists.txt:1546-1547`). No new file was added.

## GUI harness

The changed entry point is the note inside Edit > Undo History... The menu item dispatches `window.undo_history`
(`src/gui/MainWindow.cpp:440-441`), so the driver launches the real binary over the control socket, asks for
exactly that command (the menu entry's own dispatch) on a fresh project, and captures what it leaves with the
product's own `window.screenshot`:

`QT_QPA_PLATFORM=offscreen python3 logs/driver-undo-history-note.py <worktree>/build/zene logs/undo-history-help-note.png`
- `gui-1-harness.log`, **EXIT=0**:

```
window.undo_history -> rows=0 shown=True
window.screenshot window=active -> 609x420 at .../logs/undo-history-help-note.png
sha256=d99f7c07fa8ced04fd8d14d4f8f4724a1f91de5e3dc936327cb3bdda0d76cb7c bytes=42401
PASS: the Undo History panel was opened the way the menu item opens it and captured
```

`undo-history-help-note.png` is the 609x420 panel (not the 1600x1000 main window) and its foot note reads
"Double-click a command, or select it and press Undo to Here, to undo it and every step after it; Redo brings
them back." - no `(control.history_jump)`.

## Self-check

The five ASK items `submit_check.py` prints, each answered with evidence from this session
(`submit-1.log`: PRE-SUBMIT CHECK 5 PASS, 1 FAIL - the missing Self-check section - 5 ASK).

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED before
   any product change, with only the test added: `test-1-red.log`, **EXIT=8**, `FAIL! :
   UndoHistoryPanelTest::theHelpNoteSpeaksOfTheButtonAndNotItsCommandId() '!text.contains(idLike)' returned
   FALSE.`, and the printed text ends `... press Undo to Here, to undo it and every step after it
   (control.history_jump); Redo brings them back.` RED again through the step-4b reversal of `fix.patch` (which
   touches only `src/gui/UndoHistoryPanel.cpp`): `test-4-red-reversed.log`, **EXIT=8**, the same assertion at
   `UndoHistoryPanelTest.cpp(206)`. GREEN with the fix: `test-2-green.log` **EXIT=0** (`1/1 Test #556 ...
   Passed`) and `test-5-green-reapplied.log` **EXIT=0** after the patch was re-applied. The test binary and the
   app were rebuilt between every run (`build-1-red.log`, `build-4-red2.log`, `build-2-green.log`,
   `build-5-green2.log`, each **EXIT=0**).
2. **The test is deterministic: no wall-clock timing, sleeps or races; the seam is named.** The seam is the
   constructor: an `UndoHistoryPanel` built on the test thread fills its labels synchronously (`refresh()` is the
   last call in the constructor, `src/gui/UndoHistoryPanel.cpp:295`), and the slot then compares strings. No
   timer, no thread, no sleep, no injected clock and no command dispatch is involved, and no assertion depends on
   the panel's 500 ms `journalMark` watcher (`:224-228`), which only calls `refresh()` later and is never waited
   on. No skip, no `QEXPECT_FAIL`.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause is the note's own text,
   not the data behind it (`src/gui/UndoHistoryPanel.cpp:187` before, `:187` after). Both menu paths open that
   one dialog (`src/gui/MainWindow.cpp:440-441` and `src/gui/WorkspaceMenus.cpp:169` both dispatch
   `window.undo_history`, whose handler builds `UndoHistoryPanel`, `src/gui/ControlCommandsShell.cpp:245-262`).
   The panel's other label texts are unchanged and carry no id (`depthText` `:60-69`, `savedHistoryText`
   `:134-149`); the row tooltip keeps the id where the contract wants it (`transactionTip` `:82-87`,
   `include/CommandMetadata.h:36-44`); the row naming is covered by the existing
   `theRowsNameTheActionInsteadOfItsCommandId` in the same file and still passes. The button's own label is
   untouched (`:192`), so the sentence and the control still agree.
4. **No collateral damage: old projects and saved data still load as before; no limit or check was added.** The
   diff is one `tr()` string literal in a dialog built at runtime: no project format, journal record, transaction
   record, command schema, reversibility row or save path changed. No bound or validation was added, so no other
   caller can be rejected by one. The panel's own caps, merge window and saved-history slots pass
   (`test-3-family.log`, 8/8 including `UndoHistoryPersistenceTest`, `UndoHistoryOptionsTest` and
   `ControlCommandsSnapshot`), and nothing new runs on the audio thread - a dialog opened from the menu, on the
   GUI thread.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed, and both are ruled out.** Not already fixed: the string was
   still at `src/gui/UndoHistoryPanel.cpp:187` at base `30e6778447`, and the RED run printed it out of the panel
   this session; the earlier cluster explicitly left it in place
   (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-undo-history-panel-t04-34b5e30a245f.md:28`, `:109`). Not
   the intended contract: the product states that a command is shown by a name a musician reads, with its id
   secondary (`include/CommandMetadata.h:36-44`), and the manual's sentence about this very panel carries no id
   (`data/manual/index.html:1102`).

## Other findings

* The sweep's text says the defect was seen on "3 controls of this screen"; only this one control is in the
  finding, and only it was changed.
* `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-undo-history-panel-t04-34b5e30a245f.md:28` and `:109`
  record this note as out of scope for that cluster - left as history, not rewritten.

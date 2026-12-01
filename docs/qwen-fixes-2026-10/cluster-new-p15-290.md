FIXED

# cluster new-p15-290 - A failed suggestion refresh leaves stale rows visible

Finding: `src/gui/ChordProgressionPanel.cpp` (Luna's historical line 209; the failure path is
`:234` on this tree). On a `chord.progression_list` failure the panel cleared `m_suggestions`
and returned, leaving the table's old rows and the preview on screen with nothing behind them.

## Verdict: REAL

- The only line that size the table is the success path: `src/gui/ChordProgressionPanel.cpp:247`
  `m_table->setRowCount(static_cast<int>(m_suggestions.size()));`. Nothing ever shrinks it.
- The failure path before this fix, `src/gui/ChordProgressionPanel.cpp:234`:
  `if (!listed.ok) { m_suggestions = QJsonArray(); say(listed.errorMessage); return; }` - it
  empties the array and returns, so rows from the previous refresh stay in the table and the
  preview keeps the last progression's chords.
- The intended contract is that the rows ARE the data, not a copy of it: `rowCount()`,
  `progressionAt()`, `chordsAt()`, `fitsAt()`, `chordsFor()`, `selectProgression()` and
  `writeSelected()` all read `m_suggestions` and bound themselves by
  `row >= m_suggestions.size()` (`src/gui/ChordProgressionPanel.cpp:296-345`). The header states
  the row contract at `include/ChordProgressionPanel.h:78-80` ("One row per named progression")
  and `include/ChordProgressionPanel.h:100-102` (`showSuggestions` "rebuild the table").
  A row with no array entry is therefore an entry that neither selects nor writes soundly, and
  the GUI still offered it to click.
- Reproduced on the unfixed tree, before any test was added for it: with the panel populated
  (8 rows, `I-V-vi-IV` selected) a refresh whose request the command refuses left
  `rowCount() == 8` while the array was empty - `panel.rowCount()` 8, expected 0
  (`logs/test-3-red.log`, `logs/test-11-red-final.log`, loc
  `tests/src/gui/ChordProgressionPanelTest.cpp(142)`).

## The fix (at the cause)

`src/gui/ChordProgressionPanel.cpp:234-245` - the failure path now takes the rows and the
preview down with the array, then shows the refusal:

```cpp
if (!listed.ok)
{
    // The rows are a view of `m_suggestions` - progressionAt/chordsAt/fitsAt
    // read the array, never the table's items - so dropping only the array
    // left rows a person could still click with no data behind them. The
    // refusal replaces the rows and the preview that described them.
    m_suggestions = QJsonArray();
    m_table->setRowCount(0);
    m_preview->clear();
    say(listed.errorMessage);
    return;
}
```

Nine lines, one function; no header change (the declaration at
`include/ChordProgressionPanel.h:101-102` is unchanged), no new command (the
`ControlCommandsSnapshot` canary is untouched), no new signal, no undo step, nothing on the
audio thread.

Callers and siblings checked, all through the same path and all consistent:

- `showSuggestions()` is reached from `refresh()` -> `setScale()` (`:198`, `:218`), the panel's
  three widgets (`:156-158`: scale and key `activated`, octave `valueChanged`), and the
  constructor's `refresh()`. Every one of them now clears on a refusal, because they share the
  one failure path.
- The other exit, `:229` `if (m_filling || m_scale->currentIndex() < 0) { return; }`: here the
  array is NOT dropped, so the rows still have their entries and a Write still uses real data.
  It is not this defect and is left as it is (a catalogue failure that empties the combo is a
  different state: rows and data stay equal).
- `writeSelected()` after a cleared table: `currentRow()` is -1, so it refuses with
  "Select a progression first." (`:352-357`) - the same refusal the manual
  `aWriteWithNoProgressionSelectedSaysWhyInTheStatusLine` case already covers. No write can
  reach `chord.progression_generate` from a cleared refresh.
- The `window.progression` handler (`src/gui/ControlCommandsShell.cpp:343-364`) only reports
  `panel->rowCount()` for a panel it just constructed, so it reports the seeded rows unchanged.

## Test matrix

| path | coverage |
| --- | --- |
| normal path (rows filled, selection, preview, respell on a key change) | existing `thePanelShowsSuggestionsForTheSelectedScale`; new test's first half |
| failure path (the command refuses a refresh) | new `aFailedSuggestionRefreshClearsTheRowsAndThePreview` - `logs/test-11-red-final.log` fails, `logs/test-12-green-final.log` passes |
| exhaustion | not applicable: the panel holds no bounded resource; the catalogue's own limits (`max_steps`, `max_degree_count`, `max_chords`) live in the engine, are untouched, and are covered by `ControlChord*Test` |
| reconfiguration (a later refresh succeeds after a failed one) | new test's second half: the panel refills to >= 8 rows, selects `I-V-vi-IV` again and the status line is empty again |
| audio-thread constraints | nothing added runs on the audio thread: the change is in a Qt widget slot fired by a combo/spin signal on the GUI thread, only calling `QTableWidget::setRowCount(0)` and `QLabel::clear()`; no lock, allocation on an audio path, wait, I/O or signal emission is added |
| supported-platform build | Qt Widgets only (`QTableWidget::setRowCount`, `QLabel::clear`), present in Qt 5.15 and Qt 6; no platform-specific code, no POSIX path, no `windows.h` |

## Regression test

`tests/src/gui/ChordProgressionPanelTest.cpp`, new slot
`aFailedSuggestionRefreshClearsTheRowsAndThePreview` plus two file-local helpers
`labelSaying()` (finds the preview by the text it spells - the panel has no name for it) and
`captureProof()` (writes a review PNG only when `ZENE_PROGRESSION_PROOF_DIR` is set).

It populates the panel through the public `setScale("Major", 0)`, selects `I-V-vi-IV` and
records the preview label; then adds a scale name the engine does not know to the real
`progressionScale` combo and calls `setScale()` again. `scale` is an enum property of
`chord.progression_list` (`src/core/ControlCommandsChord.cpp:335+`, `enumProperty(
ChordVocabulary::scaleNames())`), so the registry refuses the request before the handler
(`src/core/ControlRegistry.cpp:251-256`) and the panel takes its own failure path. The test then
requires an empty table, an empty preview, `selectProgression()` false for the old name, a
non-empty status line - and then a successful refresh that refills everything.

Determinism: no timers, sleeps, threads or retries. The failure is injected through the widget
that supplies the value (the combo the panel reads in `showSuggestions`), the command refuses it
synchronously on the calling thread, and every assertion reads state after that call returns.

## Evidence (exact commands and EXIT codes)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-290.r1/logs`

| step | command (in the worktree, except ctest runs in `build/tests`) | log | EXIT |
| --- | --- | --- | --- |
| RED build (test only, unfixed product) | `cmake --build build --target ChordProgressionPanelTest -j4` | `build-5-red.log` | 0 |
| RED run | `ctest -R '^ChordProgressionPanelTest$' --output-on-failure` | `test-3-red.log` | **8** |
| GREEN build | `cmake --build build --target zene ChordProgressionPanelTest -j4` | `build-6-green.log` | 0 |
| GREEN, family (MainWindowTest not built yet - "Not Run") | `ctest -R '^(ChordProgressionPanelTest\|MainWindowTest)$' --output-on-failure` | `test-4-green-family.log` | 8 |
| build the missing family member | `cmake --build build --target MainWindowTest -j4` | `build-7-mainwindow.log` | 0 |
| GREEN, family | `ctest -R '^(ChordProgressionPanelTest\|MainWindowTest)$' --output-on-failure` | `test-5-green-family.log` | 0 |
| 4b: patch out the product change | `git diff -- src/gui/ChordProgressionPanel.cpp > <logs>/fix.patch` | `fix.patch` (24 lines) | 0 |
| 4b: reverse it | `git apply -R <logs>/fix.patch` | - | 0 |
| 4b: rebuild the reverted tree | `cmake --build build --target zene ChordProgressionPanelTest -j4` | `build-12-red-final.log` | 0 |
| 4b: RED (final test version) | `ctest -R '^ChordProgressionPanelTest$' --output-on-failure` | `test-11-red-final.log` | **8** |
| 4b: restore | `git apply <logs>/fix.patch` | - | 0 |
| 4b: rebuild | `cmake --build build --target zene ChordProgressionPanelTest -j4` | `build-13-green-final.log` | 0 |
| 4b: GREEN (final test version, family) | `ctest -R '^(ChordProgressionPanelTest\|MainWindowTest)$' --output-on-failure` | `test-12-green-final.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 |

RED output (`test-11-red-final.log`):

```
FAIL!  : ChordProgressionPanelTest::aFailedSuggestionRefreshClearsTheRowsAndThePreview() Compared values are not the same
   Actual   (panel.rowCount()): 8
   Expected (0)               : 0
   Loc: [../../tests/src/gui/ChordProgressionPanelTest.cpp(142)]
```

GREEN: `test-12-green-final.log` - `100% tests passed out of 2` (ChordProgressionPanelTest 9
passed, 0 failed; MainWindowTest passed).

An earlier 4b cycle on the same product diff (`build-8-red-reverted.log` EXIT=0,
`test-6-red-proof.log` EXIT=8, `build-9-green-restored.log` EXIT=0, `test-7-green-proof.log`
EXIT=0) was repeated above because the test file then gained the env-guarded `captureProof()`
call; the final cycle is the one that matches the committed test.

Gates (`gates-1.log`, unpiped exit 0):

```
feature-check kads-new-p15-290 (base 005dcb217, 2 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length
RESULT: PASS
```

## Interface evidence

The changed entry point is a dialog, so it was driven twice.

1. The real binary through the control socket (the Edit menu's own command,
   `src/gui/MainWindow.cpp:414` -> `window.progression`), captured with
   `window.screenshot {"window": "active"}`:

       QT_QPA_PLATFORM=offscreen python3 <logs>/gui-drive-progression.py \
           build/zene <logs>/shots        > gui-harness-1.log 2>&1        EXIT=0

   Checks that held: "Edit > Progression opens the panel and lists the catalogue rows",
   "window.screenshot renders the panel it left open". Image:
   `shots/gui-progression-panel.png`, sha256
   `dee8e4bf27bd00911e52a327ccab60203d4132b766888fd2f20d31ad0526ef7c` - the panel with the Minor
   rows spelt out and the preview line.

2. The failure state itself cannot be produced over the socket (every scale in the combo is a
   real scale, so the command never refuses the panel's request), so the regression test renders
   it: `panel.grab()` after the failed refresh, written only when the caller sets the env var.

       cd build/tests && ZENE_PROGRESSION_PROOF_DIR=<logs>/shots ./ChordProgressionPanelTest \
           > <logs>/test-10-proof-shot.log 2>&1                                EXIT=0

   Image: `shots/progression-failed-refresh.png`, sha256
   `c2318e43e59aa4538cbe3ddc028f407a1fad10001e7cba8c250c1a010d40a484` - empty table, empty
   preview, status "scale: value not in the allowed set".

## Registration

No registration change: `src/gui/ChordProgressionPanel.cpp` and
`tests/src/gui/ChordProgressionPanelTest.cpp` are already in `tests/fork-sources.txt`
(lines 3452-3454) and the test target in `tests/CMakeLists.txt:1651-1653` with
`set_tests_properties(... ENVIRONMENT "QT_QPA_PLATFORM=offscreen")`. Only existing files were
modified.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes. `git diff -- src/gui/ChordProgressionPanel.cpp > fix.patch` EXIT=0, `git apply -R fix.patch`
EXIT=0, `cmake --build build --target zene ChordProgressionPanelTest -j4` EXIT=0,
`ctest -R '^ChordProgressionPanelTest$'` **EXIT=8** with `Actual (panel.rowCount()): 8 /
Expected (0): 0` (`test-11-red-final.log`); `git apply fix.patch` EXIT=0, same build EXIT=0,
`ctest -R '^(ChordProgressionPanelTest|MainWindowTest)$'` **EXIT=0** (`test-12-green-final.log`).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).** The seam is the real `progressionScale` combo: the test adds one item
("Not a scale of this engine") and calls the public `setScale()`, which reads
`m_scale->currentText()` and sends it to `chord.progression_list`. That command's `scale` is an
enum property, so validation refuses it synchronously on the calling thread
(`src/core/ControlRegistry.cpp:251-256`) and the panel takes its failure path before `setScale`
returns. No timer, sleep, `QTest::qWait`, thread or retry; every assertion reads state
immediately after the call. The proof PNG is written only when the caller sets an env var.

**? The fix is at the cause and complete: every caller and sibling of what you changed was
checked and stays consistent.** Callers of `showSuggestions()` are the three panel widgets
(`:156-158`) and `refresh()` -> `setScale()` (`:198`, `:218`); all share the one failure path and
all now clear. Siblings: the empty-combo early return (`:229`) leaves array and rows equal, so it
is not affected; `writeSelected()` sees `currentRow() == -1` after a cleared table and refuses;
`window.progression` reports the freshly built panel's rows. The header declaration is unchanged
and no signature moved, so nothing else needed rebuilding beyond `zene` and the two test targets
(`build-13-green-final.log`).

**? No collateral damage: old projects and saved data still load as before, and any limit or
check you added does not hit other callers that legitimately exceed it.** Nothing is saved or
loaded by this change: the panel is a view over two read/write commands, the diff touches no
serialisation, no schema, no command and no limit. The only new behaviour is on a command
failure, which previously showed stale rows. The normal path still fills the same rows (the
existing `thePanelShowsSuggestionsForTheSelectedScale`,
`clickingTheWriteButtonWritesAndOneUndoRestores` and `writingThroughThePanelIsOneUndoStep`
still pass, `test-12-green-final.log`), and `MainWindowTest` (which opens the panel through
`window.progression` and writes from it) passes in the same run.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract.** Not applicable - the verdict is FIXED, and the unfixed behaviour is cited above with
the RED run that shows it (`src/gui/ChordProgressionPanel.cpp:234`, `test-11-red-final.log`).

## Other findings

- `src/gui/ChordProgressionPanel.cpp:229`: when `refresh()` cannot read the catalogue at all
  (`chord.progression_list` refused with no `scale`), `fillScales({})` empties the combo and
  `showSuggestions()` returns at `currentIndex() < 0`. The old rows then stay, but their array
  entries stay with them, so they still select and write soundly - a different state from this
  bug, and out of this cluster's scope. Not changed.
- The preview label has no `objectName`, unlike its siblings (`progressionStatus`,
  `progressionTable`, `progressionWrite`); the new test finds it by the text it spells. Adding a
  name is a product change with no behaviour, so it was left alone here.

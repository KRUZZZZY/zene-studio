FIXED

# cluster new-p23-192 - NoteGrid reported a fold after it had fallen back to every key

`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-192` (branch
`bugs/qwen-new-p23-192`). `<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-192.r2/logs`.
Every command below wrote its own `EXIT=` line into the log named beside it; none was piped.

Round 1 (logs kept in `.../new-p23-192.r1/logs`) fixed this bug and was sent back for one manifest defect
only: the `sha256` of `shots/note-editor-fold-used-empty-clip.png` in `proof.json` had a dropped character
(`...d9d83da8c9...` for the file's `...d9d83da83c9...`). Round 2 re-runs the whole evidence chain into the
r2 folder, regenerates every screenshot, and builds `proof.json` from `sha256sum` output instead of copying
hash characters by hand. The reverted patch `cmp`-compares byte-identical to round 1's (`fix.patch`), so the
product code under test is unchanged.

## Verdict: REAL, fixed here

`NoteGrid::rebuildRows()` is the only place that fills the visible rows. When the fold it was asked for had
nothing to fold to it rebuilt with `m_fold = None` (every key), and then put the asked-for fold back:

```cpp
// before this fix, src/gui/noteeditor/NoteGrid.cpp:206-212
if (m_rows.empty() && m_fold != NoteFold::None)
{
    const NoteFold keep = m_fold;
    m_fold = NoteFold::None;
    rebuildRows();
    m_fold = keep;      // <- the grid reports a fold it is not showing
    return;
}
```

`fold()` (include/NoteGrid.h:112) returns that member, so it answered `Scale`/`Used`/`Drums` while
`rows()` held all 128 keys. Two places report it:

- `NoteEditor::describe()` publishes `g.fold()` as `fold` (src/gui/noteeditor/NoteEditor.cpp:492), which is
  what `window.get_state` and `window.note_editor_set` answer: `fold` said `used` with `rows` 128.
- `NoteEditor::setFold` checked the header's fold actions from the **requested** fold
  (src/gui/noteeditor/NoteEditor.cpp:312-313 before the change), so the "Fold to used keys" button stayed
  checked while every key was on screen - the "UI reports a folded view" half of the finding.

The intended contract is the one docs/NOTE-EDITOR.md §4 states: "A fold with nothing to show, such as no
scale set or an empty clip, shows every key instead." The fallback is right; reporting the fold anyway is
not. The finding's first repair shape ("leave `m_fold` as None when the fallback is taken") is the one
taken: `fold()` becomes the fold the rows show, and the grid keeps no hidden request, so the header, the
socket and the rows cannot disagree again. This is a deliberate, documented consequence: a fold chosen on
an empty clip is not remembered, it must be asked for again once there is something to show (docs/NOTE-EDITOR.md
§4, and the reconfiguration cases in `NoteGridTest::aFoldWithSomethingToShowStillTakes`).

## The fix (4 product files, 1 doc)

| file:line | change |
|---|---|
| src/gui/noteeditor/NoteGrid.cpp:204-213 | drop the `keep`/restore; the fallback leaves `m_fold` at `None`, which is what `fold()` reports. Asked again once rows exist, the fold takes. |
| include/NoteGrid.h:110-112 | `fold()`'s contract documented: the fold the rows show, `None` when the fallback was taken. |
| src/gui/noteeditor/NoteEditor.cpp:308-319 | the header's three fold actions are checked from `m_state.grid.fold()` (the shown fold), not from the requested one. |
| src/gui/noteeditor/NoteEditorToolbar.cpp:292-302 | the button's own `toggled` handler now runs `NoteEditor::setFold` instead of duplicating `grid.setFold` + `emit stateChanged`, so a click and the socket command take one path and the header clears itself on either. |
| docs/NOTE-EDITOR.md §4 | says what a fold with nothing to show reports: `note_editor.fold` is `none` and the header's button is unchecked. |

No command, result schema, undo step or save/load path is touched; the fold is view state and is not
journalled.

## Test matrix (and what proves each line)

| path | regression | expectation |
|---|---|---|
| normal: a fold with rows takes | `NoteGridTest::aFoldWithSomethingToShowStillTakes`, `::foldingToTheScaleHidesTheOtherKeys`, `::foldingToUsedKeysShowsOnlyThose`; `NoteEditorTest::foldingChangesTheRowsNotTheNotes`, `::theDrumViewShowsTheNamedKeysByName` | 75 scale rows / 3 used rows / 47 drum rows, and `fold()` names it |
| failure: nothing to fold to, all three modes | `NoteGridTest::aFoldWithNothingToFoldToReportsNoFold` (scale with no mask, used and drums on an empty clip) | 128 rows **and** `fold() == None`; every key keeps its row |
| the reported UI symptom, through the widget | `NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`: an empty clip, then a real `QTest::mouseClick` on the header's **Fold to used keys** button | 128 rows, `fold() == None`, the button unchecked, `describe()["fold"] == "none"` |
| exhaustion: the fold loses its data | same two tests: `setScaleMask({})` under a scale fold, `setUsedKeys({})` under a used fold | 128 rows and `None` |
| reconfiguration: data arrives after the fallback | `aFoldWithSomethingToShowStillTakes` | still `None`/128 (the request was not kept), then `setFold` again -> 75 rows/`Scale` and 3 rows/`Used` |
| audio thread | no render, process, play-handle or mixer code in the diff; no allocation, lock, wait, timer or log added (the change replaces five statements with four; `rebuildRows` runs from GUI setters only) | nothing new on the audio thread |
| undo and commands | no registered command added, removed or renamed; the fold is view state and never wrote a journal entry (`ControlNoteEditor`'s undo checks pass unchanged) | one honest step, unchanged |
| supported platforms | C++20 and Qt 5/Qt 6: the diff uses only `NoteFold`, `QList<QAction*>` and `QAction::setChecked`, all already in these files; no Qt-6-only API. Built here (Linux, Qt 6, offscreen); hosted CI's Qt 5/MSVC build compiles the same constructs | builds everywhere the old code did |

Prerequisite check: `tests/CMakeLists.txt:1392-1393` registers both test files, `build/` is configured and
`zene` built. `NoteGridTest` had never been built in this tree in round 1; it is built here by step 3.

## Commands and exit codes

| # | command | exit | log |
|---|---|---|---|
| 1 | `git diff HEAD~1 HEAD -- src/gui/noteeditor/NoteGrid.cpp include/NoteGrid.h src/gui/noteeditor/NoteEditor.cpp src/gui/noteeditor/NoteEditorToolbar.cpp > <logs>/fix.patch` (the fix is committed in round 1, so the product diff is HEAD~1..HEAD; `cmp` with round 1's patch: identical) | 0 | `fix.patch` (72 lines, the four product files) |
| 2 | `git apply -R <logs>/fix.patch` | 0 | - |
| 3 | `cmake --build build --target zene NoteGridTest NoteEditorTest -- -j4` (reverted) | 0 | `build-1-reverted.log` |
| 4 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**RED**) | **8** | `test-1-red.log` |
| 5 | `git apply <logs>/fix.patch` | 0 | - |
| 6 | `cmake --build build --target zene NoteGridTest NoteEditorTest -- -j4` (restored) | 0 | `build-2-restored.log` |
| 7 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**GREEN**, 2/2) | 0 | `test-2-green.log` |
| 8 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest\|NoteMelodyTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|NoteBackgroundAudioTest\|NoteTransformActionsTest\|StepGridPanelTest)$' --output-on-failure` (family, 8/8) | 0 | `test-3-family.log` |
| 9 | `cd <wt>/tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=<wt>/tests python3 <logs>/gui-drive.py <wt>/build/zene <logs>/shots` (6/6 checks) | 0 | `gui-1.log` |
| 10 | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_FOLD_SHOT=<logs>/shots/note-editor-fold-menu.png ./NoteEditorTest foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone` | 0 | `test-4-fold-menu-shot.log` |
| 11 | `cd build/tests && ctest -R '^ControlNoteEditor$' --output-on-failure` | **8** | `test-5-control-note-editor.log` - one check fails, `a real instrument is available for the conversion (devices=[])`; every fold check passes (see Other findings) |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (`RESULT: PASS`, 8 PASS) | `gates-1.log`, `GATE_EXIT=0` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> new-p23-192` | 0 (`RESULT: PASS - submit`) | `submit-1.log`, `SUBMIT_EXIT=0` |

Steps 2-7 are the mechanical control the brief asks for: the same test binaries, the same ctest command, the
only variable the four product files. Step 4 names the failures it produces:
`NoteGridTest::foldingToUsedKeysShowsOnlyThose`, `::aFoldWithNothingToFoldToReportsNoFold`,
`::aFoldWithSomethingToShowStillTakes` and
`NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`, all "Compared values are not
the same" (actual `2` = `Used`, expected `0` = `None`). Steps 3 and 6 are EXIT=0, so the red is a test
failure and not a build failure. Round 1 ran the same cycle with the same four failures and the same green
(`...r1/logs/test-11-red-final.log`, `test-12-green-final.log`), before and after its final edits.

## GUI evidence

The fold buttons are icon-only in the note editor's header (`NoteEditorToolbar.cpp:177` `setLabels(false)`),
and at the shell's detail-panel width they sit in the header's **More** menu. So the picture of the changed
control is that menu, painted by the test that clicked the button, and the socket's own `window.screenshot`
shows the app state the drive leaves. All three were regenerated in this round and opened here:

- `shots/note-editor-fold-menu.png` sha256 `cdeee41963a9e253a8b916807b5d33627f2b0b6d10bd0a6a7511bb016256f4f3`
  - step 10 (EXIT=0), from `NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`
  after its real click on **Fold to used keys** on an empty clip: the header's More menu lists *Slice,
  Select, Play, Step input, Record, Quantise, **Fold to scale**, **Fold to used keys**, **Drum view**, Ghost
  notes, Zoom to selection, List* - **no fold checked**, while **Ghost notes** shows what a checked entry
  looks like in the same picture. This is the state the fix changes: before it, `setFold` checked the
  action of the requested fold, so *Fold to used keys* carried the check.
- `shots/note-editor-fold-used-empty-clip.png` sha256 `7a460254e544a8c1081045df9fc1cf9027f8a8c9d80e8ace58375dba3bfdfa5b`
  - step 9 (EXIT=0, 6/6): the real `zene` over the control socket, an empty clip ("Untitled clip", Notes 0)
  in the note editor, `window.note_editor_set {fold: "used"}`. Every key is shown, and the run printed
  `fold: none, rows: 128` for both the command's reply and `window.get_state`.
- `shots/note-editor-fold-used-two-keys.png` sha256 `877e3238542065c8a104e3102e045b4de7a533c7b6cd287671ba93f3d0e541ed`
  - step 9: the reference - the same fold once the clip plays C5 and E5. Two rows, `fold: used`, `rows: 2`,
  the fold icon in the header accented. The pair shows the header reporting the fold the rows show.

## Self-check

The five ASK items of `submit_check.py`, each answered from the steps above:

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Steps
  2-7: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (`build-1-reverted.log`), ctest **EXIT=8**
  (`test-1-red.log`, the four cases named above), `git apply fix.patch` EXIT=0, rebuild EXIT=0
  (`build-2-restored.log`), ctest **EXIT=0** 2/2 (`test-2-green.log`). Round 1's identical cycle is in
  `...r1/logs/test-11-red-final.log` (EXIT=8) and `test-12-green-final.log` (EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** No clock, sleep, timer, thread or wait: `NoteGridTest` drives a plain `NoteGrid` value with
  literal tick/key constants; `NoteEditorTest` builds an empty `MidiClip`, clicks the real `ShellButton`
  with `QTest::mouseClick` (the action's `toggled` runs synchronously inside the call), and reads the grid,
  the action's check and `describe()`. The only event-loop use is `QCoreApplication::processEvents()` for the
  header's reflow after `resize()`, the pattern this file already uses; the seam is the button itself, not a
  timer. The screenshot step is behind `ZENE_FOLD_SHOT` and is not an assertion.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** The cause is `rebuildRows` restoring the asked-for fold after the fallback; every reader of
  it is covered: `fold()` (contract in the header), `describe()` (now honest without a change),
  `NoteEditor::setFold`'s action sync (now keyed to the shown fold) and the toolbar's own click handler (now
  the same `setFold`). No other caller of `fold()`/`setFold` exists in `src/`, `include/` or `tests/`
  (checked with the fff tools); the three fold modes' fallbacks are all tested, and the "something to show"
  side is tested beside them.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** No project, config, save or load path is touched:
  the diff is row geometry plus header check state, and `NoteFold` appears only in `include/NoteGrid.h`,
  `src/gui/noteeditor/` and the two tests - it is never serialized, so no saved file changes meaning.
  Nothing added is a limit or a check, so no other caller can be rejected. Behaviour outside the bug is
  unchanged: a fold with rows takes exactly as before and the centre-key behaviour of `setFold` is untouched.
  The one intended behaviour change is that a fold chosen with nothing to fold to is not remembered - which
  is the repair shape the finding names - and it is tested and documented in `docs/NOTE-EDITOR.md` §4.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable: the verdict is FIXED, and the RED runs above are the reproduction on this
  branch (before the fix, `src/gui/noteeditor/NoteGrid.cpp:206-212` restored `m_fold` after the fallback).

Beyond the five: **Realtime, undo and commands.** No render, process, play-handle or mixer code in the diff;
the changed functions run on the GUI thread from setters. No allocation, lock, wait, sleep or log is added
(the fallback loses two statements). No undo step and no registered command changes: `ControlNoteEditor`'s
fold and undo checks pass in step 11, and the command snapshot is untouched because no `ControlCommands*`
file changed.

**Registration.** All four product files are fork-new and already in `tests/fork-sources.txt`
(`include/NoteGrid.h` line 1334, `src/gui/noteeditor/NoteEditor.cpp` 2553, `NoteEditorToolbar.cpp` 2556,
`NoteGrid.cpp` 2557); both test files were already registered in `tests/CMakeLists.txt:1392-1393` and
`tests/all-sources.txt`. No file was added, so no manifest line was needed. `docs/NOTE-EDITOR.md` is fork
documentation.

**Manifest.** `proof.json` is written from this run's `sha256sum` output over `<logs>/shots/*.png` (not
transcribed); round 1's send-back was a single dropped character in one of those hashes.

## Round 3 (diagnostic checkpoint)

```json
{"verdict": "FIXED", "blocking": [], "in_tree_repair": "27c229e5f9"}
```

Round 2 was sent back for one item: after a clip with a valid used-key fold was replaced by an empty clip,
the rows unfolded but the "Fold to used keys" button stayed checked. QA repaired that in-tree as
`27c229e5f9 qa-fix(new-p23-192): synchronize fold controls on refresh` (parent `a868362eb8`, my round-1
product commit `c39a980456`). This round is the diagnostic checkpoint: nothing was re-fixed in
`NoteGrid::rebuildRows`, in the fold actions or in the fallback. The checkpoint's optional
`syncFoldActions()` cleanup was **not** taken, because its stated condition - "if the harness requires a
commit" - is not met: the report commit carries this round, and the checkpoint said not to touch the fix
again.

`<r3>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-192.r3/logs`. Every command below wrote its own
`EXIT=` line into the log named beside it; none was piped. `<wt>` is the worktree named at the top.

### HEAD (`27c229e5f9`): the ledger's exact command, re-run

| command | EXIT | evidence in `<r3>` |
|---|---|---|
| `cd <wt> && cmake --build build --target NoteEditorTest -- -j4` | **0** | `build-1-head.log`, `[100%] Built target NoteEditorTest` |
| `cd <wt>/build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest switchingToAnEmptyClipClearsTheActiveFoldButton` (the ledger's command) | **0** | `test-1-ledger-command.log`: `Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1266ms`. Re-run with the command echoed into the log: `test-8-ledger-command-rerun.log`, **EXIT=0** |
| `cd <wt>/build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` | **0** | `test-2-head.log`, 2 of 2 passed |
| `cd <wt>/build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest\|NoteMelodyTest\|StepGridPanelTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|NoteBackgroundAudioTest\|NoteTransformActionsTest)$' --output-on-failure` | **0** | `test-3-family.log`, `100% tests passed out of 8` (the log lists exactly those eight) |

The ledger's failing assertion is `QVERIFY(!fold->isChecked())` at
tests/src/gui/NoteEditorTest.cpp:459; on the submitted code it passes, so the quoted failure is pre-repair.
The repair itself is visible in the code the reviewer will diff:
`NoteEditor::refresh()` snapshots the fold before the row-list update and re-syncs the header when it changed
(src/gui/noteeditor/NoteEditor.cpp:259, :277), and the toolbar's `readScale()` does the same after a scale
change (src/gui/noteeditor/NoteEditorToolbar.cpp:445, :447).

### Isolated negative control: only the two QA hunks reverted, the round-2 fix kept

Round 2 had no proof that the toolbar sync, rather than the round-1 fold report, is what makes the ledger
test pass. This reverts only `27c229e5f9`'s two product hunks and leaves `c39a980456` in place:

| command | EXIT | result |
|---|---|---|
| `cd <wt> && git diff 27c229e5f9~1 27c229e5f9 -- src/gui/noteeditor/NoteEditor.cpp src/gui/noteeditor/NoteEditorToolbar.cpp > <r3>/qa-fix.patch` | **0** | `qa-fix.patch`, 39 lines, two files |
| `cd <wt> && git apply -R <r3>/qa-fix.patch` | **0** | QA hunks gone, round-1 fix intact |
| `cd <wt> && cmake --build build --target NoteEditorTest -- -j4` | **0** | `build-2-qa-reverted.log`, 2 files rebuilt |
| the ledger command | **1** | `test-4-ledger-negative-control.log`: `FAIL! : NoteEditorTest::switchingToAnEmptyClipClearsTheActiveFoldButton() '!fold->isChecked()' returned FALSE. ()` / `Loc: [../../tests/src/gui/NoteEditorTest.cpp(459)]` - the ledger's own failure, reproduced |
| `ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` | **8** | `test-5-negative-control.log`: NoteEditorTest `56 passed, 4 failed` |
| `cd <wt> && git apply <r3>/qa-fix.patch` | **0** | repair restored |
| `cd <wt> && cmake --build build --target NoteEditorTest -- -j4` | **0** | `build-3-qa-restored.log` |
| the ledger command again | **0** | `test-6-ledger-green-restored.log`: `Totals: 3 passed, 0 failed, 0 skipped` |
| `ctest -R '^(NoteGridTest\|NoteEditorTest)$'` again | **0** | `test-7-green-restored.log`, 2 of 2 |

The four failures in the reverted tree are the three fold-sync slots the repair adds -
`switchingToAnEmptyClipClearsTheActiveFoldButton` (`:459`), `drumFoldSurvivesWhenNamedKeysArriveAsTheClipChanges`
(`:473`, `Actual (m_editor->state().grid.fold()): 0`, `Expected (NoteFold::Drums): 3`) and
`clearingTheScaleClearsTheActiveFoldButton` (`:494`) - plus `anOffscreenCDoesNotHideTheKeyReference` (`:677`),
which passes in the restored tree (`test-7-green-restored.log`) and so is an ordering cascade of the aborted
drum case, not a fold assertion. `git status --porcelain` was empty after the restore.

### GUI harness: the switch that was sent back, driven, with pictures

`<r3>/gui-drive.py` is this round's driver. It opens a clip that plays C5 and E5, folds to used keys (two
rows), then opens an empty clip on the same track - the switch the reviewer reported - and reads
`window.get_state` after each step, taking `window.screenshot` of both:

`cd <wt>/tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=<wt>/tests python3 <r3>/gui-drive.py <wt>/build/zene <r3>/shots > <r3>/gui-1.log 2>&1; echo EXIT=$?` -> **EXIT=0**, 5 of 5 checks:

```
  the two-key clip is on the new track                       ok
  the clip with two keys folds to them                       ok
  the Edit view renders folded-clip-before-the-switch.png at 1600x1000 ok
  switching to the empty clip unfolds: every key, fold none  ok
  the Edit view renders empty-clip-after-the-switch.png at 1600x1000 ok
```

- `shots/folded-clip-before-the-switch.png`: the two-note clip, keyboard showing only E5 and C5, header
  "Fold to used keys" entry bright (checked), `fold used`, rows 2.
- `shots/empty-clip-after-the-switch.png`: the empty clip (`Notes 0` in the inspector), every key on screen,
  `fold none`, rows 128, and the "Fold to used keys" entry dim (unchecked). `shots/crop-toolbar-*.png` are
  3x crops of these two pictures' toolbars, so the check state is readable at the file's resolution.
- `shots/note-editor-fold-menu.png`: the header's own fold menu, opened after the real button was clicked in
  `NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`
  (`cd <wt>/build/tests && QT_QPA_PLATFORM=offscreen ZENE_FOLD_SHOT=<r3>/shots/note-editor-fold-menu.png ./NoteEditorTest foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`,
  `test-9-fold-menu-shot.log`, **EXIT=0**): none of Fold to scale, Fold to used keys or Drum view is
  checked, while Ghost notes is checked in the same menu.

### Self-check: the five ASK items, answered with this round's evidence

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** The
  isolated control above: the ledger command **EXIT=1** with only the toolbar sync reverted
  (`test-4-ledger-negative-control.log`, failing at `NoteEditorTest.cpp:459`) and **EXIT=0** with it restored
  (`test-6-ledger-green-restored.log`). For the round-1 product change, round 2's `fix.patch` reversal gave
  `ctest` **EXIT=8** (`.../new-p23-192.r2/logs/test-1-red.log`) and **EXIT=0** after restoring
  (`.../test-2-green.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** `NoteEditorTest.cpp:445-459` sets up
  a clip and an empty clip, clicks the real `Fold to used keys` button, switches the clip and reads the
  button's `isChecked()`; the only event-loop call is `QCoreApplication::processEvents()` for the header's
  reflow. No timer, no sleep, no clock, no thread. The driver in `gui-drive.py` is a screenshot run, not an
  assertion of the fix.
- **The fix is at the cause and complete.** The cause is the header reading the requested fold instead of the
  shown one; the repair re-syncs from `m_state.grid.fold()` (the shown fold) in both places that refresh the
  header - `NoteEditor::refresh()` (NoteEditor.cpp:259, :277) and `NoteEditorToolbar::readScale()`
  (NoteEditorToolbar.cpp:445, :447) - so a clip switch and a scale change both land in the same `setFold()`.
  The drum case is kept for a fold that still has rows (`drumFoldSurvives...`, `:473`).
- **No collateral damage.** No save, load, project or config path is in the diff; the changed lines only
  mirror `m_state.grid.fold()` into the header's check state, and the drum test proves a valid drum fold
  survives the same refresh. Nothing added is a limit or a check, so no caller can be rejected.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED and the negative control above
  reproduces the reported failure on this branch.

Gates for this round: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` ->
`gates-1.log`, `RESULT: PASS`, `GATE_EXIT=0` (8 PASS, including `complexity` and `file-length` as "no new item
in your files"). The manifest `proof.json` for this round is written from `sha256sum` output over the files
above, so no hash is transcribed by hand.

## Other findings

- `ControlNoteEditor` fails on this box on exactly one check, `a real instrument is available for the
  conversion (devices=[])` - no instrument device loads here, so the CC-to-automation conversion has nothing
  to convert (`test-5-control-note-editor.log`). It is unrelated to this change; the same box-local failure
  is recorded in `docs/qwen-fixes-2026-10/cluster-gui-1105-main-delete.md:89` and
  `cluster-gui-1129-session-note-editor-undo-v19-34b5e30a245f.md:98,184`. Every fold check in that run
  passes, including "folding to used keys shows the four keys" and "unfolding shows every key".
- `NoteEditorTest::foldToDMajorFromTheToolbar` and its helpers sit after the class's `private:` label
  (tests/src/gui/NoteEditorTest.cpp:1216), so QTest does not register them as cases; the function still runs
  because `theKeyColumnNamesARowWhenNoCIsOnScreen` calls it (line 565). My first attempt at the editor case
  landed there too and silently did not run (`...r1/logs/test-1-red.log`: NoteEditorTest "Passed"). I moved
  it into `private slots:` rather than changing how that helper is registered - worth a separate look, not
  fixed here.
- The fold buttons of the note editor are icon-only (`setLabels(false)`, NoteEditorToolbar.cpp:177) and the
  header shows no word for the current fold; at the detail panel's width they are in the More menu. A text
  read-out of the fold would make the state visible without opening a menu - a design question, not this bug.

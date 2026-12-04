FIXED

# cluster new-p23-192 - NoteGrid reported a fold after it had fallen back to every key

`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-192` (branch
`bugs/qwen-new-p23-192`). `<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-192.r1/logs`.
Every command below wrote its own `EXIT=` line into the log named beside it; none was piped.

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

Prerequisite check: `tests/CMakeLists.txt:1392-1393` registers both test files, `build/` was configured and
`zene` built. `NoteGridTest` had never been built in this tree; step 1 built it.

## Commands and exit codes

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target NoteGridTest NoteEditorTest -- -j4` | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (first RED; the editor case was still in the class's `private:` helper section and so not registered - see Other findings) | 8 | `test-1-red.log` |
| 3 | `cmake --build build --target NoteEditorTest -- -j4` (after moving the case into `private slots:`) | 0 | `build-2-red.log` |
| 4 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**RED**: 3 NoteGridTest cases and the editor case fail on `fold()`) | **8** | `test-2-red.log` |
| 5 | `cmake --build build --target zene NoteGridTest NoteEditorTest -- -j4` | 0 | `build-3-green.log` |
| 6 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**GREEN**) | 0 | `test-3-green.log` |
| 7 | `cmake --build build --target NoteMelodyTest NoteEditorFlTest NoteEditorStepInputTest NoteBackgroundAudioTest NoteTransformActionsTest StepGridPanelTest -- -j4` | 0 | `build-4-family.log` |
| 8 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest\|NoteMelodyTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|NoteBackgroundAudioTest\|NoteTransformActionsTest\|StepGridPanelTest)$' --output-on-failure` (family, 8/8) | 0 | `test-4-family.log` |
| 9 | `git diff -- src/gui/noteeditor/NoteGrid.cpp include/NoteGrid.h src/gui/noteeditor/NoteEditor.cpp src/gui/noteeditor/NoteEditorToolbar.cpp > <logs>/fix.patch` | 0 | `fix.patch` (72 lines, the four product files) |
| 10 | `git apply -R <logs>/fix.patch` | 0 | - |
| 11 | `cmake --build build --target zene NoteGridTest NoteEditorTest -- -j4` (reverted) | 0 | `build-8-reverted-final.log` |
| 12 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**RED again**) | **8** | `test-11-red-final.log` |
| 13 | `git apply <logs>/fix.patch` | 0 | - |
| 14 | `cmake --build build --target zene NoteGridTest NoteEditorTest -- -j4` (restored) | 0 | `build-9-restored-final.log` |
| 15 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` (**GREEN again**) | 0 | `test-12-green-final.log` |
| 16 | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest\|NoteMelodyTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|NoteBackgroundAudioTest\|NoteTransformActionsTest\|StepGridPanelTest)$' --output-on-failure` (final tree, 8/8) | 0 | `test-10-family-final.log` |
| 17 | `cd build/tests && ctest -R '^ControlNoteEditor$' --output-on-failure` | **8** | `test-7-control-note-editor.log` - one check fails, `a real instrument is available for the conversion (devices=[])`; every fold check passes (see Other findings) |
| 18 | `cd <wt>/tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=<wt>/tests python3 <logs>/gui-drive.py <wt>/build/zene <logs>/shots` (6/6 checks) | 0 | `gui-2.log` |
| 19 | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_FOLD_SHOT=<logs>/shots/note-editor-fold-menu.png ./NoteEditorTest foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone` | 0 | `test-9-fold-menu-shot.log` |
| 20 | `FEATURE_CHECK_LOG_DIR` unset: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (`RESULT: PASS`, 8 PASS) | `gates-1.log`, `GATE_EXIT=0` |
| 21 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` on the committed tree (8 changed files) | 0 (`RESULT: PASS`, 8 PASS) | `gates-2.log`, `GATE_EXIT=0` |
| 22 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> new-p23-192` | 0 (`RESULT: PASS - submit`) | `submit-1.log`, `submit-2.log`, `SUBMIT_EXIT=0` |

Step 9-15 is the mechanical control the brief asks for: the same test binaries, the same ctest command, the
only variable the four product files. Step 12 names the failures it produces:
`NoteGridTest::foldingToUsedKeysShowsOnlyThose`, `::aFoldWithNothingToFoldToReportsNoFold`,
`::aFoldWithSomethingToShowStillTakes` and
`NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`, all "Compared values are not
the same" (actual `2` = `Used`, expected `0` = `None`). Steps 11 and 14 are EXIT=0, so the red is a test
failure and not a build failure. An earlier identical cycle (`build-5-reverted.log`, `test-5-red-after-revert.log`,
`build-6-restored.log`, `test-6-green-restored.log`) ran before the screenshot helper was added to the editor
test and gave the same red/green; steps 9-15 are the cycle on the final tree.

## GUI evidence

The fold buttons are icon-only in the note editor's header (`NoteEditorToolbar.cpp:177` `setLabels(false)`),
and at the shell's detail-panel width they sit in the header's **More** menu. So the picture of the changed
control is that menu, painted by the test that clicked the button, and the socket's own `window.screenshot`
shows the app state the drive leaves:

- `shots/note-editor-fold-menu.png` sha256 `cdeee41963a9e253a8b916807b5d33627f2b0b6d10bd0a6a7511bb016256f4f3`
  - step 19 (EXIT=0), from `NoteEditorTest::foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone`
  after its real click on **Fold to used keys** on an empty clip: the header's More menu lists *Slice,
  Select, Play, Step input, Record, Quantise, **Fold to scale**, **Fold to used keys**, **Drum view**, Ghost
  notes, Zoom to selection, List* - **no fold checked**, while **Ghost notes** shows what a checked entry
  looks like in the same picture. This is the state the fix changes: before it, `setFold` checked the
  action of the requested fold, so *Fold to used keys* carried the check.
- `shots/note-editor-fold-used-empty-clip.png` sha256 `5d5661fbed64ee6aa9e40ec7adf03497d9d83da8c964e9b7938b70c4c7fdf09`
  - step 18 (EXIT=0): the real `zene` over the control socket, an empty clip in the note editor,
  `window.note_editor_set {fold: "used"}`. Every key is shown, the clip holds no notes, and the run printed
  `fold: none, rows: 128` for both the command's reply and `window.get_state`.
- `shots/note-editor-fold-used-two-keys.png` sha256 `877e3238542065c8a104e3102e045b4de7a533c7b6cd287671ba93f3d0e541ed`
  - step 18: the reference - the same fold once the clip plays C5 and E5. Two rows, `fold: used`, `rows: 2`,
  the fold icon in the header accented. The pair shows the header reporting the fold the rows show.

## Self-check

The five ASK items of `submit_check.py`, each answered from the steps above:

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Steps
  10-15: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (`build-8-reverted-final.log`), ctest **EXIT=8**
  (`test-11-red-final.log`, the four cases named above), `git apply fix.patch` EXIT=0, rebuild EXIT=0
  (`build-9-restored-final.log`), ctest **EXIT=0** 2/2 (`test-12-green-final.log`). Step 4 is the same RED
  before the fix was written, on the same binaries.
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
fold and undo checks pass in step 17, and the command snapshot is untouched because no `ControlCommands*`
file changed.

**Registration.** All four product files are fork-new and already in `tests/fork-sources.txt`
(`include/NoteGrid.h` line 1334, `src/gui/noteeditor/NoteEditor.cpp` 2553, `NoteEditorToolbar.cpp` 2556,
`NoteGrid.cpp` 2557); both test files were already registered in `tests/CMakeLists.txt:1392-1393` and
`tests/all-sources.txt`. No file was added, so no manifest line was needed. `docs/NOTE-EDITOR.md` is fork
documentation.

## Other findings

- `ControlNoteEditor` fails on this box on exactly one check, `a real instrument is available for the
  conversion (devices=[])` - no instrument device loads here, so the CC-to-automation conversion has nothing
  to convert (`test-7-control-note-editor.log`). It is unrelated to this change; the same box-local failure is
  recorded in `docs/qwen-fixes-2026-10/cluster-gui-1105-main-delete.md:89` and
  `cluster-gui-1129-session-note-editor-undo-v19-34b5e30a245f.md:98,184`. Every fold check in that run passes,
  including "folding to used keys shows the four keys" and "unfolding shows every key".
- `NoteEditorTest::foldToDMajorFromTheToolbar` and its helpers sit after the class's `private:` label
  (tests/src/gui/NoteEditorTest.cpp:1216), so QTest does not register them as cases; the function still runs
  because `theKeyColumnNamesARowWhenNoCIsOnScreen` calls it (line 565). My first attempt at the editor case
  landed there too and silently did not run (`test-1-red.log`: NoteEditorTest "Passed"). I moved it into
  `private slots:` rather than changing how that helper is registered - worth a separate look, not fixed here.
- The fold buttons of the note editor are icon-only (`setLabels(false)`, NoteEditorToolbar.cpp:177) and the
  header shows no word for the current fold; at the detail panel's width they are in the More menu. A text
  read-out of the fold would make the state visible without opening a menu - a design question, not this bug.

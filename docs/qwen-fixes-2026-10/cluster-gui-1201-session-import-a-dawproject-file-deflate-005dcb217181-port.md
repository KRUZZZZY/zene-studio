FIXED

# cluster gui-1201-session-import-a-dawproject-file-deflate-005dcb217181-port — "Port: Modal import messages are suppressed in agent runs"

## Verdict

FIXED (a port). The modal box being absent in an agent instance (`--control-socket`) is the documented
contract (`include/UnattendedRun.h:43-51`: a `QMessageBox::exec()` there is a wait on a click that never
comes). The defect is what replaced it: on this branch `File > Import DAWproject...` sent a refusal and the
deviation list to `qWarning` and to nothing a person could read
(`src/gui/TrackRenderMenu.cpp`, `runBusy` and `showNotice`, the `isUnattendedRun()` branches before the fix).
A damaged `project.xml` ("refused with a message listing the problems") and a container with damaged
entries ("a dialog lists each deviation on its own line") were therefore invisible in the window.

The sibling lane `bugs/qwen-gui-1201-session-import-a-dawproject-file-deflate-005dcb217181` already carries
the fix (commits `fd1980186c`, `350c4b63ec`, `6be2cc31f6`, `59dfaf34f8`; none is an ancestor of this branch:
`git merge-base --is-ancestor 59dfaf34f8 HEAD` exits 1). This branch has since grown its own seam
(`DawProjectMenuHooks`, `forceDialogs`, from cluster gui-1203), so the sibling's patch does not apply as it
stands; the port reuses that seam instead of adding the sibling's `setDawProjectPicker`.

## The fix (`src/gui/TrackRenderMenu.cpp`, product code only)

- `showDawProjectReport(heading, lines)` — a NON-MODAL `QDialog` (object name `dawProjectReport`, owned by the
  main window, `WA_DeleteOnClose`) with a heading label and a read-only wrapping `QPlainTextEdit`, one
  report line per block, no horizontal scrollbar. It returns without a window when there is no GUI
  (`getGUI() == nullptr`), so a core-only run is unchanged.
- `refusalLines(message)` — splits the refusal `dawproject.import` produces (the reader's sentence, then
  ` Container deviations (N): [kind] detail; [kind] detail`, built at `src/core/ControlCommandsDawProject.cpp:97-110`)
  into the sentence plus one `- [kind] detail` line each; it splits only on `; ` followed by `[`.
- `importUnattended(path)` — the same registered command `dawproject.import`; a refusal is still `qWarning`-
  logged and now opens the report headed "The file could not be imported:"; an accepted import with
  deviations is logged and opens the report headed by `deviationHeading()`. A clean import opens nothing.
- `importDawProject(path)` — `if (isUnattendedRun() && !menuHooks().forceDialogs) { importUnattended(path); return; }`;
  the attended path (`runBusy` refusal box, `showNotice` deviation box) is unchanged, and so is the
  `forceDialogs` test seam.
- `deviationHeading()` / `deviationLines()` — extracted from `dawProjectImportNotice()` so the notice and the
  report share the one wording; `dawProjectImportNotice()` returns the same text as before
  (`theMenusOfferTheRightItems` still asserts it).

No control command, schema, undo step, core code or audio-thread code changed (GUI-thread only; the
ControlCommandsSnapshot canary does not move). `runBusy`, `queueTrackRender`, export and freeze keep their
existing behaviour.

## Regression test (`tests/src/gui/TrackRenderMenuTest.cpp`)

The file now starts the real GUI (`guitest::startGui`, as the sibling lane's version of this test does) and
puts the instance in agent mode (`setAgentInstance(true)`). Every new slot clicks the real
`File > Import DAWproject...` QAction, with the file dialog answered by the existing
`DawProjectMenuHooks::chooseFile` hook, so the test builds on the unfixed code and fails on its behaviour
assertion (not on a missing helper):

| slot | what it holds | without the fix |
|---|---|---|
| `aCleanImportOpensNoReport` | clean container: no report window, no modal box | passes (guard) |
| `anUnattendedImportListsEveryDeviationInAReport` | 3 CRC-damaged entries (one 166 characters long): non-modal window, `blockCount()==3`, each line names its entry, wrapped (`WidgetWidth`, scrollbar max 0), no modal box | FAILS `report != nullptr` |
| `aRefusedImportSaysWhyOnScreen` | truncated `project.xml`: non-modal window, heading "The file could not be imported:", text names the parse failure, track count unchanged, no modal box | FAILS `report != nullptr` |
| `aRefusalWithManyProblemsListsEachOnItsOwnLine` | truncated `project.xml` + 3 damaged entries: `blockCount()==4` (sentence + one block each), long name in full | FAILS `report != nullptr` |
| `anAttendedImportKeepsItsModalWarning` | `forceDialogs` (a person at the screen): the deviation list is the existing modal warning, no report window | passes (guard) |

No sleeps and no wall-clock waits: the only timer is the existing zero-delay `QTimer::singleShot(0)` that
`triggerAndCapture` queues before the action runs. The pre-existing export tests are unchanged.

## Test matrix

| path | case | proof |
|---|---|---|
| normal | clean import says nothing | `aCleanImportOpensNoReport` |
| normal (attended) | person at the screen still gets the modal box | `anAttendedImportKeepsItsModalWarning` |
| failure | unreadable `project.xml`, damaged entries listed | `aRefusedImportSaysWhyOnScreen`, `aRefusalWithManyProblemsListsEachOnItsOwnLine`, `anUnattendedImportListsEveryDeviationInAReport` |
| exhaustion | a 166-character entry name: wrapped, not cut, no horizontal scroll | `anUnattendedImportListsEveryDeviationInAReport` |
| reconfiguration | `forceDialogs` on/off; no GUI (`getGUI()==nullptr`) returns no window | `anAttendedImportKeepsItsModalWarning`; code (`showDawProjectReport` first line) |
| audio thread | none: GUI-thread menu code, nothing per period | by construction |
| platforms | `QPlainTextEdit`, `QRegularExpression`, `QDialog` only; no Qt 6-only API | builds with Qt 6.12 here; unverified on Qt 5/MSVC |

## Evidence (every command run this session; EXIT codes copied from the logs)

`W` = the worktree, `L` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-import-a-dawproject-file-deflate-005dcb217181-port.r4/logs`.

| step | command | log | EXIT |
|---|---|---|---|
| RED build (test only, product unchanged) | `cmake --build build --target TrackRenderMenuTest -j4` | `build-1.log` | 0 |
| RED test | `cd build/tests && ZENE_GUI_SHOT_DIR=$L/shots-red ctest -R '^TrackRenderMenuTest$' --output-on-failure` | `test-1.log` | 8 (8 passed, 3 failed) |
| GREEN build | `cmake --build build --target zene TrackRenderMenuTest -j4` | `build-2.log` | 0 |
| GREEN test | `cd build/tests && ZENE_GUI_SHOT_DIR=$L/shots ctest -R '^TrackRenderMenuTest$' --output-on-failure` | `test-2.log` | 0 (1/1 passed) |
| 4b save product diff | `git diff -- src/gui/TrackRenderMenu.cpp > $L/fix.patch` | `fix.patch` | 0 |
| 4b revert | `git apply -R $L/fix.patch` | — | 0 |
| 4b build without fix | `cmake --build build --target TrackRenderMenuTest -j4` | `build-3.log` | 0 |
| 4b test without fix | `cd build/tests && ctest -R '^TrackRenderMenuTest$' --output-on-failure` | `test-3.log` | **8** (`Totals: 8 passed, 3 failed`) |
| 4b re-apply | `git apply $L/fix.patch` | — | 0 |
| 4b build with fix | `cmake --build build --target zene TrackRenderMenuTest -j4` | `build-4.log` | 0 |
| 4b test with fix | `cd build/tests && ZENE_GUI_SHOT_DIR=$L/shots ctest -R '^TrackRenderMenuTest$' --output-on-failure` | `test-4.log` | 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W > $L/gates-1.log 2>&1` | `gates-1.log` | 0 (`RESULT: PASS`, 8/8) |

The three failures without the fix (`test-3.log`, `TrackRenderMenuTest.cpp:403`, `:429`, `:453`):

```
FAIL!  : TrackRenderMenuTest::anUnattendedImportListsEveryDeviationInAReport() 'report != nullptr' returned FALSE. (three deviations were said in no window)
FAIL!  : TrackRenderMenuTest::aRefusedImportSaysWhyOnScreen() 'report != nullptr' returned FALSE. (a refusal was said in no window)
FAIL!  : TrackRenderMenuTest::aRefusalWithManyProblemsListsEachOnItsOwnLine() 'report != nullptr' returned FALSE. (a refusal with three problems was said in no window)
```

The same run shows the log lines the old code produced (`QWARN ... dawproject.import refused: the document
could not be parsed: Premature end of document.`): the message existed, only in the log.

Screenshots (the report window, grabbed by the test that clicked the real File-menu action; the offscreen
platform has no screen, so this is the window rendered, not the full main window):
`$L/shots/gui-1201-refusal-report.png` sha256 `697b8f5e84fdb90d3a2f30a33ed315cd1fb037bd92b6c5f018823fce64f94e67`
(heading "The file could not be imported:", "the document could not be parsed: Premature end of document.");
`$L/shots/gui-1201-deviation-report.png` sha256 `64e082414e4644ed2977d0a38af85772c4575d822093edd04afd769d46d34f63`.

## Self-check

- **Regression test fails without the fix, passes with it.** Without: `ctest -R '^TrackRenderMenuTest$'` EXIT=8,
  three `FAIL!` (`test-3.log`); with: EXIT=0 (`test-2.log`, `test-4.log`). The test builds in both states
  (build-3.log EXIT=0), so it fails on behaviour, not on a missing helper.
- **Deterministic.** No sleeps, no wall-clock waits, no threads; fixtures are fixed bytes written to a
  `QTemporaryDir`; the only timer is the zero-delay hop the pre-existing `triggerAndCapture` helper uses.
- **Fix at the cause and complete.** The cause is the unattended branch of the import action. The other path
  into the same function, `forceDialogs`/attended, is kept. Siblings: the Export action (`exportDawProject`)
  and the track-menu commands (`runBusy`, `queueTrackRender`) were read and deliberately left alone; they
  are not import messages (see Other findings).
- **No collateral damage.** `dawProjectImportNotice()` returns the same text (asserted by
  `theMenusOfferTheRightItems`); the attended box is asserted by `anAttendedImportKeepsItsModalWarning`;
  the export tests pass unchanged. No saved data, file format, limit or command is touched.
- **Realtime, undo, commands.** GUI thread only; no allocation on the audio thread; the import's undo step
  is the command's, untouched; no control command added.
- **Not verified:** Qt 5 / MSVC builds (hosted CI); a visible (non-offscreen) display; local TSan does not
  run on this box, and no thread is involved (all GUI thread).

Delegation: Haiku ran the red build and test, and the green build/test plus the step-4b reversal and re-apply sequence (two starts); I read the code, wrote the test and the fix, checked the logs and screenshot, and wrote this report.

## Other findings (not fixed here)

1. The sibling lane's `runBusy` also says refusals of the other menu commands (export, freeze, bounce) in
   the status bar in an unattended run (`59dfaf34f8`, `sayUnattended`). Not ported: the finding is about the
   import's modal messages, and `runBusy` is shared with commands this finding does not name. A refused
   export/freeze/bounce in an agent instance is still only logged on this branch.
2. `forceDialogs` governs only the deviation/loss notice (`showNotice`); a refusal inside `runBusy` is not
   forced to a dialog by it. Harmless for the new code (the import branches on `forceDialogs` itself), noted
   for whoever extends the seam.

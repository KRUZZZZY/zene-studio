FALSE-POSITIVE

gui-1201-session-note-properties-dialog-sets-recu-005dcb217181: FALSE-POSITIVE

# Cluster gui-1201-session-note-properties-dialog-sets-recu-005dcb217181: "Note properties dialog is not reached by the reported double-click"

## Verdict

The note properties dialog is reached by the reported double-click, and the finding's whole control
works end to end on the current branch: a double-click on a note opens the box, setting
*Recurrence (passes)* to 2 with pass bit 1 ticked and pressing OK saves the pair, and reopening the
box the same way shows 2 and a ticked pass 1. I drove exactly that with real X11 pointer events on
the clean `build/zene` this session (section "The decisive experiment", screenshots in `logs/gui-shots/`).

What the sweep saw is a harness artefact. The sweep driver's `dclick` sends two `vncdotool`
`mousePress` calls that arrive 0.1 ms apart and, on this box, are delivered as plain press/release
pairs: Qt never produces a `MouseButtonDblClick` for them. A Qt6 QWidget probe that prints every
mouse event received 12 such pairs and 0 double-clicks, while an `xte` pair with a 60 ms gap was
delivered as one double-click (`logs/plain-probe.log`). So "double-click selected the note without
opening properties" is the harness's second press selecting, not the product declining to open the box.

The three secondary observations in the finding are not defects either:

- **Right-click removes the note.** Intended, documented: `docs/NOTE-EDITOR.md:84` — "Right click or
  drag deletes every note the pointer crosses, whatever the tool".
- **The note list has no Properties action.** The canvas answers Enter with the same dialog
  (`src/gui/noteeditor/NoteCanvasAccess.cpp:134`), and the documented gesture is the double-click
  (`docs/NOTE-EDITOR.md:86`). The list is `window.item_list`, a read model, not the editor's menu.
- **"the note is marked as recurring in the editor"** — out of scope by design:
  `docs/050-features/Q050-242.md:81-86` "There is no per-clip pass counter, and no preview of the
  pattern on the note itself beyond what the boxes show."

No product code was changed, so there is no RED/GREEN patch reversal.

## Evidence (file:line, read this session)

- Double-click entry point: `src/gui/noteeditor/NoteCanvasInput.cpp:409-417`. It opens the box for
  a left double-click on a note with the Draw or Select tool, and skips a note that this very
  gesture drew (`m_justDrawn` / `m_drawnAt`, the documented "a double-click that draws a note does
  not open it").
- Contract: `docs/NOTE-EDITOR.md:86-88` — "**Double-click** a note to open its properties ... OK
  writes the changes as one `note.edit`."
- Right-click erase is intended: `docs/NOTE-EDITOR.md:84`.
- The sibling entry point (the "Properties action" the finding looked for): Enter on the cursor note,
  `src/gui/noteeditor/NoteCanvasAccess.cpp:134`.
- The dialog's recurrence row: `src/gui/noteeditor/NoteProperties.cpp:114` (`addRecurrence`), the pair
  sent together at `:194` (`addRecurrenceChange`), OK at `:205-208`, and the opener
  `:210-215` (`showNoteProperties`: `new NotePropertiesDialog`, `WA_DeleteOnClose`, `open()`).
- Design limit on marking the note: `docs/050-features/Q050-242.md:81-86`.
- Existing regression coverage (unchanged, green): `tests/src/gui/NoteEditorFlTest.cpp:347`
  `aDoubleClickOpensTheNotesPropertiesAndOkIsOneEdit` — `QTest::mouseDClick` on the canvas at a note,
  the box has `recur_length` and `recur_pass_1`, OK is one `note.edit`, and a double-click on an
  empty row draws and opens nothing; and `:382`
  `thePropertiesBoxExposesThePassPatternAndReadsItBack` — length and mask written as a pair, one
  undo, and a reopened box reads the restored pair back.

## The decisive experiment (this session)

**A. Can the sweep's synthetic double-click reach Qt at all?** Minimal Qt6 `QWidget` probe
(`$TMPDIR/plain-probe.cpp`, `g++ $(pkg-config --cflags --libs Qt6Widgets)`), private Xvnc `:79`,
log `logs/plain-probe.log`:

- `vncdotool` `mousePress(1)` twice at (200,150): the probe printed `press, release, press,
  release` for all 12 attempts — no double-click.
- `DISPLAY=:79 xte 'mousemove 300 200' 'mouseclick 1' 'usleep 60000' 'mouseclick 1'`: the probe
  printed `press, release, DOUBLE-CLICK, release`.
- `logs/time-dclick.log` measured the sweep driver's pair:
  `gap between the two press calls 0.1 ms`.

So Qt's double-click detection works on this machine; the sweep's `dclick` is what fails to produce
one. (Its driver is `ux-sweep/gui.py`, outside the worktree.)

**B. Clean product binary.** `build/zene` rebuilt from the branch with no probe edits
(`logs/build-4-clean.log`, EXIT=0), private Xvnc `:78`, app driven with
`--control-socket /tmp/zg-inst/zene.sock`. Set-up only over the socket (`track.add`, `clip.add`,
`note.add_many`, `clip.select`, `window.set_view edit`, `window.note_editor_set`); every step under
test is a real pointer event from `xte`. Note positions come from a pixel scan of the screenshot,
not from a hard-coded guess.

- `xte 'mousemove 773 365' 'usleep 200000' 'mouseclick 1' 'usleep 120000' 'mouseclick 1'` on the
  A#4 note; `gui.py windows` then listed
  `0x20002c  'Note Properties: A#4' at 332,211 size 916x498`.
  Screenshot: `logs/gui-shots/clean-dclick-opens-dialog.png`.
- Recurrence field `520,609`, Ctrl+A, `2` → `logs/gui-shots/clean-dialog-length2.png` shows
  "Recurrence (passes) 2" with only passes 1 and 2 offered.
- Tick pass 1 at `757,609` → `logs/gui-shots/clean-dialog-pass1-ticked.png`.
- OK at `1100,680`; `gui.py windows` then listed only the main window.
- Warm-up click, then the same real double-click on the note again: `gui.py windows` listed
  `0x200035  'Note Properties: A#4' at 548,211 size 485x498` and
  `logs/gui-shots/clean-dialog-reopened-pair.png` shows "Recurrence (passes) **2**" with pass **1**
  ticked — the pair read back after reopening.

**C. Same run on an instrumented build** (temporary `qWarning` in `MainWindow::eventFilter`, since
reverted) showed the same dialog for a real double-click and, in `/tmp/zg-inst/stderr.log`, the
event trail `type=2 at 847,361` (press), `type=4 at 847,361` (`MouseButtonDblClick`),
`type=4` — Qt delivered the double-click to the canvas. That build is not the one cited above; the
clean-binary screenshots are.

## Commands and exit codes

Every code below was printed by the command shown; the raw output is in the named log.

| Command | Result |
| --- | --- |
| `cmake --build build --target zene NoteEditorFlTest -j4 > <logs>/build-4-clean.log 2>&1; echo EXIT=$?` | EXIT=0 (rebuild after reverting the temporary probe) |
| `ctest -R NoteEditorFl --output-on-failure > <logs>/test-1-cleancode.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, `1/1 Test #487: NoteEditorFlTest ... Passed`, `100% tests passed` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/venv/bin/python time-dclick.py 5979 200 150 > <logs>/time-dclick.log 2>&1; echo TIME_EXIT=$?` | EXIT=0, gap 0.1 ms |
| `DISPLAY=:79 xte 'mousemove 300 200' 'mouseclick 1' 'usleep 60000' 'mouseclick 1'; echo EXIT=$?` | EXIT=0, probe printed one `DOUBLE-CLICK` |
| `DISPLAY=:78 xte 'mousemove 773 365' 'usleep 200000' 'mouseclick 1' 'usleep 120000' 'mouseclick 1'; echo DCLICK_EXIT=$?` | EXIT=0, `Note Properties: A#4` window appeared |
| `TERRA_GUI_STATE=<state> gui.py windows; echo WINDOWS_EXIT=$?` / `gui.py shot <name>; echo SHOT_EXIT=$?` | EXIT=0 each time |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates.log 2>&1; echo GATES_EXIT=$?` | EXIT=0, `RESULT: PASS` (before the report existed: `0 changed files`) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-2-with-report.log 2>&1; echo GATES_EXIT=$?` | EXIT=0, `RESULT: PASS` with this report in the tree (`1 changed files`) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-note-properties-dialog-sets-recu-005dcb217181 > <logs>/submit-check.log 2>&1; echo SUBMIT_EXIT=$?` | EXIT=0, `RESULT: PASS - submit`, five ASK items (all five rows PASS: commits, working tree clean, report, tests, gates) |

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-note-properties-dialog-sets-recu-005dcb217181.r1/logs`.
The failing build is not in this list because there is none: no product change was made. Scratch
paths (`$TMPDIR/plain-probe.cpp`, scripts, VNC instances) are outside the repository and were
deleted or stopped at the end.

## Gates

`feature_check.py` on this worktree (`logs/gates.log` before the report, `logs/gates-2-with-report.log`
with it — identical table):

```
feature-check kads-gui-1201-session-note-properties-dialog-sets-recu-005dcb217181 (base 005dcb217, 0 changed files; ...)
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

With the report in the tree the same run reports `1 changed files` and the same eight PASS rows,
`RESULT: PASS` (`logs/gates-2-with-report.log`, `GATES_EXIT=0`).

## Self-check

The five ASK items from `submit_check.py`, answered in order:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Not applicable: the verdict is FALSE-POSITIVE, so there is no product change and no patch to
   reverse (step 4b needs a `fix.patch`, and `git diff` of product files is empty —
   `git status --short` prints nothing). The behaviour this finding reports is already guarded by
   `NoteEditorFlTest::aDoubleClickOpensTheNotesPropertiesAndOkIsOneEdit`
   (`tests/src/gui/NoteEditorFlTest.cpp:347`) and
   `NoteEditorFlTest::thePropertiesBoxExposesThePassPatternAndReadsItBack` (`:382`), green on the
   committed tree: `ctest -R NoteEditorFl --output-on-failure` → EXIT=0, `1/1 Test #487 ... Passed`
   (`logs/test-1-cleancode.log`), plus the raw QtTest run `4 passed, 0 failed, 0 skipped`
   (`logs/test-0-baseline.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The existing guards use
   `QTest::mouseDClick`/`mousePress`/`mouseRelease` and widget signals only; no sleeps, no wall-clock
   reads. `aDoubleClickOpensTheNotesPropertiesAndOkIsOneEdit` even documents the `QTest` clock rule it
   relies on (`NoteEditorFlTest.cpp:371-373`) so that the press/double-click/release sequence stays
   inside one double-click window. My new evidence is the GUI run, which is not a test and is not
   claimed as one.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   Nothing was changed. The two entry points into `showNoteProperties` were both read:
   `NoteCanvasInput.cpp:409-417` (double-click) and `NoteCanvasAccess.cpp:134` (Enter). The
   documented rules they must follow are `docs/NOTE-EDITOR.md:84` (right-click erases) and `:86-88`
   (double-click opens; a double-click that draws does not). All four agree with the code, and the
   dialog writes the recurrence pair in one `note.edit` (`NoteProperties.cpp:194-208`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** The only change in this
   commit series is this report file; no loader, schema, model or command is touched, and no limit or
   check was added. The branch's commits carry only this file on top of base `005dcb2171`
   (`git diff --stat 005dcb2171..HEAD` names just the report), and `git status --short` prints
   nothing.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** `src/gui/noteeditor/NoteCanvasInput.cpp:409-417` opens the dialog for a
   left double-click on a note (Draw or Select), and `docs/NOTE-EDITOR.md:86-88` states that contract;
   `src/gui/noteeditor/NoteCanvasAccess.cpp:134` is the second entry point. The observation the
   finding rests on comes from the harness, not the product: `logs/plain-probe.log` shows 12
   `vncdotool` press/release pairs and no `DOUBLE-CLICK`, while an `xte` pair is delivered as a
   double-click. The GUI run on `build/zene` confirms the product side
   (`logs/gui-shots/clean-dclick-opens-dialog.png`,
   `logs/gui-shots/clean-dialog-reopened-pair.png`).

Other checks:

- **Decision with evidence:** FALSE-POSITIVE, evidence in "Evidence (file:line)" and the
  clean-binary screenshots under `logs/gui-shots/`.
- **Realtime, undo and commands:** untouched. No control command was added, so the
  `ControlCommandsSnapshot` canary does not move.
- **Registration and gates:** no new product file, no inherited file changed, so neither list file
  changes; `feature_check.py` is PASS on all eight rows, twice.

## Other findings

- The sweep's `dclick` cannot open this dialog: two `vncdotool` `mousePress` calls 0.1 ms apart, which
  the app's platform of record does not turn into a `MouseButtonDblClick`
  (`logs/plain-probe.log`, `logs/time-dclick.log`). Any sweep control that depends on a double-click
  will report a false failure. Suggested fix in the harness, not in this repository: send
  press/release/press with a gap of ~50-100 ms, or use XTEST via `xte` as this report did.
- `Xvnc` on this box segfaults in `GlxExtensionInit` at startup unless it is started with
  `-extension GLX`. Worth knowing for any GUI harness that starts its own server.
- After `window.note_editor_set` rebuilds the docked note editor, the first pointer press into the
  canvas was swallowed (no selection, no dialog); a click on the panel title first made the next real
  double-click work. That is a first-click-after-rebuild quirk, measured only from the outside, and I
  did not investigate it further because it is outside this finding.

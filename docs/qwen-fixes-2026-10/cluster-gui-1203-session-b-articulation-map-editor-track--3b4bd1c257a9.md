FIXED

# cluster gui-1203-session-b-articulation-map-editor-track--3b4bd1c257a9: the articulation editor's status line names where a note picks its articulation

Verdict: **REAL, FIXED**. The label above the articulation table read
`1 of 64 articulations. A note asks for one by its number (note.edit 'articulation').` - a registered command id
and a quoted argument key in a musician's window, which is the shape T04 forbids
(`~/.local/share/zene-bunny-fix/ux-sweep/ux-heuristics.md:32`: "raw ids or keys instead of names: snake_case,
ui.menu.x, UUIDs, enums (ugly)"). The fix names the place a person actually picks an articulation - the note
editor's Articulation menu - so the same line reads
`1 of 64 articulations. A note asks for one by its number, from the note editor's Articulation menu.`

## Evidence of the defect (this branch, base 8e48d6bd35)

- `src/gui/noteeditor/ArticulationMapEditor.cpp:194` (the line the finding names, still there on this branch):

  ```cpp
  m_status->setText(m_message.isEmpty() ? tr("%1 of %2 articulations. A note asks for one by its number (note.edit 'articulation').")
      .arg(m_entries.size()).arg(NoteConditions::MaxArticulations) : m_message);
  ```

- That label is the first widget of the dialog's layout (`src/gui/noteeditor/ArticulationMapEditor.cpp:146`,
  `layout->addWidget(m_status)`), so it is on screen whenever the editor is open - the text the sweep
  photographed above the table.
- Reproduced in this session on the unmodified product code, by the new test's first run
  (`test-1-red.log`, **EXIT=8**) and again on the reverted build in step 4b (`test-8-red-reverted.log`,
  **EXIT=8**), both printing:

  ```
  FAIL!  : ArticulationMapEditorTest::theStatusLineNamesTheArticulationMenuNotTheCommand() Compared values are not the same
     Actual   (statusText(editor))                                   : "0 of 64 articulations. A note asks for one by its number (note.edit 'articulation')."
     Expected (sentence.arg(0).arg(NoteConditions::MaxArticulations)): "0 of 64 articulations. A note asks for one by its number, from the note editor's Articulation menu."
  ```

- The musician-facing route exists and is already named in the product and its docs: the note editor's
  `Articulation` submenu (`src/gui/noteeditor/NoteEditorMenus.cpp:255`, the entries per articulation at `:149`,
  its `Edit Articulations...` entry at `:153`), described as "the note editor's right-click Articulation menu"
  (`docs/NOTE-EDITOR.md:229`). The command id is the agent surface's word for it, not the window's.

## The fix (the cause, one line and its comment)

`src/gui/noteeditor/ArticulationMapEditor.cpp:194-196`:

```cpp
	// A person reads where a note picks its articulation, not the command that carries the number.
	m_status->setText(m_message.isEmpty() ? tr("%1 of %2 articulations. A note asks for one by its number, from the "
		"note editor's Articulation menu.").arg(m_entries.size()).arg(NoteConditions::MaxArticulations) : m_message);
```

Nothing else moves: the count (`%1 of %2`), the refusal path (`m_message`), the load-failure path
(`listed.errorMessage` / `why`, `:188`), the remap line (`:277`), every refusal sentence (`:285`, `:288`, `:303`,
`:318`, `:319`, `:358`, `:373`, `:79`) and the table's tooltip (`:114`) are byte-for-byte what they were. No
command, argument, reply, undo step, save format or control command changed, and no header changed (so no third
target had to be rebuilt; `zene` and the test were rebuilt anyway).

Siblings of the changed text, checked and deliberately left alone:

| place | text | why unchanged |
| --- | --- | --- |
| `src/gui/noteeditor/ArticulationMapEditor.cpp:114` | the table tooltip: "A note asks for an articulation by its number here. Keyswitch is a key (0-127)..." | already free of ids and keys; says the same thing in the same words |
| `:277` | "%1 notes now follow their articulation to its new place." | same |
| `:285`, `:303`, `:318`, `:319`, `:358`, `:373`, `:79` | the editor's refusals | same; the failure path is asserted in the new test (`aRefusalReadsAsASentenceNotACode`) |
| `:188` | the engine's refusal / `ArticulationMap::fromJson` reason, shown verbatim | the engine's own words are the contract (T13); `ControlCommandsNotePlayback.cpp:196-224` builds them from values ("at most 64 articulations", "'from' has one old position..."), never from an id |
| `src/core/ControlCommandsNotePlayback.cpp:326`, `:333`, `:30` | the registered `track.articulations_set` description, which does spell `note.edit 'articulation'` | that is the **agent surface**'s vocabulary (and `tools/mcp-zene-control/zene_control/commands_snapshot.json` is generated from it), not GUI text; changing it would move the ControlCommandsSnapshot canary, which a bug fix must not do |

## Test matrix

| path | case | where |
| --- | --- | --- |
| normal | the editor opens on a track: the line reads the new sentence at "0 of 64"; one `QTest::mouseClick` on the editor's own **New** button adds the entry and the line reads "1 of 64" with the same sentence, and holds neither a dotted id nor a quoted key | `ArticulationMapEditorTest::theStatusLineNamesTheArticulationMenuNotTheCommand` (`tests/src/gui/ArticulationMapEditorTest.cpp:247`) |
| failure | a refused edit (a name of blanks) shows the editor's own sentence - "An articulation needs a name." - with no id and no key | `::aRefusalReadsAsASentenceNotACode` (`:267`) |
| exhaustion | the 64-entry ceiling and its refusal ("A track holds at most 64 articulations.") are unchanged and already covered by `::aRefusedEditChangesNothing`; the new test pins the "0 of 64"/"1 of 64" figures the same `NoteConditions::MaxArticulations` produces | `::aRefusedEditChangesNothing` + new test |
| reconfiguration | the "%1 notes now follow their articulation to its new place." line after a move that remaps notes (`:277`) is untouched, and `::notesFollowTheirArticulation` still drives that path | `::notesFollowTheirArticulation` |
| audio thread | not touched: the diff is one `QLabel::setText` with `tr()` strings on the GUI thread; no process/play/period code, no allocation, lock, wait, signal or I/O added on the audio path | `git diff -- src/gui/noteeditor/ArticulationMapEditor.cpp` |
| platforms | `tr`, `QStringLiteral`, `QLabel`, `QPushButton`, `QTest::mouseClick`, `QRegularExpression`; no Qt-6-only API, no POSIX-absolute-path assertion, no `std::filesystem` | the test diff |

## Prerequisite check before editing (procedure step 3)

- The regression target exists and is registered: `tests/src/gui/ArticulationMapEditorTest.cpp` in
  `tests/CMakeLists.txt:1636` and `tests/fork-sources.txt`, built by `build/tests/ArticulationMapEditorTest`;
  it passed before any edit (`build-0-baseline.log` EXIT=0, `test-0-baseline.log` EXIT=0, 1/1).
- The product file is fork-NEW and already registered (`tests/fork-sources.txt`, and
  `tests/all-sources.txt`), so no list edit is needed for a change inside it.
- One prerequisite could not be met: a **new** test target (the pattern of
  `tests/src/gui/InspectorAddInsertCaptureTest.cpp` / `TrackManagerCpuColumnCaptureTest.cpp`) needs a CMake
  reconfigure, which this lane's build tree refuses:
  `bunny-guard: configuring is the parent's job; the lane build tree is already configured. Use 'cmake --build
  build --target <t>'.` (`build-4b-reconfigure.log`, **EXIT=97**), and the build then says
  `make: *** No rule to make target 'ArticulationStatusCaptureTest'. Stop.` (`build-4-capture.log`, **EXIT=2**).
  The harness file was removed and its registrations reverted (`git status` shows only the two changed files),
  and the GUI artifact is captured through the seam in the existing test instead (see "GUI artifact").

## RED, then GREEN (step 4)

| step | command (worktree root unless noted) | EXIT | log |
| --- | --- | ---: | --- |
| baseline build | `cmake --build build --target ArticulationMapEditorTest -j 4` | 0 | build-0-baseline.log |
| baseline test | `cd build/tests && ctest -R '^ArticulationMapEditorTest$' --output-on-failure` | 0 | test-0-baseline.log |
| RED build (new test, product untouched) | `cmake --build build --target ArticulationMapEditorTest -j 4` | 0 | build-1-red.log |
| RED run | `cd build/tests && ctest -R '^ArticulationMapEditorTest$' --output-on-failure` | **8** | test-1-red.log |
| intermediate run (fix in, test's own over-broad apostrophe check tripped on "editor's") | same build + ctest | 0 / **8** | build-2-green.log / test-2-green.log |
| GREEN build (check tightened to a quoted-key pattern) | `cmake --build build --target ArticulationMapEditorTest -j 4` | 0 | build-3-green.log |
| GREEN run | `cd build/tests && ctest -R '^ArticulationMapEditorTest$' --output-on-failure` | **0** | test-3-green.log |

The intermediate failure is reported rather than hidden: `FAIL! ... '!text.contains(QLatin1Char('\''))' returned
FALSE. (1 of 64 articulations. A note asks for one by its number, from the note editor's Articulation menu.)`
(`test-2-green.log`) - the product line was already correct there; the test's check was wrong, and it now
matches a quoted key (`'[a-z_]+'`) instead of any apostrophe
(`tests/src/gui/ArticulationMapEditorTest.cpp:85-89`, used at `:261`).

## 4b - the test catches the bug (product hunks only, test untouched)

`logs/4b-commands.log`, copied verbatim (product patch: `logs/fix.patch`, only
`src/gui/noteeditor/ArticulationMapEditor.cpp`):

```
git diff -- src/gui/noteeditor/ArticulationMapEditor.cpp > <logs>/fix.patch
EXIT=0
git apply -R <logs>/fix.patch
EXIT=0
cmake --build build --target ArticulationMapEditorTest -j 4   (fix reverted)
EXIT=0
cd build/tests && ctest -R ^ArticulationMapEditorTest$ --output-on-failure   (fix reverted)
EXIT=8
git apply <logs>/fix.patch
EXIT=0
cmake --build build --target zene ArticulationMapEditorTest -j 4   (fix restored)
EXIT=0
cd build/tests && ctest -R ^ArticulationMapEditorTest$ --output-on-failure   (fix restored)
EXIT=0
```

The reverted run fails for the reported reason and only in the new case (`test-8-red-reverted.log`): the old
text `"0 of 64 articulations. A note asks for one by its number (note.edit 'articulation')."` against the
expected sentence, `0% tests passed, 1 tests failed out of 1`. The restored run:
`100% tests passed out of 1` (`test-9-green-restored.log`).

## Family (green)

```
cd build/tests && ctest -R 'Articulation' --output-on-failure     > test-6-family.log   EXIT=8
cmake --build build --target ArticulationPlaybackTest -j 4        > build-6-family-target.log EXIT=0
cd build/tests && ctest -R 'Articulation' --output-on-failure     > test-7-family.log   EXIT=0
```

The first family run found `ArticulationPlaybackTest` **Not Run** (its binary had never been built in this tree),
so it was built and the family re-run: `ArticulationPlaybackTest` 12 slots passed,
`ArticulationMapEditorTest` passed, `100% tests passed out of 2` (`test-7-family.log`).

## Gates (step 5)

`gate-1-feature-check.log` - `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3
~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped **EXIT=0**, 2 changed files:

```
feature-check kads-gui-1203-session-b-articulation-map-editor-track--3b4bd1c257a9 (base 8e48d6bd3, 2 changed files)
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

No gate, limit or baseline was changed. The complexity gate names no new item: the two new test slots are 17 and
12 lines with no loop of their own, and the helpers are one-branch functions.

## GUI artifact (the changed entry point driven, then captured)

```
cd build/tests && ZENE_ARTICULATION_SHOT=<logs>/articulation-status.png \
  ctest -R '^ArticulationMapEditorTest$' --output-on-failure -V      > test-5-shot.log   EXIT=0
sha256sum <logs>/articulation-status.png                             > articulation-status.sha256
```

- The drive is the sweep's own interaction through the real widget: the editor opens on an instrument track, and
  `QTest::mouseClick(add, Qt::LeftButton)` on the dialog's **New** button adds the entry
  (`tests/src/gui/ArticulationMapEditorTest.cpp:255-257`). No handler and no control command is called to make
  the status change; the button runs `addEntry()` -> `track.articulations_set`, the same one-undo-step path a
  person gets (also asserted by `::everyEditIsOneUndoStep`).
- The capture seam is `saveShotIfAsked` (`:104-121`), inert unless `ZENE_ARTICULATION_SHOT` names a path. It
  asks the product's `window.screenshot` (`window: "active"`) first and falls back to the editor's own `grab()`;
  which one fired is in the log rather than claimed:

  ```
  window.screenshot did not render the editor ( command 'window.screenshot' requires an interface: this instance
  has no main window ); grabbing it instead: .../articulation-status.png
  ```

  `window.screenshot` needs a shell window (`src/gui/ControlCommandsShell.cpp:406-407`), and this test process has
  no `MainWindow` - the same fallback the accepted `DrumRackPanelTest` capture uses.
- The PNG (17 161 bytes, **sha256 `e4ad167be56ba6b0fca8e1c076fe9a61d097068949daad8fd3a2d8c31e3360c9`**) shows the
  dialog as the click leaves it: the status line
  **"1 of 64 articulations. A note asks for one by its number, from the note editor's Articulation menu."**, the
  headers #, Name, Keyswitch, Program, Controller, Value, one row, and the New/Duplicate/Move Up/Move Down/
  Remove/Close buttons. I opened the file this session and read the line in it.
- Why not the control socket: the registry has no command that opens a menu or triggers an action (recorded in
  `docs/qwen-fixes-2026-10/cluster-gui-1129-session-view-crash-reports-from-the-help-34b5e30a245f.md:66`), and
  the entry this dialog hangs off is a `QAction` in the Track menu
  (`src/gui/shell/ShellCommandMenus.cpp:264-268`). Adding such a command is forbidden for a bug fix because it
  moves the ControlCommandsSnapshot canary.

## Files

```
 src/gui/noteeditor/ArticulationMapEditor.cpp |  5 +-     (the cause: one status sentence)
 tests/src/gui/ArticulationMapEditorTest.cpp  | 91 ++++++  (two regression slots, the helpers, the capture seam)
 docs/qwen-fixes-2026-10/cluster-gui-1203-session-b-articulation-map-editor-track--3b4bd1c257a9.md   (this report)
```

Both changed files are already registered (`tests/fork-sources.txt`, `tests/all-sources.txt`); no list changed,
so nothing was added to `tests/upstream-modifications.txt`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R fix.patch`, rebuild (EXIT=0), `ctest -R '^ArticulationMapEditorTest$'` **EXIT=8** - the reported
  old text against the expected sentence, `0% tests passed, 1 tests failed out of 1`
  (`test-8-red-reverted.log`). Restored: `git apply fix.patch`, rebuild of `zene` + the test (EXIT=0),
  `ctest -R '^ArticulationMapEditorTest$'` **EXIT=0**, `100% tests passed out of 1`
  (`test-9-green-restored.log`). Every command and exit code is in `4b-commands.log`; the first RED run before
  any fix was `test-1-red.log` EXIT=8.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It reads the status label's text directly
  after a synchronous `QTest::mouseClick` on the button (no `QTest::qWait`, no timer, no thread, no threshold).
  The only seams are (a) `ZENE_ARTICULATION_SHOT`, which only writes a PNG, and (b) the editor's existing
  constructor, which does not poll. The changed line is a pure function of the entry count and the message, so
  there is no state to race: `reload()` sets it, and both the click and the construction call it synchronously.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the single `tr()`
  string in `reload()` (`src/gui/noteeditor/ArticulationMapEditor.cpp:194-196`); `reload()` is the only writer of
  that sentence (called by the constructor `:150`, `refresh()`, and `fail()`), so every path through the dialog
  gets the new words. The siblings are tabulated above: the tooltip (`:114`), the remap line (`:277`), the
  refusals (`:79`, `:285`, `:288`, `:303`, `:318`, `:319`, `:358`, `:373`) and the load-failure line (`:187`) were
  read and left as they are - none of them carries an id or a key. The two paths into the same sentence (a fresh
  `reload()` and `fail()` -> `reload()`) are both exercised by the two new slots.
- **No collateral damage: old projects and saved data load as before.** Nothing in the save/load path changed:
  the diff touches one `setText` call, so `ArticulationMap::save/load` (`src/core/ArticulationMap.cpp:104-140`),
  the `articulations` attribute and every project file are untouched; `::theEditedMapSavesWithTheProject` (save,
  clear, reopen, reopen the editor) and `::anEmptiedMapLeavesNoStaleAttributeOnAReusedElement` still pass in the
  same run. No limit or check was added, so no caller can newly be rejected; the 64-entry ceiling and its
  message are the same code as before (`:284`, `:302`).
- **Realtime, undo and commands.** The diff is `QLabel::setText` with `tr()` strings on the GUI thread; nothing
  runs on the audio thread, nothing allocates there, no lock, wait, log or signal was added, and no control
  command, schema, reply or reversibility class changed (so the ControlCommandsSnapshot canary does not move).
  The undo story is unchanged: every edit is still exactly one `track.articulations_set`
  (`::everyEditIsOneUndoStep`, passing).
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is REAL: the text was at
  `src/gui/noteeditor/ArticulationMapEditor.cpp:194` on base `8e48d6bd35`, and the reverted build reproduced it
  this session.
- **Registration and gates.** `feature_check.py` **EXIT=0**, all eight rows PASS (`gate-1-feature-check.log`);
  no new file, so no manifest changed; the branch's two changed files are the report and the two product/test
  files.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1203-session-b-articulation-map-editor-track--3b4bd1c257a9` **EXIT=0**, `RESULT: PASS - submit`
  (`submit-check-1.log`): commits on the branch, working tree clean, this report, the changed test and the gates
  all PASS, and no FAIL row. The five ASK items are the bullets above, in their order, with the log names and exit
  codes they cite.

## Other findings (not fixed here)

1. `src/core/ControlCommandsNotePlayback.cpp:30`, `:326` and `:333` spell `note.edit 'articulation'` in the
   registered command's agent-facing description, and `tools/mcp-zene-control/zene_control/commands_snapshot.json`
   carries it to the control surface. That is the agent vocabulary by design; not changed, because a GUI copy fix
   must not move the snapshot canary.
2. `ArticulationPlaybackTest`'s binary was missing from this lane's build tree (`test-6-family.log`, "Not Run"),
   so `ctest -R 'Articulation'` fails with EXIT=8 on a clean checkout until something builds that target. Built
   here (`build-6-family-target.log` EXIT=0); it is a tree-state artefact, not a defect in this diff.
3. A new C++ test target cannot be added in this lane at all: `cmake -S . -B build` is refused with
   `bunny-guard: configuring is the parent's job; the lane build tree is already configured`
   (`build-4b-reconfigure.log`, EXIT=97). Worth knowing before a job asks for a new capture harness.

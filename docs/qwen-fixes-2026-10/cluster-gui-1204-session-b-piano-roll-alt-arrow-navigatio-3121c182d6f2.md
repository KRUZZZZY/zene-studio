FIXED

# Cluster gui-1204-session-b-piano-roll-alt-arrow-navigatio-3121c182d6f2

Accessible note editor state violates its response schema (`src/gui/ControlCommandsNoteEditor.cpp`, historical line 242).

## Verdict and what was real

REAL. `window.note_editor_set` answered with the note editor's own state, and that state's `row_height`
was bounded by the command's result schema at 40 px while the note grid legitimately reports 52 px in
accessible mode. With `ZENE_CONTROL_CHECK_RESULTS` on, every such reply was refused - the toast in the
sweep came from the Inspector's own `invoke()`, which reports a refused `window.note_editor_set` - and
the deterministic failure message is exactly the finding's: `result.row_height: 52 is above the maximum 40`.

The chain, on this branch (line numbers in the current tree):

- `src/gui/noteeditor/NoteCanvas.cpp:117-120` - in accessible mode the canvas raises the grid's floor to a
  touch row and re-clamps the current height:
  `m_state.grid.setMinRowHeight(tokens::targetSize() + tokens::targetSpacing(0))` (44 + 8 = 52) then
  `m_state.grid.setRowHeight(m_state.grid.rowHeight())`.
- `include/NoteGrid.h:80-81` - `setMinRowHeight` clamps to `[6, 64]`; `include/NoteGrid.h:75-77` - `rowHeight()`
  is "clamped to [minRowHeight, 64]".
- `src/gui/noteeditor/NoteGrid.cpp:83-88` - the producer's ceiling:
  `const int maximum = m_minRowHeight > 6 ? 64 : 40;` then `m_rowHeight = std::clamp(px, m_minRowHeight, maximum)`.
  So an accessible grid's row height is always `[52, 64]`.
- `src/gui/noteeditor/NoteEditor.cpp:509` - `describe()` reports `{QStringLiteral("row_height"), g.rowHeight()}`.
- `src/gui/ControlCommandsNoteEditor.cpp:242` (base) - the result schema declared
  `{QStringLiteral("row_height"), integerProperty(6, 40)}`: narrower than the producer, so the command broke
  the schema it published.
- `src/core/ControlSchema.cpp:191` (`resultSchemaViolation`) and `:246-260` (`finishResult`): the check that
  turns a successful reply into `Refused` with `<id> broke its own resultSchema (ZENE_CONTROL_CHECK_RESULTS)`.

Independent proof that 52 is the product's real accessible row height already existed in the tree:
`tests/src/gui/TouchLayoutTest.cpp:456` (`QCOMPARE(grid.minRowHeight(), 52)`) and `:459-461` (vertical zoom
cannot shrink below 52 px). The same defect was also recorded unfixed by another lane
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-b-accessible-mode-large-targets--34b5e30a245f.md:75-77`).

Reproduced this session before any product change, in the new test binary with `ZENE_CONTROL_CHECK_RESULTS`
set by the build's ctest environment - `logs/test-7-red.log`:

```
QWARN  : NoteEditorAccessibleSchemaTest::theAccessibleRowHeightSatisfiesTheResultSchema() window.note_editor_set refused: window.note_editor_set broke its own resultSchema (ZENE_CONTROL_CHECK_RESULTS): result.row_height: 52 is above the maximum 40
FAIL!  : NoteEditorAccessibleSchemaTest::theAccessibleRowHeightSatisfiesTheResultSchema() 'reply.ok' returned FALSE. (...)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 2832ms
```

## Fix (at the cause)

`src/gui/ControlCommandsNoteEditor.cpp:242-244` - the result schema now spans what its producer can report:

```cpp
// 6..64: NoteGrid::setRowHeight's own floor and ceiling. Accessible mode's touch rows are 52 px,
// so a 40 px cap refused the editor's own state (gui-1204).
{QStringLiteral("row_height"), integerProperty(6, 64)},
```

That is the whole product change: one schema bound, set to `NoteGrid::setRowHeight`'s own
`[6, 64]` range, with no other field, command, handler, undo class or save format touched.

Every other path that carries the same value was checked and needs no change:

- `window.get_state` embeds the same object (`src/gui/ControlCommandsWindow.cpp:155` calls
  `noteEditorState()`), but declares it as `objectProperty()` (`ControlCommandsWindow.cpp:241-245`), so it
  never bounds `row_height` - it was not refused during the sweep and is unaffected.
- No other command declares `row_height`: the only occurrences in the product are the schema entry
  (`ControlCommandsNoteEditor.cpp:244`) and its producer (`NoteEditor.cpp:509`).
- The step grid's sibling command (`window.step_grid`) answers `rows` as an array of keys
  (`src/gui/ControlCommandsStepGrid.cpp:132,139-141`), with no row height at all.
- `NoteGridTest` fixes the non-accessible ceiling in place (`tests/src/gui/NoteGridTest.cpp:160-161`:
  `setRowHeight(64)` stays 40 without accessible mode), so the schema's new 64 does not widen standard mode.

## Regression test

`tests/src/gui/NoteEditorAccessibleSchemaTest.cpp` (new; registered at the end of `LMMS_TESTS` in
`tests/CMakeLists.txt` with `QT_QPA_PLATFORM=offscreen`, and in `tests/all-sources.txt`), slot
`theAccessibleRowHeightSatisfiesTheResultSchema`:

1. starts the real `GuiApplication` in accessible mode (`ConfigManager` `ui/density = accessible` before
   `guitest::startGui`, the shape `TouchLayoutTest` uses), selects a MIDI clip (`window.select`), and
   **clicks the Inspector panel's own "Edit notes" button** - the entry point the sweep used;
2. asserts the click opened that clip in the note editor (`getGUI()->noteEditor()->clipId()`);
3. takes the reply `window.note_editor_set` produces and asserts
   `reply.result["row_height"] >= tokens::targetSize() + tokens::targetSpacing(0)` (the accessible row) and
   `control::resultSchemaViolation(command->resultSchema, reply.result).isEmpty()` - the same function
   `finishResult` runs on every reply;
4. keeps the bound alive: the same reply with `row_height = 65` (one above `NoteGrid::setRowHeight`'s
   ceiling) must still be refused, so the test fails if the check is deleted instead of widened;
5. renders the resulting state with the product's `window.screenshot` command into
   `$QWEN_CAPTURE_DIR/note-editor-accessible-rows.png`.

Deterministic: no wall-clock wait, no sleep, no race. The oracle is the reply object and the declared
schema; the accessible floor is the executable's own startup configuration and the value comes from the
product (`describe()`), not from the test.

## Commands and exit codes (this session; logs in the run's `logs/` folder)

| Step | Command | EXIT | Log |
|---|---|---|---|
| product diff exported | `git diff -- src/gui/ControlCommandsNoteEditor.cpp > logs/fix.patch` (15 lines) | 0 | `logs/fix.patch` |
| product change reversed | `git apply -R logs/fix.patch` | 0 | - |
| reconfigure for the new test target | `cmake --build build --target rebuild_cache -j4` | 0 | `logs/build-6a-reconfigure.log` |
| RED build | `cmake --build build --target NoteEditorAccessibleSchemaTest -j4` | 0 | `logs/build-6c-red.log` |
| RED test (product change reverted) | `ctest -R NoteEditorAccessibleSchemaTest --output-on-failure` (cwd `build/tests`) | **8** | `logs/test-7-red.log` |
| product change restored | `git apply logs/fix.patch` | 0 | - |
| GREEN build (test and app) | `cmake --build build --target NoteEditorAccessibleSchemaTest zene -j4` | 0 | `logs/build-7-green.log` |
| GREEN test | `ctest -R NoteEditorAccessibleSchemaTest --output-on-failure` | **0** | `logs/test-8-green.log` |
| family test (11 neighbours + the new one) | `ctest -R "TouchLayoutTest\|NoteEditorTest\|NoteGridTest\|ControlResultSchemaTest\|ControlNoteEditor\|ControlStepGrid\|StepGridPanelTest\|LaneReadoutTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|AccessibilityWalkTest\|NoteEditorAccessibleSchemaTest" --output-on-failure` | **0** (12/12) | `logs/test-9-family.log` |
| commands snapshot ctest (id surface unchanged) | `ctest -R "^ControlCommandsSnapshot$" --output-on-failure` | **0** | `logs/test-10-snapshot.log` |
| gates (all gates, final tree) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (8/8 PASS) | `logs/gates-4.log` (an earlier run of the same tree staged without this report: `logs/gates-3.log`, EXIT 0, 8/8) |

Earlier in the same session, before the standalone file existed, the same assertions ran as a slot of
`tests/src/gui/TouchLayoutTest.cpp`: RED `logs/test-1-red.log` EXIT 8, GREEN `logs/test-2-green.log` EXIT 0,
reversed `logs/test-5-reversed.log` EXIT 8, restored `logs/test-6-restored.log` EXIT 0. That slot pushed
`TouchLayoutTest.cpp` to 523 code lines and the file-length gate reported
`new file over 500 lines: tests/src/gui/TouchLayoutTest.cpp` (`logs/gates-1.log`, EXIT 1), so the test was
moved into its own file and `TouchLayoutTest.cpp` is unchanged from the base.

## GUI evidence

`logs/capture/note-editor-accessible-rows.png` (151847 bytes, sha256
`9fb1c51ac6ed11777223fc440e4d623d40982548edb601001a93d8384952afe9`), written by the test through the
product's `window.screenshot {window: main}` after the Inspector's "Edit notes" click. It shows the
accessible shell (Inspector on the left with its "Edit notes" button for the selected clip, the NOTE
EDITOR panel open on the Edit view with the clip's C5 note at the 52 px accessible row height, `C5` in the
key column) and no schema error anywhere - the state the finding describes, after the fix. I opened the
image and checked it before naming it here.

## Test matrix

| Path | Case | Where it is held |
|---|---|---|
| normal | accessible mode reports 52 px rows and `window.note_editor_set`'s reply satisfies its own schema | `theAccessibleRowHeightSatisfiesTheResultSchema`, assertions 2-3 (`logs/test-8-green.log` EXIT 0) |
| failure (the bug) | same reply, schema capped at 40 -> refused with `result.row_height: 52 is above the maximum 40` | the RED run (`logs/test-7-red.log` EXIT 8) |
| control / no deletion | a row height the grid can never produce (65) is still refused | assertion 4 of the same slot; passes only while the bound exists |
| reconfiguration | non-accessible rows keep their own 40 px ceiling | `NoteGridTest` `setRowHeight(64) -> 40` (`tests/src/gui/NoteGridTest.cpp:160-161`), rerun in the family (`logs/test-9-family.log` EXIT 0) |
| empty / exhaustion | no rows, no clip: the reply is still schema-valid (`rows: 0`, ...) | the click path leaves a one-note clip; `ControlNoteEditor` drives the empty and edge cases over the socket and passed (`logs/test-9-family.log`) |
| audio thread | not applicable: a schema table entry in a GUI command handler, no engine, render or play path | diff is one line of schema plus a comment |
| platforms | Qt 5.15 / MSVC: no new API - `integerProperty`, `QJsonObject`, `QTemporaryDir`; the test sets no POSIX path, no clock | -

## Registration

- `tests/src/gui/NoteEditorAccessibleSchemaTest.cpp` is a new file: registered in `tests/all-sources.txt`
  (whole-tree manifest) and, as a test target, in `tests/CMakeLists.txt`.
- The two inherited manifest files I changed are declared in `tests/upstream-modifications.txt` with their
  reasons (`tests/CMakeLists.txt`, `tests/all-sources.txt`); the two are the last lines of that file.
- `src/gui/ControlCommandsNoteEditor.cpp` is already a fork source in `tests/fork-sources.txt`; no entry
  changed. Gate `fork-sources` and `all-sources-reproduce` pass (`logs/gates-4.log` EXIT 0).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT 0, rebuild EXIT 0 (`logs/build-6c-red.log`), `ctest -R
  NoteEditorAccessibleSchemaTest` **EXIT 8** (`logs/test-7-red.log`, `'reply.ok' returned FALSE ... 52 is above
  the maximum 40`). Restored: `git apply logs/fix.patch` EXIT 0, rebuild EXIT 0 (`logs/build-7-green.log`),
  same ctest **EXIT 0** (`logs/test-8-green.log`). The 12-test family also passes (`logs/test-9-family.log`
  EXIT 0) and so does `ControlCommandsSnapshot` (`logs/test-10-snapshot.log` EXIT 0).
- **The test is deterministic.** It uses no wall clock, sleep or event-loop wait: the inputs are the
  executable's own accessible-mode startup (`ConfigManager` before `guitest::startGui`), one synchronous
  `QPushButton::click()`, and `QCoreApplication::processEvents()` after the window is exposed; the oracle is
  the reply object against the declared schema, and the free variable is read from the product
  (`describe()`'s `row_height`), never asserted to a hard-coded 52 (`>= targetSize() + targetSpacing(0)`).
- **The fix is at the cause and complete: every caller and sibling checked.** The producer's range is
  `[6, 64]` (`include/NoteGrid.h:75-81`, `src/gui/noteeditor/NoteGrid.cpp:83-88`); the schema now states the
  same range, so it cannot refuse any value the grid can report and still refuses anything above it. The
  sibling paths were read: `window.get_state` declares the same object as `objectProperty()`
  (`src/gui/ControlCommandsWindow.cpp:241-245`) so it was never bounded; no other command names
  `row_height`; the step grid answers `rows` of keys, not a row height. `window.note_editor_set` has one
  handler (`noteEditorSet`, `ControlCommandsNoteEditor.cpp:144-168`) and one registration site (same file,
  `registerNoteEditorWindowCommands`), both unchanged besides the bound. The `window` group's 49 sibling
  commands gain nothing from this change and none of them reads `row_height` (checked against
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`).
- **No collateral damage.** No command id, argument schema, description, reversibility class, undo step,
  save format, engine or model changed - the diff is the one result-schema bound plus a comment. Old
  projects, saved data and every other reply are byte-identical; nothing now accepts a row height the grid
  cannot produce (65 is still refused, held by the test), and standard mode's 40 px ceiling is unchanged
  (`NoteGridTest` still asserts it and passed). The committed command snapshot
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json`) is a captured artifact of the surface and
  is not regenerated here on purpose: its id set is unchanged (the `ControlCommandsSnapshot` ctest passes,
  `logs/test-10-snapshot.log` EXIT 0), and a live regeneration this session would have rewritten
  provenance to this worktree and 13 unrelated commands' records captured from other lanes' work (I
  captured one to `logs/commands_snapshot.new.json` and compared: `comp.select_group`,
  `control.history_jump` and the eleven `vca.*` entries differ for reasons outside this fix). The one stale
  field there is documentation the bridge never validates (it validates arguments, not results) and the
  next scheduled capture refreshes it.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict.
- **Audio thread, undo and commands:** nothing added runs on the audio thread - a schema table entry in a
  GUI command's registration and a GUI test. No allocation, lock, wait, I/O or signal on any render path;
  no undo step created or coalesced (`window.note_editor_set` stays `not_mutating`); no command added, so
  the ControlCommandsSnapshot canary does not move (`logs/test-10-snapshot.log`).
- **Qt 5.15 / MSVC:** `integerProperty(6, 64)` and `QTemporaryDir`/`QDir`/`QFileInfo` exist in both; the test
  uses no Qt-6-only API, no POSIX absolute path, no `windows.h` name.
- **Working tree:** committed with the fix; `git status --porcelain` is empty after the commit (`build/`,
  `docs/qwen-fixes-2026-10`'s neighbours and the run's log folder are unchanged/ignored as before).

## Other findings (not changed here)

- In accessible mode the Inspector's "Edit notes" button is drawn clipped by the panel's width (visible in
  the capture above, the button's bottom edge cut). That is the gui-1129 Inspector sizing finding, not this
  one; nothing here touches it.

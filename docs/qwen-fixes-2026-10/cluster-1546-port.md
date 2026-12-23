FALSE-POSITIVE

# Cluster 1546-port - "Used-key folding prevents drawing new pitches" is folding working as documented

Port of `bugs/qwen-1546` commit `8dd0537b19` ("test(notes, cluster 1546): FALSE-POSITIVE - the Used fold hides unused pitches by design") onto this branch (`HEAD` at start: `5c7b1d510f`). The verdict is unchanged on this branch: the Used fold shows only the keys the clip plays, no note-editor gesture can name a pitch that has no row, the fold is a toggle back to every key, and every path that writes a note gains its row in the same pass. No product code changed; the two pinning tests and this report are committed.

## Evidence (all read on this branch this session)

**1. The contract and its implementation.**

- `docs/NOTE-EDITOR.md:185-190`: "**Fold to scale:** shows only those keys. **Fold to used keys:** shows only the keys the clip plays. Folding hides rows, never notes. A fold with nothing to show, such as no scale set or an empty clip, shows every key instead and is reported as no fold ... ask again once there is something to show. A drag in a folded view moves by visible rows, so a move stays in the scale."
- `include/NoteGrid.h:45-53`: the enum's own contract - folding hides rows, never notes; `Used` is the keys the clip has notes on.
- `src/gui/noteeditor/NoteEditor.cpp:213-223` (`setClip`): connects `MidiClip::dataChanged` to `NoteEditor::refresh`, so every note command and every piano-roll edit re-reads the clip. `:257-281` (`refresh`): collects every note's key into `used` and hands it to `m_state.grid.setUsedKeys(used)`.
- `src/gui/noteeditor/NoteGrid.cpp:126-134` (`setUsedKeys`): fills `m_used` and rebuilds the rows when the fold is `Used` or `Drums`; `:181-192` (`shows`) returns `m_used[k]` for `Used`; `:194-215` (`rebuildRows`): an empty fold falls back to every key and reports `None` (cluster new-p23-192).

**2. No gesture in the editor names a pitch outside the rows.**

- `src/gui/noteeditor/NoteCanvasInput.cpp:311-315` (`drawKey`): `m_state.grid.keyAtY(m_currentPos.y())`, falling back to the press row; `:176-178` (press): `m_pressKey = m_state.grid.keyAtY(event->pos().y())`; `:259-269` (`pressOnEmpty`): the Draw tool only starts a draw when `m_pressKey >= 0`. `NoteGrid::keyAtY` (`src/gui/noteeditor/NoteGrid.cpp:222-227`) maps y to `m_rows[..]` - only a row of the current fold - or `-1` outside them.
- `src/gui/noteeditor/NoteEditorParts.cpp:136-150`: the key column's press is `m_state.grid.keyAtY(...)`, so it can only audition a shown key.
- There is no hit test, menu entry, dialog, command argument or shortcut in the note editor that names a pitch independently of the rows. Thus "that pitch has no row to hit" describes no user action: the pointer can only land on a row, and while the fold is `Used` every row is a used key.

**3. "Provide a way to add an unused pitch" already exists, and the fold follows it.**

- The fold is a toggle. `src/gui/noteeditor/NoteEditorToolbar.cpp:278-303`: the three folds are one `QActionGroup` with `ExclusiveOptional` (`:282`), and the handler calls `setFold(None)` when nothing is checked (`:297-300`). A second click on "Fold to used keys" shows all 128 rows again - pinned by `NoteEditorTest::theUsedFoldButtonShowsEveryKeyAgain` (2 rows, then 128 rows).
- Any command that writes a note at a new pitch gains its row in the same pass: `NoteEditorTest::theUsedFoldFollowsANoteAtANewPitch` folds through the real toolbar button (2 rows for the clip's C5/E5), verifies key 61 has no row, runs `note.add` at key 61, then reads `rowOfKey(61) >= 0`, 3 rows, and `NoteCanvas::noteAt` hitting the new note at that row. The row update is synchronous: `note.add` -> `MidiClip::dataChanged` -> `NoteEditor::refresh` -> `NoteGrid::setUsedKeys`.
- Step input takes the pitch from a MIDI key or from a computer key, never from the grid (`src/gui/noteeditor/NoteStepInput.cpp:25-33`, `:246-258`), and writes `note.step_input`; Record does the same from the played key. Both are available with the fold on.
- An empty clip shows every key (`NoteGrid.cpp:204-213`), so a fold never blocks the first pitch of a clip.

## Test matrix (as required before editing)

| Path | What it covers | Where |
|---|---|---|
| normal | Used fold over the two-note clip: 2 rows, the clip's two pitches | `NoteEditorTest::theUsedFoldFollowsANoteAtANewPitch` (first 4 assertions) |
| failure / "draw a new pitch" | a pitch the clip does not play has no row; then `note.add` at key 61 gains its row and the canvas hits the note on it | same slot, rest |
| exhaustion | every pitch folded away (empty clip) still shows all 128 keys | `NoteGrid.cpp:204-213` fallback, existing `NoteGridTest::foldingToUsedKeysShowsOnlyThose` |
| reconfiguration | fold off again = all 128 rows, through the real toolbar button | `NoteEditorTest::theUsedFoldButtonShowsEveryKeyAgain` |
| audio thread | the fold is GUI state; notes are written by registered commands on the GUI thread; no render/process/mixer code touched | `docs/NOTE-EDITOR.md` §3a, `NoteStepInput.cpp:35-40` |
| platform | no new product API; added test lines use `QTest::mouseClick` and `ControlRegistry::invoke`, already used in this file; Qt 5.15/MSVC safe | gates ran green, below |

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/1546-port.r2/logs)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build test target | `cmake --build build --target NoteEditorTest -- -j4` | 0 | `build-1.log` |
| ctest NoteEditorTest | `cd build/tests && ctest -R '^NoteEditorTest$' --output-on-failure` | 0 (1/1 passed) | `test-1-noteeditor.log` |
| direct pinned slots | `cd build/tests && ./NoteEditorTest theUsedFoldFollowsANoteAtANewPitch theUsedFoldButtonShowsEveryKeyAgain` | 0 (`Totals: 4 passed, 0 failed, 0 skipped`) | `test-2-pinning.log` |
| build sibling target | `cmake --build build --target NoteGridTest -- -j4` | 0 | `build-2-notegrid.log` |
| ctest family | `cd build/tests && ctest -R '^(NoteGridTest\|NoteEditorTest)$' --output-on-failure` | 0 (2/2 passed) | `test-3-family.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1546-port` | 0 (`RESULT: PASS`, 8 PASS) | `gates-1.log` |

Files changed: `tests/src/gui/NoteEditorTest.cpp` (the two ported pinning slots plus the `clickUsedFold()` helper) and this report. `tests/src/gui/NoteEditorTest.cpp` is already registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`; no new file was added.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable: the verdict is FALSE-POSITIVE and no product code was changed, so there is no product patch to reverse (procedure step 4b does not apply). The two added slots are characterisation/pinning tests that pass on the unmodified product code - `test-1-noteeditor.log` EXIT=0, `test-2-pinning.log` EXIT=0 - which is exactly what a FALSE-POSITIVE verdict claims.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** No sleep, timer, `qWait` or thread: `clickUsedFold()` drives the real toolbar `ShellButton` with `QTest::mouseClick` (delivered synchronously; the action's `toggled` runs `setFold` inside the call), `note.add` runs synchronously through `ControlRegistry::invoke`, and the clip's `dataChanged` reaches `refresh()` synchronously. Coordinates come from the live `NoteGrid` (`point()` / `yOfKey`). The only event-loop uses are the shared fixture's existing `qWaitForWindowExposed` and `QCoreApplication::processEvents()` for the header's reflow after `resize(1600, 800)`, the same pattern as the existing fold tests in this file.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** Nothing was changed in product code. For the record, the rows have one producer (`NoteEditor::refresh` -> `NoteGrid::setUsedKeys`) and one consumer (`rebuildRows`); the siblings behave the same way: `setNamedKeys` (Drums) and `setScaleMask` (Scale) rebuild only their own fold and are re-read from the clip; all three fall back to every key when they would show nothing. The fold controls' single handler path (`NoteEditorToolbar.cpp:292-302`) and `NoteEditor::setFold` (`NoteEditor.cpp:315-326`) stay consistent with the shown fold.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.** No product code, save format, project field, command schema or limit was changed; the diff is two test slots, one test helper and this report. No old project or saved data is affected.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `docs/NOTE-EDITOR.md:185-190` (the contract), `include/NoteGrid.h:45-53`, `src/gui/noteeditor/NoteGrid.cpp:126-134,181-215`, `src/gui/noteeditor/NoteCanvasInput.cpp:176-178,259-269,311-315`, `src/gui/noteeditor/NoteEditorParts.cpp:136-150`, `src/gui/noteeditor/NoteEditor.cpp:213-223,257-281`, `src/gui/noteeditor/NoteEditorToolbar.cpp:278-303`, `src/gui/noteeditor/NoteStepInput.cpp:25-33,246-258`.
- **Realtime, undo and commands.** No product code changed; the tests run GUI/control-thread paths only (the fold is view state and writes no journal entry; `note.add` is the existing registered command and its undo behaviour is untouched). No command was added or changed, so the `ControlCommandsSnapshot` canary is unchanged.

## Other findings

- `include/NoteGrid.h:51`'s parenthetical "only the keys the clip has notes on (plus the ones being drawn)" invites this same finding from a code-only patrol, because nothing can be "being drawn" outside the rows. A one-line rewording by the owner ("only the keys the clip has notes on") would remove the ambiguity; it was not changed here, since editing a contract comment to match a verdict is not evidence.
- `NoteGrid::setFold` (`src/gui/noteeditor/NoteGrid.cpp:157-168`) clamps the centre row with `std::clamp(..., 0, rowCount() - 1)`, which would be undefined for an empty row list. `rebuildRows` never leaves the list empty (the fallback above), and `shows` is only called from `rebuildRows` over keys 0..127, so the case is unreachable from the class's own invariant; noted, not changed.

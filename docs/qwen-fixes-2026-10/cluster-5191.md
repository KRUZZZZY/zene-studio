FIXED

5191: FIXED

## Evidence

Verdict REAL (scout verified in this session). Before the fix `notelanes::writeFor()` at `src/gui/noteeditor/NoteLanes.cpp:124-129` (pre-fix) mapped Timbre/Pressure/Pitch to the single-note `note.expression_set`, and `NoteLaneView::commit()` at `src/gui/noteeditor/NoteEditorParts.cpp:408-417` batched only `note.edit` writes, running each `note.expression_set` separately - one journal checkpoint (one undo step) per note. `note.edit` already carried the MPE fields: `src/core/ControlCommandsNoteEdit.cpp:89-91` (kFields timbre/pressure/pitch), `:322-324` (applyFlModel calls setMpeTimbre/setMpePressure/setMpePitchCents), `:451` (one `addJournalCheckPoint()` for the whole edits batch). The keyboard lane already proved the intended contract: `src/gui/noteeditor/NoteLaneKeys.cpp:169-203` batches every lane including MPE axes into one `note.edit` ("One key press is one undo step").

Fix (smallest, at the cause): `src/gui/noteeditor/NoteLanes.cpp:124-126` now returns `noteEdit(args, noteId, "timbre"/"pressure"/"pitch", v)` for the three MPE lanes like the other six lanes, so `commit()`'s existing batching (`NoteEditorParts.cpp:408-417`, unchanged) collects the whole stroke into one `note.edit` run = one undo step. Fallback return at `NoteLanes.cpp:128` satisfies `-Werror=return-type` (first GREEN build failed on that, log 004). Stale docs updated: `include/NoteLanes.h:49-51` (MPE lanes now note.edit) and `include/NoteEditorParts.h:111-115` (no longer claims note.edit lacks the MPE axes).

Siblings checked: `src/gui/noteeditor/ItemListNoteSources.cpp:140-141` uses `writeFor()` for one row - now a one-element `note.edit`, still one step, works via `run(write.command, write.args)`. `src/gui/noteeditor/NoteLaneKeys.cpp:169-206` already batched, unchanged and now consistent. The public socket command `note.expression_set` (`src/core/ControlCommandsNoteExpression.cpp:364`, registered, single-note) is untouched for external clients; `ControlNoteExpressionCommandsTest` passes unchanged.

## Regression tests

New in `tests/src/gui/NoteEditorTest.cpp` next to `theVelocityLaneDrawsAndIsOneUndo`: `theTimbreLaneDrawsAndIsOneUndo`, `thePressureLaneDrawsAndIsOneUndo`, `thePitchLaneDrawsAndIsOneUndo`. Each drives the real `NoteLaneView` with `QTest::mousePress`/`mouseMove`/`mouseRelease` across the two fixture notes (ticks 0 and 192) at y=2, asserts both notes' MPE value is >100, then one `control.undo` and asserts both are back to 0. `tests/src/gui/NoteGridTest.cpp` `eachLaneWritesThroughOneCommand` updated: timbre/pressure/pitch now expect `note.edit` with `edits[0].timbre/.pressure/.pitch`.

RED (test added, no product change): build `cmake --build build --target NoteEditorTest -j4` EXIT=0 (log 002); `ctest -R NoteEditorTest --output-on-failure` run from `build/tests` EXIT=8 (log 003) - all three new tests FAIL deterministically: after one undo the first note still had timbre 124 / pressure 124 / pitch 192.

GREEN (with fix): build `cmake --build build --target zene NoteEditorTest NoteGridTest -j4` EXIT=0 (log 005, after log 004's return-type error at EXIT=2 was fixed); `ctest -R 'NoteEditorTest|NoteGridTest' --output-on-failure` from `build/tests` EXIT=0 (log 006).

Reversal proof (procedure 4b): `git diff -- src/gui/noteeditor/NoteLanes.cpp include/NoteLanes.h include/NoteEditorParts.h > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0 (log 007); rebuild NoteEditorTest EXIT=0 (log 008); `ctest -R NoteEditorTest` EXIT=8 (log 009, fails without the fix); `git apply logs/fix.patch` EXIT=0 (log 010); rebuild zene+tests EXIT=0 (log 011); `ctest -R 'NoteEditorTest|NoteGridTest'` EXIT=0 (log 012, passes with it).

Final family run: build EXIT=0 (log 019); `ctest -R 'NoteEditorTest|NoteGridTest|CanvasKeyboardTest|ControlNoteExpressionCommandsTest' --output-on-failure` from `build/tests` EXIT=0, 4/4 passed (log 020). CanvasKeyboardTest proves the keyboard MPE path still one-step; ControlNoteExpressionCommandsTest proves the public `note.expression_set` command is intact.

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, RESULT: PASS (all 8 rows PASS, log 021).

GUI harness / screenshot: the QtTest test drives the real `NoteLaneView` widget with mouse events. A temporary evidence grab (added, captured, then removed before commit - final test code is the pure regression test) ran `ZENE_EVIDENCE_PNG=/home/kruzzzzy/.config/kads/zene/state/runs/5191.r1/logs/screenshot-timbre-stroke.png ./NoteEditorTest theTimbreLaneDrawsAndIsOneUndo` from `build/tests` EXIT=0 (log 017). The image shows the note editor with the "Timbre" lane selected and readout "E5: 124 (pointer at 124)" after the stroke, i.e. the state the fix writes; sha256 2f2d0f8c7ed234a17ee33c36bdf662c5d2be6350aec723c0751105a5e212a29e. The repo control driver `python3 tests/control-note-editor.py build/zene <logdir>` EXIT=1 (log 018) for an unrelated pre-existing reason - "a real instrument is available for the conversion (devices=[])" in this build environment; its "the timbre lane's command writes per-note expression" and "the Edit view renders with the note editor in the centre" checks both passed (`logs/note-editor-edit-view.png`, sha256 095bc9c120d0943432279a34376e133687fb594dfc9da561cd8d4daa2f77af54). Not claimed as a pass.

## Self-check

- Regression test FAILS without the fix and PASSES with it: RED EXIT=8 (logs 003, 009 - first note unchanged after one undo: timbre 124, pressure 124, pitch 192), GREEN EXIT=0 (logs 006, 012, 020). Reversal via `git apply -R`/`git apply` of `logs/fix.patch` as recorded above.
- Deterministic: no sleeps, wall-clock or races. QTest mousePress/Move/Release on the real widget at fixed coordinates (ticks via `grid.xOfTick(0/192)`, y=2), then explicit `control.undo`. `note.expression_set` has no coalescing target, so the pre-fix failure is structural, not timing.
- Fix at the cause and complete: rerouted all three MPE lanes in the single `writeFor()` switch; checked every caller (`NoteEditorParts.cpp:405` commit batching, `ItemListNoteSources.cpp:140` single-row) and the keyboard sibling (`NoteLaneKeys.cpp:169-203`, already one batched note.edit, now consistent). Updated `NoteGridTest` expectations and the stale header docs. No new command added; `note.expression_set` untouched.
- No collateral damage: both paths end in the same Note setters (`ControlCommandsNoteEdit.cpp:322-324` vs expression_set), so saved `mpe*` attributes are identical and old projects load unchanged. No limit/check added. A stroke over notes already at the drawn value hits note.edit's existing no-change guard (`ControlCommandsNoteEdit.cpp:442-446`) and records no step - correct, and unchanged for the other lanes.
- Realtime/undo: no audio-thread, render, Song/Undo/Transport code touched - GUI commit mapping only (`writeFor` ran on mouse release). Undo is now one honest step (one note.edit checkpoint, `ControlCommandsNoteEdit.cpp:451`) instead of one per note, matching the velocity lane and the keyboard lane. No new control command, so no snapshot/canary move.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable - verdict is FIXED/REAL, proven by the RED failure above.
- Portability: no Qt-6-only API, no new includes/APIs; the fallback return uses existing helpers. CCN/file-length gates PASS (log 021).

## Other findings

- `tests/control-note-editor.py` conversion checks fail in this environment with `devices=[]` (no loadable instrument in this build invocation) - pre-existing/environmental, unrelated to this change; recorded in log 018.

FIXED

# Cluster new-p14-175-port: Beat-clip step actions have no pre-edit checkpoint

## Verdict: REAL

`MidiClipView` connects the three beat-clip context-menu entries straight to the clip's slots
(`src/gui/clips/MidiClipView.cpp:358-363`: `SLOT(addSteps())`, `SLOT(removeSteps())`,
`SLOT(cloneSteps())`), and the Pattern Editor toolbar calls the same slots per instrument track
(`src/gui/editors/PatternEditor.cpp:96-110`, `:300-320`). Before this fix `MidiClip::addSteps`,
`cloneSteps` and `removeSteps` changed `m_steps` and the notes with no
`addJournalCheckPoint()`, so Undo had nothing to restore (RED runs below: `undoDepth()` 0 after
each slot). The sibling note edits (`clear()` at `src/tracks/MidiClip.cpp:698-703`) checkpoint
before editing.

## Fix (ported manually onto the current train tip)

- `src/tracks/MidiClip.cpp`: added `#include "UndoStepScope.h"`; defined file-local RAII
  `StepActionUndo` in its own anonymous namespace right after the target's preserved
  `MidiClip::nextPlaybackSerial()` (`:49-71`) - away from the target's later anonymous namespace
  holding `repeatControllerCurves` (`:716-789`). `StepActionUndo` checkpoints the clip and its
  `UndoStepScope` member folds every later checkpoint the action pushes (including a linked
  clip's peer mirror checkpoint) into one step, named by serial and held against eviction.
  Wired into `addSteps()` (`:708-714`), `cloneSteps()` before the notes/curve mutations
  (`:791-814`, preserving `repeatControllerCurves(this, secondHalfStart(oldLength))` at `:811`)
  and `removeSteps()` only inside `if (n < m_steps)` (`:819-828`, so a one-bar clip leaves no
  empty step).
- `include/UndoStepScope.h` (new): RAII scope using
  `ProjectJournal::topStepSerial()`, `holdEvictionAfter()`, `mergeCheckpointsSince()` and
  `releaseEvictionHold()` (`include/ProjectJournal.h:196-227`; the same mechanism as the control
  registry's `EvictionHold`, `src/core/ControlRegistry.cpp:423-440`). See `include/ProjectJournal.h:196`
  for the hold declarations. No journal code changed.
- `src/gui/editors/PatternEditor.cpp`: added `#include "UndoStepScope.h"` and one
  `UndoStepScope gesture` in `removeSteps()` (`:96-98`) and `makeSteps()` (`:300-303`), so one
  toolbar click across every instrument track is one Ctrl+Z.
- No header declaration changed, no serialisation/saved-data change, no new control command,
  nothing added on the audio thread (UI-thread slots and journal calls only).

## Regression tests

- `tests/src/core/MidiClipStepUndoTest.cpp`: drives `addSteps`, `cloneSteps`, `removeSteps`
  directly (as the context menu does): one undo step and restoration, remove at one bar leaves
  no step, linked clone one step for both clips, plus a full history (cap 3), cap of 1 and
  1-byte budget so the hold/merge cannot split or drop the gesture.
- `tests/src/gui/PatternEditorStepUndoTest.cpp`: drives the real `PatternEditor` toolbar slots
  (`m_editor->addSteps/cloneSteps/removeSteps`) over two instrument tracks: one undo step and
  one undo restores both tracks, remove with nothing to shrink leaves no step, cap of 1 still
  one step. The test also writes the Pattern Editor window screenshots when
  `ZENE_STEP_UNDO_SHOTS` is set.
- Registered in `tests/CMakeLists.txt` (`:1182-1183`, `:1729-1730`, offscreen properties
  `:5180` and `:5186`), `tests/all-sources.txt` (three sorted entries),
  `tests/fork-sources.txt` (both tests, header and this report) and
  `tests/upstream-modifications.txt` (the two product files and registration files).

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-175-port.r3/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED regen | `cmake --build build --target rebuild_cache` | `build-2-regen.log` | 0 |
| RED build (tests only, no product fix) | `cmake --build build --target MidiClipStepUndoTest PatternEditorStepUndoTest -j4` | `build-3-red.log` | 0 |
| RED core | `cd build/tests && ctest -R '^MidiClipStepUndoTest$' --output-on-failure` | `test-1-red-core.log` | 8 (3 passed, 7 failed) |
| RED GUI | `cd build/tests && ctest -R '^PatternEditorStepUndoTest$' --output-on-failure` | `test-1-red-gui.log` | 8 (3 passed, 4 failed) |
| GREEN build | `cmake --build build --target zene MidiClipStepUndoTest PatternEditorStepUndoTest -j4` | `build-4-green.log` | 0 |
| GREEN core | `cd build/tests && ctest -R '^MidiClipStepUndoTest$' --output-on-failure` | `test-2-green-core.log` | 0 (1/1) |
| GREEN GUI | `cd build/tests && ctest -R '^PatternEditorStepUndoTest$' --output-on-failure` | `test-2-green-gui.log` | 0 (1/1) |
| family build | `cmake --build build --target MidiClipLinkedNoteToolsUndoTest MidiClipControllersLoadTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest MidiClipStepMenuTest -j4` | `build-5-family.log` | 0 |
| family core | `cd build/tests && ctest -R '^MidiClip' --output-on-failure` | `test-4-family-core.log` | 0 (6/6) |
| family GUI | `cd build/tests && ZENE_STEP_UNDO_SHOTS=<logs>/shots ctest -R 'PatternEditor' --output-on-failure` | `test-3-family-gui.log` | 0 (1/1) |
| 4b patch | `git diff -- src/tracks/MidiClip.cpp src/gui/editors/PatternEditor.cpp > <logs>/fix.patch` | `fix.patch` | 0 |
| 4b revert | `git apply -R <logs>/fix.patch` | | 0 |
| 4b RED build | `cmake --build build --target MidiClipStepUndoTest PatternEditorStepUndoTest -j4` | `build-6-red.log` | 0 |
| 4b RED core | `cd build/tests && ctest -R '^MidiClipStepUndoTest$' --output-on-failure` | `test-5-red-core.log` | 8 (3 passed, 7 failed) |
| 4b RED GUI | `cd build/tests && ctest -R '^PatternEditorStepUndoTest$' --output-on-failure` | `test-5-red-gui.log` | 8 (3 passed, 4 failed) |
| 4b re-apply | `git apply <logs>/fix.patch` | | 0 |
| 4b GREEN build | `cmake --build build --target zene MidiClipStepUndoTest PatternEditorStepUndoTest -j4` | `build-7-green.log` | 0 |
| 4b GREEN core | `cd build/tests && ctest -R '^MidiClipStepUndoTest$' --output-on-failure` | `test-6-green-core.log` | 0 (1/1) |
| 4b GREEN GUI + shots | `cd build/tests && ZENE_STEP_UNDO_SHOTS=<logs>/shots ctest -R '^PatternEditorStepUndoTest$' --output-on-failure` | `test-6-green-gui.log` | 0 (1/1) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2.log` | 0 (all PASS; RESULT: PASS) |

Note: the first build with no product fix, `build-1-red.log`, exited 2 because the new CMake test
targets had not been regenerated yet ("No rule to make target 'MidiClipStepUndoTest'"); after
`rebuild_cache` (`build-2-regen.log`, EXIT 0) the RED build and runs above failed on the missing
undo steps, not on build errors. The first unbuilt family run (`test-3-family-core.log`, EXIT 8)
only reported sibling executables "Not Run"; after `build-5-family.log` the same family run
(`test-4-family-core.log`) passed 6/6.

RED failures (fix reverted): core `addSteps` `:131`, `cloneSteps` `:152`, `removeSteps` `:172`
(`undoDepth()` 0 vs 1), linked clone `:209`/`:233`/`:256`/`:280` (undo restores neither/both or
depth 3 vs 2); GUI `:129`, `:149`, `:175`, `:200` (`undoDepth()` 0 vs 1).

Screenshots from `PatternEditorStepUndoTest` (EXIT 0, written by the test's `QWidget::grab`
when `ZENE_STEP_UNDO_SHOTS=<logs>/shots`; the test drives `m_editor->addSteps()` then
`journal()->undo()`):
- `<logs>/shots/pattern-editor-after-add-steps.png`
  (`sha256 3961bf8a0323addee724baf462bd2bc68fd006a91ffb1c4beab6adf86b5652f4`): both instrument
  track rows extended after one Add steps click.
- `<logs>/shots/pattern-editor-after-one-undo.png`
  (`sha256 314d90b7ee5106aad7ebd25a355d2e8d1453044f969b2b71dd70c9ac18a249b3`): both rows
  restored to one bar after one undo.

## Self-check

- **Test fails with the product change reverted and passes with it.** RED: `test-5-red-core.log`
  EXIT 8 (7 failed), `test-5-red-gui.log` EXIT 8 (4 failed) after `git apply -R fix.patch`;
  GREEN: `test-6-green-core.log` EXIT 0 (1/1), `test-6-green-gui.log` EXIT 0 (1/1) after
  re-applying `fix.patch`. Pre-fix RED before first application also failed the same assertions
  (`test-1-red-core.log` EXIT 8, `test-1-red-gui.log` EXIT 8).
- **Deterministic.** No wall-clock timing, sleeps or races; the tests call the slots
  synchronously and use the journal's own setters (`setMaxUndoStates`, `setMaxUndoBytes`),
  `clearJournal()` and a pre-filled history seam (`fillHistory`), with RAII guards restoring
  limits. No timers or threads.
- **Fix at the cause and complete.** Every caller of the three slots was checked:
  `MidiClipView.cpp:358-363` (context menu, core test) and `PatternEditor.cpp:96-110`/`:300-320`
  (toolbar, GUI test) both checkpoint; linked-clip mirror checkpoints are folded into the same
  step; `removeSteps` at one bar leaves no step; cap/full-history/byte-budget eviction cases
  covered. `MidiClip::clear()` and sibling note edits already checkpoint.
- **No collateral damage.** No serialisation or load path changed; old projects/saved data are
  unchanged. No limit or refusal check added. Journal bounds still apply after the hold
  releases; the tests verify one-step behavior under cap 1 and a 1-byte budget. No new control
  command; nothing on the audio thread (UI-thread slots only).
- **Verdict evidence:** REAL; source call path at `MidiClipView.cpp:358-363` and fixed slots at
  `src/tracks/MidiClip.cpp:708-714`, `:791-814`, `:819-828`; `PatternEditor.cpp:96-110`,
  `:300-320`.

## Other findings

- With a full history (cap 3), the two pushes of a linked gesture each evict the oldest older
  step before the merge (result depth 2, one older step plus the gesture's one), matching the
  control registry's held-eviction behaviour; the gesture itself is never split or lost and one
  undo restores both clips.

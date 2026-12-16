FIXED

Cluster new-p12-153: Quantising through the Note methods does not preserve the prior timing.

## Verdict evidence (REAL, confirmed in-tree)

- Contract: `include/Note.h:202-210` - "The timing the note had before its first quantise, kept until it is restored or frozen"; `rememberTiming()` is first-wins (`src/core/Note.cpp:306`), `restoreTiming()` returns false when nothing was kept (`src/core/Note.cpp:311-313`).
- Bug: `Note::quantizeLength()` (`src/core/Note.cpp:541`, pre-fix) and `Note::quantizePos()` (`src/core/Note.cpp:557`, pre-fix) mutated length/pos with no `rememberTiming()` call. RED test below proves a note quantised only through these methods had `hasUnquantisedTiming() == false` and `restoreTiming() == false`.
- Broken caller 1: `PianoRoll::quantizeNotes()` (`src/gui/editors/PianoRoll.cpp:5213-5223`) copies each note, calls `copy.quantizePos(quantization())` / `copy.quantizeLength(quantization())`, then `addNote(copy, false)` - no `rememberTiming()` anywhere between. (Note: `MidiClip::addNote` clones the note (`src/tracks/MidiClip.cpp:203`), so the kept pair - copied by the clone/`Note copy(*n)` - survives into the clip; verified by reading the copy paths.)
- Broken caller 2: live-recording auto-quantise (`src/gui/editors/PianoRoll.cpp:4656-4660`) calls `n1.quantizeLength()` then `n1.quantizePos()` on a fresh note, also with no remember. The central fix makes these notes restorable and persist `qpos`/`qlen` - optional attributes an older build ignores (`loadUnquantisedTiming` reads them optionally, `src/core/Note.cpp` save at two-int store only when kept) - so saved-project compatibility is preserved.
- Caller 3 (also fixed by the central change): `MidiClip::addNote(..., _quant_pos=true)` (`src/tracks/MidiClip.cpp:206-209`) quantises the clone; a moved note now keeps its timing. All other `addNote` callers pass `_quant_pos=false`.
- Correct-pattern siblings (unchanged): `NoteTransform::quantizePositions` (`src/core/NoteTransform.cpp:279-284`) and `quantizeNotes` (`src/core/NoteTransform.cpp:357-361`) already `rememberTiming()` before `setPos` only when the value moves; `rememberTiming()` first-wins makes the new central remember harmless there. `ControlCommandsGrooveEdit.cpp:340` already remembers before `setPos`.
- Consumer: `note.restore_timing` (`src/core/ControlCommandsNoteShape.cpp:242-261`) skips notes without `hasUnquantisedTiming()`, so PianoRoll-quantised notes silently reported `restored: 0` before this fix.

## Fix

`src/core/Note.cpp` only (no header change, no new control command):

- `quantizeLength()` (`src/core/Note.cpp:541-562`): compute the final snapped length first - including the existing zero-to-one-grid fallback - and only when it differs from the current length call `rememberTiming()` once, then `setLength()`.
- `quantizePos()` (`src/core/Note.cpp:567-581`): same - compute `quantized(pos(), qGrid)`, remember only on an actual change, then `setPos()`.

Remembering unconditionally was rejected deliberately: it would mark already-on-grid notes as quantised and make `saveState` write `qpos`/`qlen` (`src/core/Note.cpp:615-619`) on notes that never moved, breaking the plain-note byte-identical expectation asserted at `tests/src/core/NoteEditingCommandsTest.cpp:314-317`. The no-move semantic is pinned by the new `quantizeThroughNoteMethodsKeepsTimingOnlyWhenItMoves` test (on-grid note, grid-1 on 16777217, and non-positive grids all keep `hasUnquantisedTiming() == false`).

No realtime concern: both methods are plain editing-thread setters; the added work is one comparison and, on an actual move, two int stores via `rememberTiming()` - nothing allocates, locks, logs or waits. No undo shape changes; no control command added.

## Regression tests (`tests/src/core/NoteTransformTest.cpp`, existing target at `tests/CMakeLists.txt:729`)

Deterministic, no sleeps/threads:

- `quantizeThroughNoteMethodsKeepsTimingToRestore()` - `Note(TimePos(29), TimePos(5), 60)`, `quantizePos(24)` -> pos 0, `quantizeLength(24)` -> len 24, then `hasUnquantisedTiming()` true and `restoreTiming()` puts back pos 5 / len 29. Also covers the zero-length fallback (length 0 quantised on grid 24 becomes 24 and restores to 0).
- `quantizeThroughNoteMethodsKeepsTimingOnlyWhenItMoves()` - on-grid note, grid-1 note past the float mantissa, and non-positive grids create no kept timing and `restoreTiming()` stays false.
- `quantizeThroughNoteMethodsKeepsTheFirstTiming()` - a second quantise (pos then length on different grids) does not overwrite the first kept pair; restore returns the original pos/len.

## Commands and EXIT codes (all logs in the run log folder)

- RED build: `cmake --build build --target NoteTransformTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0.
- RED run: `ctest -R NoteTransformTest --output-on-failure` (from `build/tests`) `> .../logs/test-1.log` -> EXIT=8. Failures: `quantizeThroughNoteMethodsKeepsTimingToRestore()` `'note.hasUnquantisedTiming()' returned FALSE` (NoteTransformTest.cpp:433) and `quantizeThroughNoteMethodsKeepsTheFirstTiming()` `'note.restoreTiming()' returned FALSE` (line 483); the no-move guard test passed. 20 passed, 2 failed.
- GREEN build: same command to `build-2.log` -> EXIT=0; GREEN run to `test-2.log` -> EXIT=0 (100% passed).
- 4b proof: `git diff -- src/core/Note.cpp > .../logs/fix.patch` (44 lines) and `git apply -R .../fix.patch` -> APPLY_REVERT_EXIT=0; rebuilt (`build-3.log`, BUILD_EXIT=0) and reran (`test-3.log`, TEST_EXIT=8 - same two failures, 20 passed/2 failed). `git apply .../fix.patch` -> APPLY_EXIT=0; rebuilt (`build-4.log`, BUILD_EXIT=0) and reran (`test-4.log`, TEST_EXIT=0).
- Broader family: `cmake --build build --target zene -j4` (`build-5.log`) -> BUILD_EXIT=0; `cmake --build build --target NoteEditingCommandsTest NoteToolsTimingTest MidiProbabilityPersistenceTest -j4` (`build-6.log`) -> BUILD_EXIT=0; `ctest -R 'NoteEditingCommandsTest|NoteToolsTimingTest|MidiProbabilityPersistenceTest|NoteTransformTest' --output-on-failure` (`test-5.log`) -> TEST_EXIT=0, 4/4 passed (192, 215, 354, 365) - including the end-to-end `restoreTimingPutsBackTheFirstQuantisesTiming` groove path and the plain-note byte-identical save assertion.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0; all 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length), saved to `feature-check.log`. Registration line for `src/core/Note.cpp` appended in `tests/upstream-modifications.txt` (file ends with newline).

## Self-check

- Tester-suggested test names: DONE (see above; failing without the fix, passing with it - proven by 4b).
- Feature-check table: PASS on all rows (see `feature-check.log`).
- Screenshot/harness: not applicable - no file under `src/gui` was changed (the fix is in `src/core/Note.cpp`; `PianoRoll.cpp` untouched).
- State-sequence (Song/Record/Undo/Transport/Take/AudioEngine files): not applicable - no such file changed.
- TSan: not runnable on this box (per brief); the change adds no shared-state access - two int stores on the editing thread in `rememberTiming()`, same as the existing NoteTransform callers.
- Old projects: unchanged loading; newly-written `qpos`/`qlen` are optional attributes older builds ignore. Plain notes still save byte-identically (no-move guard + `NoteEditingCommandsTest` green).
- Undo: one honest step, no new commands, no canary movement.

## Other findings

None.

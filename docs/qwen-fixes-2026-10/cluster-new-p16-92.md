FALSE-POSITIVE

new-p16-92: FALSE-POSITIVE

The finding says the automation list may display one clip (`currentClip()` via `clip()`) and edit another (`editedClip()`). Those accessors cannot refer to different clips: both return the single member `m_clip`. No product file was changed.

## Evidence

- **Both accessors return the same storage.** `AutomationEditor::currentClip()` returns `m_clip` as a const pointer at `include/AutomationEditor.h:78-81`; `AutomationEditor::editedClip()` returns `m_clip` at `include/AutomationEditor.h:94`. The only difference is constness of the returned pointer, which exists so the item list can pass a mutable clip to `movePoint`. There is no second "current" or "edited" clip member.
- **The member declared once.** `m_clip` is the single `QPointer<AutomationClip>` at `include/AutomationEditor.h:242`. A search for assignments in the editor found only `m_clip = new_clip` in `AutomationEditor::setCurrentClip` at `src/gui/editors/AutomationEditor.cpp:181` and the null assignment in `AutomationEditorWindow::clearCurrentClip` at `src/gui/editors/AutomationEditor.cpp:2308`, immediately followed by `setCurrentClip(nullptr)`. No path stores a different clip for reading than for editing.
- **Reads, watching and editing in the source all resolve to that member at call time.** `clip()` returns `m_editor->currentClip()` at `src/gui/editors/ItemListAutomationSource.cpp:130`; `watchClip()` assigns `m_editor->editedClip()` at `src/gui/editors/ItemListAutomationSource.cpp:150`; `setValue()` calls `automationedit::movePoint(m_editor->editedClip(), ...)` at `src/gui/editors/ItemListAutomationSource.cpp:101`. `rowCount()`, `tickOf()`, `storedAt()` and `origin()` all read through `clip()` (`:72`, `:131-145`), so the displayed tick/value and the edited tick/value are read from the same object in the same synchronous call.
- **Clip switching cannot split the pair.** `AutomationEditor::setCurrentClip` assigns `m_clip = new_clip` at `src/gui/editors/AutomationEditor.cpp:181` and only then emits `currentClipChanged()` at `:190`. The source's handler at `src/gui/editors/ItemListAutomationSource.cpp:58` runs `watchClip()` and emits `changed()` from that signal, i.e. after the single member has already been replaced. There is no interval in which `currentClip()` and `editedClip()` name different clips.
- **Nothing between the read and the edit can swap the clip.** In `setValue()` (`src/gui/editors/ItemListAutomationSource.cpp:88-108`) the only code between reading `tickOf(row)`/`storedAt(row)` and the `movePoint` call is `automationedit::rangeOf(clip(), &range)`, which only reads the model's min/max/step via `controlOf` at `src/gui/editors/AutomationPointEdit.cpp:104-110`. It emits no signal and calls no editor setter. The sibling key path likewise reads and edits `m_clip` directly at `src/gui/editors/AutomationEditorKeys.cpp:156-167`.
- **Existing test drives exactly this path and passes.** `AutomationEditorEditingTest::theItemListEditsTheAutomationPoints` captures `editor->currentClip()` at `tests/src/gui/AutomationEditorEditingTest.cpp:228`, then `source->setValue(1, 0, 72)` at `:230` is asserted on that same clip (`ticksOf(clip) == {0, 72}` at `:231`), and a refused move onto the first point leaves it unchanged at `:234-236`. It passed in both test runs below (`test-1.log` and `test-3.log`).

## Test matrix (written before concluding; no product edit)

| Path | Coverage |
| --- | --- |
| Normal: list displays the open clip and a cell edit moves its point | `theItemListEditsTheAutomationPoints` (existing), PASS |
| Failure: move onto another point | Same existing test, refused and leaves both points, PASS |
| Reconfiguration: switch the open clip | Both accessors read the one `m_clip` assigned at `AutomationEditor.cpp:181` before `currentClipChanged()` at `:190`; source re-watches at `ItemListAutomationSource.cpp:58`. No separate test added: there is no divergent state to drive |
| Exhaustion / no clip | `rowCount()` is 0 for a null clip (`ItemListAutomationSource.cpp:72`) and `setValue` refuses out-of-range rows at `:90` before `movePoint` at `:101`; deletion clearing is covered by `deletingTheOpenClipClearsTheEditor`, PASS |
| Audio-thread constraints | No product change; nothing new on any thread |
| Platform build | Linux test target built and passed (below) |

Because no product code changed, step 4b (reverse-apply the fix and show RED) does not apply: there is no product diff to reverse, and a test pinned to `currentClip() == editedClip()` would pass before and after any cosmetic unification. Per procedure step 2 this goes to the report with the evidence instead of an invented change.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-92.r1/logs`

| Evidence | Command | Result |
| --- | --- | --- |
| Build the existing test target | `cmake --build build --target AutomationEditorEditingTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Family via ctest, first run | `ctest -R AutomationEditorEditingTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=8. Only `arrowKeysMoveAPointThroughTheCommand` failed, at `AutomationEditorEditingTest.cpp:107` (`!m_track.isEmpty()` — no instrument plugin built in this tree). `theItemListEditsTheAutomationPoints` and the other 5 functions passed |
| Wrong-case plugin target (recorded for completeness) | `cmake --build build --target TripleOscillator -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | EXIT=2, "No rule to make target 'TripleOscillator'"; the target is `tripleoscillator` per `plugins/TripleOscillator/CMakeLists.txt:3` |
| Build the missing instrument plugin | `cmake --build build --target tripleoscillator -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Family via ctest, second run | `ctest -R AutomationEditorEditingTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0; 100% tests passed, 1 of 1 |
| Per-function binary run | `./AutomationEditorEditingTest > .../logs/test-3.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0; Totals: 8 passed, 0 failed, 0 skipped; includes `PASS: AutomationEditorEditingTest::theItemListEditsTheAutomationPoints()` |
| Feature gate script | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-92 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | EXIT=0; all rows PASS (`RESULT: PASS`). Re-run after writing this report (`feature-check-2.log`, 1 changed file) also EXIT=0, `RESULT: PASS` |

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p16-92.md` (this report). No product file was changed.

## Self-check

Filled in after the pre-submit run (see below); each `?` item from `submit_check.py` is answered with evidence.

- **Regression test fails with the change reverted and passes with it.** Not applicable: there is no product change to revert and no new test, because the verdict is FALSE-POSITIVE (procedure step 2). The existing covering test passes: `ctest` EXIT=0 (`test-2.log`) and the binary run EXIT=0 with `theItemListEditsTheAutomationPoints` PASS (`test-3.log`).
- **Deterministic (no timing, sleeps, races).** No new test was written. The existing `theItemListEditsTheAutomationPoints` drives the source synchronously (`setValue` calls) with no sleeps, timers or waits.
- **Fix at the cause; callers and siblings checked.** No fix was made. The read/watch/edit callers in `ItemListAutomationSource.cpp` (`:58`, `:72`, `:79-98`, `:101`, `:130`, `:150`) and the sibling key path in `AutomationEditorKeys.cpp:156-167` all resolve to the single `m_clip` (`AutomationEditor.h:78-81`, `:94`, `:242`); assignments to it are only `AutomationEditor.cpp:181` and `:2308`.
- **No collateral damage.** No product file changed, so saved projects, undo and behaviour are untouched. A cosmetic unification of the two accessors would change no reachable behaviour; it is not made here.
- **Evidence for FALSE-POSITIVE.** `include/AutomationEditor.h:78-81` and `:94` (both accessors return `m_clip`), `:242` (one `QPointer<AutomationClip> m_clip`); `src/gui/editors/AutomationEditor.cpp:181` (single assignment before the `:190` signal); `src/gui/editors/ItemListAutomationSource.cpp:58`, `:101`, `:130`, `:150`; existing test at `tests/src/gui/AutomationEditorEditingTest.cpp:228-236` passing (`test-3.log`, EXIT=0).
- **Realtime / undo / commands.** No product change: nothing new on the audio thread, no undo or command-surface change, no control command added.
- **GUI change screenshot/recording.** Not applicable: no file under `src/gui` was changed.
- **Feature gate row.** `feature_check.py` EXIT=0, `RESULT: PASS`, all eight rows PASS (`feature-check-1.log`).

## Other findings

- None. The closely related null-clip question for the same line was already adjudicated FALSE-POSITIVE in `docs/qwen-fixes-2026-10/cluster-new-p23-124.md:11`, which cites the same `m_clip` identity.

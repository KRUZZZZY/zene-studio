FALSE-POSITIVE

new-p23-125: FALSE-POSITIVE

Finding: "Automation key-point tracking may use the wrong tick coordinate" (`src/gui/editors/ItemListAutomationSource.cpp:113`): `selectedRows`/`select` compare/set `keyPoint` against clip-local point ticks while `keyPoint` is stored in song/global ticks, so selection never follows and is set to a clip-local value. The premise is wrong: `keyPoint` is clip-local, exactly like the time-map keys it is compared with. Converting by `origin()` would break both directions on any clip that does not start at song tick 0.

Evidence:

- The contract is documented at the declaration: `include/AutomationEditor.h:88` — "the point the keys edit - its clip-local tick, or -1 when none is chosen."
- `keyPoint()` returns that local tick only when it names an existing point: `src/gui/editors/AutomationEditorKeys.cpp:83-87` checks `m_clip->getTimeMap().contains(TimePos(m_keyTick))` and returns `m_keyTick`. The time map is keyed by clip-local ticks (`include/AutomationClip.h:76`, `using timeMap = QMap<int, AutomationNode>`; `src/core/ControlCommandsAutomationTools.cpp:178-183` states the same and subtracts the clip origin from song ticks on the way in).
- Every writer of `keyPoint` uses local ticks: `stepKeyPoint` (`AutomationEditorKeys.cpp:138-151`) sets it from `map.firstKey()`/`lastKey()`/neighbour keys; `moveKeyPoint` (`:153-174`) sets it to the local destination tick; `setCurrentClip` clears it to -1 (`src/gui/editors/AutomationEditor.cpp:182`).
- The item-list source therefore compares like with like: `selectedRows` (`ItemListAutomationSource.cpp:113-121`) compares `tickOf(row)` (the map key, `:135-140`) with `keyPoint()`; `select` (`:123-129`) sets `keyPoint` to `tickOf(row)`. The song-tick conversion in this file is confined to the display/edit column: `value()` returns `origin() + tickOf(row)` for column 0 (`:77`, rendered by `musicaltime::positionText` at `src/gui/ItemListPanel.cpp:65`) and `setValue` subtracts it back (`:95`). Selection never passes through that column.
- Siblings agree: `NotesSource::selectedRows`/`select` (`src/gui/noteeditor/ItemListNoteSources.cpp:176-189`) and `ClipsSource::selectedRows`/`select` (`src/gui/ItemListSurfaceSources.cpp:293-311`) compare row identity with the canvas's own selection state, not with a display-formatted value. `ItemListPanel::restore`/`selectionEdited` (`src/gui/ItemListPanel.cpp:346-384`) only move row indices in both directions.
- Runtime proof: the regression guard below drives a clip starting at song tick 384 with points at local 0 and 48. The display column reads 432 for the second point, `select({1})` sets `keyPoint()` to local 48 and `selectedRows()` returns `{1}`; `select({0})`/`select({})` behave likewise. This passes on the unmodified product code.

Regression guard added (no product change): `itemListSelectionFollowsTheKeyPointOnAClipThatStartsLater` in `tests/src/gui/AutomationEditorEditingTest.cpp`, after `theItemListEditsTheAutomationPoints`. It covers the normal path (none -> row 1 -> row 0 -> none selection round-trip on a non-zero-origin clip) and would fail if either direction were converted by the origin. No sleeps, wall-clock or races: it drives the source synchronously on the GUI thread.

Commands run (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-125.r1/logs`):

| # | Command | EXIT | Log / result |
|---|---|---|---|
| 1 | `cmake --build build --target AutomationEditorEditingTest -j4` (with guard test) | 0 | `build-1.log` |
| 2 | `ctest -R AutomationEditorEditingTest --output-on-failure` (from `build/tests`, with guard test) | 8 | `test-1.log`: guard test PASS; pre-existing `arrowKeysMoveAPointThroughTheCommand` FAIL (`!m_track.isEmpty()`, no instrument to drive) |
| 3 | `git apply -R test-only.patch` then rebuild + same ctest (baseline without the guard) | build 0, ctest 8 | `build-2.log`, `test-2.log`: identical pre-existing failure, 7 passed / 1 failed — proves the failure is not caused by the guard |
| 4 | `git apply test-only.patch` (guard restored) | 0 | working tree carries only the test change |
| 5 | `python3 feature_check.py <worktree>` | 0 | `gates-1.log`: all eight rows PASS, `RESULT: PASS` |

Wider `ctest -R` family: the suite exit is 8 both with and without the guard because of the pre-existing `arrowKeysMoveAPointThroughTheCommand` failure (`m_track` empty: no instrument available in this test environment). The baseline run (row 3) shows the identical failure on unmodified code; every other test in the family passes, including the new guard. That failure is out of scope for this finding (the guard test uses the volume model, not an instrument parameter, and passes).

Files committed: `tests/src/gui/AutomationEditorEditingTest.cpp` (guard test only), this report, and the proof manifest. No product file changed, no new control command, no header change — so there is no patch to revert for step 4b; the RED/GREEN pair above is the baseline-vs-guard comparison.

## Self-check

- **Gates (feature_check.py, step 5):** EXIT=0, all eight PASS (`gates-1.log`). Complexity and file-length report "no new item in your files" — correct, the only changed file is an existing test file and the new test function is within CCN limits.
- **Regression test FAILS with the change reverted, PASSES with it:** not applicable as a product patch — there is no product change to revert. The guard passes on current code (`test-1.log`) and the baseline run without it (`test-2.log`) is otherwise identical, which is the expected shape for a false-positive verdict. The guard exists so a future origin conversion (the finding's suggested fix) would fail loudly instead of silently breaking selection on non-zero-origin clips.
- **Deterministic, no timing races:** yes — synchronous GUI-thread calls, injected ticks, no sleeps or clocks.
- **Fix at the cause, every caller/sibling checked:** no fix (not real). Callers checked: `ItemListPanel::restore`/`selectionEdited` and the note/clip sibling sources above; writers checked: `stepKeyPoint`, `moveKeyPoint`, `setCurrentClip`, and `ItemListAutomationSource::setValue` (`:106`, local-to-local).
- **No collateral damage:** no product, saved-data, undo or audio-thread change; old projects unaffected.
- **Evidence for FALSE-POSITIVE:** `include/AutomationEditor.h:88`; `src/gui/editors/AutomationEditorKeys.cpp:83-87,138-151,153-174`; `src/gui/editors/ItemListAutomationSource.cpp:77,95,106,113-129,135-140`; `src/core/ControlCommandsAutomationTools.cpp:178-187`; `tests/src/core/AutomationLanesTest.cpp:597-625` (local-key convention); runtime guard in `test-1.log`.
- **Working tree:** clean after the commit; only the test file, this report and the proof manifest are committed.

## Other findings

- Pre-existing: `AutomationEditorEditingTest::arrowKeysMoveAPointThroughTheCommand` fails in this environment with `!m_track.isEmpty()` (no instrument to drive). Present on the unmodified branch (baseline run, `test-2.log`); out of scope here.

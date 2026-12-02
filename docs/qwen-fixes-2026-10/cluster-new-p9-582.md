FIXED

# Cluster new-p9-582 - deleting a chosen automation point leaves a latent selection at its tick

## Verdict and evidence

REAL, and fixed. Round 1 fixed the reported latent selection but, as the send-back says, dropped
the choice on every intermediate `dataChanged`: a Draw click on the chosen point, a value nudge, and
a journal restore each remove the point before putting it back
(`src/core/AutomationClip.cpp:809` removes it and `:815`/`:827` restore it; `:1281` -> `:1534-1541`
clears the map during a restore). Round 2 keeps the choice when the completed edit or restore still
has the point at that tick, and still drops it after a real deletion.

Code evidence:

- `keyPoint()` (`src/gui/editors/AutomationEditorKeys.cpp:83-87`) returns `-1` while the clip has no
  node at `m_keyTick`; it is the whole gate for the ring (`drawKeyPoint`, `:194-206`) and the edit
  keys (`editPointByKey`, `:134-141`). The stored tick is what survives a temporary removal, so the
  fix must judge it after the change, not during it.
- `AutomationEditor::update()` (`src/gui/editors/AutomationEditor.cpp:243-261`), the clip's only
  `dataChanged` slot (`:186`), now calls `scheduleKeyPointCheck()` when the tick is absent.
- `scheduleKeyPointCheck()` (`AutomationEditorKeys.cpp:102-107`) queues `revalidateKeyPoint()` for
  the next event-loop turn, once per burst (`m_keyPointCheckQueued`,
  `include/AutomationEditor.h:298`).
- `revalidateKeyPoint()` (`AutomationEditorKeys.cpp:109-118`) keeps the tick when a point is back at
  it, ignores the tick while a mouse gesture still owns the point, and otherwise clears it with
  `setKeyPoint(-1)`.
- `mouseReleaseEvent()` (`AutomationEditor.cpp:725-732`) ends the action, then asks again - after
  `applyDragValue()` has put a dragged point back - so an erase drag that removed the point still
  clears the choice, and a click on the point keeps it.

## Regression tests and test matrix

In `tests/src/gui/AutomationEditorEditingTest.cpp` (all drive the real editor in the real
`GuiApplication`):

- `aPointCreatedWhereAChosenOneWasDeletedIsNotChosen` (kept): Draw click, Ctrl+Left, Erase click,
  Draw click at the same pixel; `keyPoint()` must be `-1` and Right must not move the new point.
  **Fails with the whole product fix reversed** (`test-red-2.log`: Actual 236, Expected -1).
- `aClickOnTheChosenPointKeepsTheChoice` (new): Draw click, Ctrl+Left, then a Draw click **on the
  point** (press and release at its pixel) and an Up nudge; `keyPoint()` must stay the point's tick.
  **Fails with the round-1 behaviour** (`test-red-1.log`: Actual -1, Expected 236).
- `aRestoreThatKeepsTheChosenPointKeepsTheChoice` (new): choose a point, save the clip with
  `Clip::saveState`, draw a second point, restore with `Clip::restoreState` (the entry the journal's
  undo/redo calls, `src/core/Clip.cpp:207`); the chosen tick survives the clear-and-rebuild and the
  ring must stay. **Fails with the round-1 behaviour** (`test-red-1.log`: Actual -1, Expected 236).
  `control.undo` itself could not drive it here: its head is a `plugin.load` snapshot from the test
  host and it refuses (quoted in `test-restore-probe-1.log`), so the test calls the same restore
  function the journal calls instead.
- `aDataChangeThatKeepsTheChosenPointKeepsTheChoice` (kept): adding/removing another point keeps the
  choice.

| Path | Covered by | Result |
|---|---|---|
| normal: delete, then recreate at the same tick | the deletion regression | red without the fix, green with it |
| temporary removal: Draw click on the chosen point, value nudge | `aClickOnTheChosenPointKeepsTheChoice` | red with the round-1 behaviour, green now |
| restore: clear-and-rebuild that keeps the tick | `aRestoreThatKeepsTheChosenPointKeepsTheChoice` | red with the round-1 behaviour, green now |
| no over-clearing on other edits | `aDataChangeThatKeepsTheChosenPointKeepsTheChoice` | green before and after |
| exhaustion / empty map | `keyPoint()` is `-1` on an empty map (`AutomationEditorKeys.cpp:85`); a deleted last point leaves the tick absent, so the same guard clears it | reasoned |
| audio thread | widget slot reached from GUI-thread `dataChanged`; no allocation, lock, wait, log or signal added to a render path. `getTimeMap()` does not lock (`include/AutomationClip.h:256-264`); the queued call is a Qt event on the GUI thread | by inspection |
| platforms | no Qt-6-only API (queued functor `invokeMethod` is Qt 5.10+), no POSIX path | by inspection |

## Commands and exit codes (logs in the run's log folder)

| Step | Command | EXIT |
|---|---|---|
| GREEN build (header changed: zene + editor test + family) | `cmake --build build --target zene AutomationEditorEditingTest AutomationModeMenuTest AutomationClipDisconnectTest AutomationLaneChildGuiTest -j4` - `build-green-5.log` | 0 |
| GREEN family | `ctest -R '^(AutomationModeMenuTest\|AutomationEditorEditingTest\|AutomationClipDisconnectTest\|AutomationLaneChildGuiTest)$' --output-on-failure` (from `build/tests`) - `test-family-2.log` | 0 (4/4 passed) |
| 4b round-2 patch | `git diff -- src/gui/editors/AutomationEditor.cpp src/gui/editors/AutomationEditorKeys.cpp include/AutomationEditor.h > .../logs/fix.patch` | 0 |
| 4b round-2 reverse | `git apply -R .../logs/fix.patch` | 0 |
| 4b round-2 RED build | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-red-1.log` | 0 |
| 4b round-2 RED tests | `./AutomationEditorEditingTest aClickOnTheChosenPointKeepsTheChoice aRestoreThatKeepsTheChosenPointKeepsTheChoice aPointCreatedWhereAChosenOneWasDeletedIsNotChosen` - `test-red-1.log` | 2 (click: Actual -1, Expected 236; restore: Actual -1, Expected 236; deletion PASS) |
| 4b full patch (whole product fix) | `git diff e7d694fc0 -- src/gui/editors/AutomationEditor.cpp src/gui/editors/AutomationEditorKeys.cpp include/AutomationEditor.h > .../logs/fix-all.patch` | 0 |
| 4b full reverse | `git apply -R .../logs/fix-all.patch` | 0 |
| 4b full RED build | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-red-2.log` | 0 |
| 4b full RED tests | the same direct run - `test-red-2.log` | 1 (deletion regression: Actual 236, Expected -1; the two round-2 guards PASS without the fix) |
| restore | `git apply .../logs/fix-all.patch` then `git apply .../logs/fix.patch` | 0, 0 |
| GREEN build after the capture lines | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-green-6.log` | 0 |
| GUI harness | `ZENE_AUTOMATION_SHOT_DIR=<log folder> ./AutomationEditorEditingTest aClickOnTheChosenPointKeepsTheChoice aRestoreThatKeepsTheChosenPointKeepsTheChoice aPointCreatedWhereAChosenOneWasDeletedIsNotChosen` (from `build/tests`) - `gui-screenshot-2.log` | 0 (5 passed) |
| gates | `python3 .../feature_check.py <worktree>` - `gates-1.log` | 0 (all eight rows PASS) |

`window.screenshot` captures of the shell (1600x1000 PNG), taken at the driven states:

- `new-p9-582-r2-chosen.png`, sha256 `7f4e91e6e5069080dc41fdf9b62215bf4d6992cb9ec77e123cc3d7f342b74140` -
  the point at tick 236 chosen with Ctrl+Left: ringed.
- `new-p9-582-r2-after-click.png`, sha256
  `7f4e91e6e5069080dc41fdf9b62215bf4d6992cb9ec77e123cc3d7f342b74140` (identical, deliberately) - after
  a Draw press and release **on** the chosen point: the ring is still there, because the point is
  still at that tick. With the round-1 guard this state had no ring (`test-red-1.log`).
- `new-p9-582-r2-after-restore.png`, sha256
  `fa37c28e5bce248fa7adc84aafa88f92906755c588ef3e921a8a8c49f3e18a6d` - after `Clip::restoreState`
  rebuilt the map with the chosen point: the ring is still there.
- `new-p9-582-created.png`, sha256
  `e1bc811321f60160ff56a8fc7da7f94c98fad1a87c7af18ffcb78e5fb663431d` - after an Erase click removed the
  chosen point and a Draw click made a new one at the same tick: a plain node, no ring (the
  reported bug's state).

Registration: `include/AutomationEditor.h` and `src/gui/editors/AutomationEditor.cpp` are declared
with reasons in `tests/upstream-modifications.txt`; `src/gui/editors/AutomationEditorKeys.cpp` is
fork-NEW (`tests/fork-sources.txt`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Whole fix
  reversed: `fix-all.patch`, `git apply -R` EXIT 0, rebuild `build-red-2.log` EXIT 0, run
  `test-red-2.log` EXIT 1 with `Actual (editor->keyPoint()): 236`, `Expected (-1): -1`. Round-2
  delta reversed: `fix.patch`, `git apply -R` EXIT 0, rebuild `build-red-1.log` EXIT 0, run
  `test-red-1.log` EXIT 2 with the two new guards failing (Actual -1, Expected 236 for both).
  Restored both patches (EXIT 0, 0), rebuilt (`build-green-5.log`, `build-green-6.log`, EXIT 0) and
  the file passes (`test-family-2.log` 4/4, `gui-screenshot-2.log` 5 passed).
- **The test is deterministic.** No clock, sleep, timer or race: quantization is set to one tick so
  a canvas click lands exactly on the node, the states are injected ticks and pixels, and the
  deferred check is a queued Qt event drained by the test's own `processEvents()`. The restore test
  calls `saveState`/`restoreState`, not a time-based path.
- **The fix is at the cause and complete.** The re-check is centralised in `revalidateKeyPoint()` and
  runs after the change settles: from the queued turn (all non-gesture edits, journal restores) and
  from `mouseReleaseEvent()` (gestures, whose release is the end of the edit). `keyPoint()` remains
  the single definition of "is there a point". Checked: `setCurrentClip` (`:182`) still drops the
  choice on a clip change; `moveKeyPoint` (`:172-173`) re-chooses the moved point; the item list's
  re-selection (`ItemListAutomationSource.cpp:106`) still fires for a value-only edit; the window's
  `clearCurrentClip` rescue (`:2312-2316`) leaves `m_clip` null, so `keyPoint()` is `-1` and any new
  clip goes through `setCurrentClip`.
- **No collateral damage.** No model, save, schema, command or undo change: the clip's map is read
  only. A data change that keeps the tick never clears (two guard tests); a deletion always clears
  (red/green above). Old projects load and render as before.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED.

## Other findings

- `control.undo` in this test binary refuses because the journal head is a `plugin.load` snapshot
  from the host's instrument track (`test-restore-probe-1.log`), so the restore test drives
  `Clip::restoreState`, the function the journal's undo/redo calls. Not a product defect.
- This build tree had no plugin modules in round 1, so the file's older
  `arrowKeysMoveAPointThroughTheCommand` slot failed with `plugin-scan: 0 file(s)`; building the
  `tripleoscillator` module gave it its instrument (`build-plugins-1.log`, round 1). Environment,
  not the product.

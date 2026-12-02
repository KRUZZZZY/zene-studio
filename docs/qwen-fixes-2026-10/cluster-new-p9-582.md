FIXED

# Cluster new-p9-582 - deleting a chosen automation point leaves a latent selection at its tick

## Verdict and evidence

REAL, and fixed at the cause. The reported file had moved: `keyPoint()` is
`src/gui/editors/AutomationEditorKeys.cpp:83-87`.

- `keyPoint()` (`AutomationEditorKeys.cpp:85`) returns `-1` when the clip's time map has no node at
  `m_keyTick` ("no choice") but it is `const` and clears nothing. That is the whole gate for the
  ring (`drawKeyPoint`, `AutomationEditorKeys.cpp:176-188`) and for the edit keys
  (`editPointByKey`, `AutomationEditorKeys.cpp:116-123`), so both stop as long as the tick is absent
  - and both start again, silently, the moment a node exists at that tick.
- The only places that cleared `m_keyTick` were `setCurrentClip()` (`AutomationEditor.cpp:182`,
  when the editor changes clip), Escape (`AutomationEditorKeys.cpp:117-120`) and `moveKeyPoint()`
  (`AutomationEditorKeys.cpp:172`, which immediately re-chooses the moved point). No clip-data
  change cleared it.
- Clip data changes reach the editor through one slot only: `connect(m_clip, SIGNAL(dataChanged()),
  this, SLOT(update()))` (`AutomationEditor.cpp:186`) and `AutomationEditor::update()` did nothing
  about the stored tick (`AutomationEditor.cpp:243-258` before this fix).
- `AutomationClip::removeNode()` removes the node and then emits `dataChanged()`
  (`src/core/AutomationClip.cpp:512-529`), so a delete does reach that slot; `putValue()`,
  `removeNodes()`, `clear()` and `applyDragValue()` emit it too, which is why the same latent tick
  could also be revived by undo or by any other path that re-creates a node at the old tick.

Reproduced before the fix (test log `test-red-1.log`): select the point the canvas click created at
tick 236 with Ctrl+Left, erase it with the editor's Erase click, draw a new point at the same pixel -
`editor->keyPoint()` returned `236` where no choice (`-1`) is correct.

## The fix

`src/gui/editors/AutomationEditor.cpp:243-251`: `update()`, the clip's `dataChanged` slot, now drops
a stored point tick that the clip no longer holds:

```cpp
if (m_keyTick >= 0 && keyPoint() < 0) { setKeyPoint(-1); }
```

One guard, at the one place clip data changes are delivered; `keyPoint()` stays the single
definition of "is there a choice", so no second rule can drift from it. No header changed, no new
function, no command, no schema, no save format.

Checked callers and siblings:

- `setCurrentClip()` (`:182`) already drops the choice; the guard is the same operation for the
  changes that arrive later.
- `AutomationEditorWindow::clearCurrentClip()` (`AutomationEditor.cpp:2312-2316`) sets
  `m_editor->m_clip = nullptr` directly and leaves `m_keyTick`; `keyPoint()` is `-1` while that
  holds and every way back to a clip goes through `setCurrentClip()`, which clears - no revival path.
- `moveKeyPoint()` (`AutomationEditorKeys.cpp:172-173`) sets `-1` before re-choosing the moved
  point; the guard can only fire earlier, on the same tick, and the re-choice at the new tick is
  unchanged.
- The item list (`src/gui/editors/ItemListAutomationSource.cpp:122`) re-selects the moved point when
  `keyPoint() == tick`; a tick move already made that condition false (`keyPoint()` needs the tick
  in the map) and the guard now clears the stale tick instead of storing it. Visible behaviour is
  the same: no row selected after a tick move, and the row stays selected after a value-only edit
  (its tick still exists, so the guard does not fire).
- A journal restore (undo) reaches the same slot: `Clip::restoreState` calls
  `AutomationClip::loadSettings` (`src/core/AutomationClip.cpp:1268`), which clears the map first
  (`:1281` -> `clear()`, `:1534-1541`, `dataChanged` on an empty map) and then re-adds the saved
  nodes. Reasoned from the code, not driven by a test: the guard fires during that clear, so undoing
  a value-only edit of the chosen point would drop the ring (the probe's `control.undo` was refused
  because the journal head was a `plugin.load` snapshot - `probe-2.log`). A keyboard nudge is not
  affected: `moveKeyPoint` re-chooses the moved point itself (`AutomationEditorKeys.cpp:172-173`;
  observed `keyPoint()` still 136 after an Up nudge, `probe-2.log`). This is the finding's own rule -
  clear when the stored tick has no point - and nothing persisted, saved or commanded reads the
  selection, so no project data or command result changes.

## Regression test and test matrix

`tests/src/gui/AutomationEditorEditingTest.cpp::aPointCreatedWhereAChosenOneWasDeletedIsNotChosen`
drives the real editor widget in the real `GuiApplication`: it draws a point with the editor's own
Draw click, chooses it with Ctrl+Left (the ED-194 key), captures the ring, erases it with the
editor's own Erase click, draws a new point at the same pixel (same tick), and asserts
`keyPoint() == -1` and that Right does not move the new point. Quantization is set to one tick for
the case (restored at the end) so the click lands exactly on the node it drew, which makes the erase
click hit it deterministically.

| Path | Covered by | Result |
|---|---|---|
| normal: select, delete, re-create at the same tick | `aPointCreatedWhereAChosenOneWasDeletedIsNotChosen` | fails without the fix (236 vs -1), passes with it |
| failure/refusal: arrow key with no choice | the same test's final Right key (ticks unchanged) | fails without the fix, passes with it |
| exhaustion: every point removed | the guard is the same for `AutomationClip::clear()`; `keyPoint()` returns -1 on an empty map (`AutomationEditorKeys.cpp:85`); not driven separately | reasoned, not a separate case |
| reconfiguration: another point added/removed while one is chosen | `aDataChangeThatKeepsTheChosenPointKeepsTheChoice` | passes before and after - it pins that the guard does not over-clear |
| audio thread | the change is in a Qt widget slot reached only from GUI-thread `dataChanged`; no allocation, lock, wait, log or signal was added to any render path. `getTimeMap()` does not lock (`include/AutomationClip.h:256-264`), so the guard takes no lock inside `removeNode`'s `QMutexLocker` | by inspection |
| supported platforms | no Qt-6-only API, no POSIX path, no `windows.h`; `QTest::mouseClick`/`keyClick` are Qt 5 and 6 | by inspection |

## Commands and exit codes (logs in the run's log folder)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-red-1.log` | 0 |
| RED test | `ctest -R '^AutomationEditorEditingTest$' --output-on-failure` (from `build/tests`) - `test-red-1.log` | 8 (`aPointCreatedWhereAChosenOneWasDeletedIsNotChosen`: Actual 236, Expected -1) |
| GREEN build | `cmake --build build --target AutomationEditorEditingTest zene -j4` - `build-green-1.log` | 0 |
| GREEN test | `ctest -R '^AutomationEditorEditingTest$' --output-on-failure` - `test-green-1.log` | 0 (1/1 passed) |
| 4b patch | `git diff -- src/gui/editors/AutomationEditor.cpp > .../logs/fix.patch` | 0 |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-red-2.log` | 0 |
| 4b RED test | `ctest -R '^AutomationEditorEditingTest$' --output-on-failure` - `test-red-2.log` | 8 (same assertion: Actual 236, Expected -1) |
| 4b restore | `git apply .../logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target AutomationEditorEditingTest -j4` - `build-green-2.log` | 0 |
| 4b GREEN test | `ctest -R '^AutomationEditorEditingTest$' --output-on-failure` - `test-green-2.log` | 0 (1/1 passed) |
| final GREEN (committed source, after the probe was reverted) | `cmake --build build --target AutomationEditorEditingTest -j4` then the same `ctest` - `build-green-3.log`, `test-green-3.log` | 0, 0 (1/1 passed) |
| family | `ctest -R '^(AutomationModeMenuTest\|AutomationEditorEditingTest\|AutomationClipDisconnectTest\|AutomationLaneChildGuiTest)$' --output-on-failure` - `test-family-1.log` | 0 (4/4 passed) |
| gates | `python3 .../feature_check.py <worktree>` - `gates-2.log` | 0 (all eight rows PASS) |
| GUI harness | `ZENE_AUTOMATION_SHOT_DIR=<log folder> ./AutomationEditorEditingTest aPointCreatedWhereAChosenOneWasDeletedIsNotChosen` (from `build/tests`) - `gui-screenshot-1.log` | 0 |

The GUI harness wrote three `window.screenshot` captures of the shell (1600x1000 PNG, the control
socket's own command, invoked by the test at the driven states):

- `new-p9-582-chosen.png`, sha256 `c692544775f2a15b072b75cdd3d2c1e7b9940a6a333fa2711d275b292253a9c8` -
  the point made by the Draw click, chosen with Ctrl+Left: ringed at tick 236.
- `new-p9-582-deleted.png`, sha256 `5048b46facf246a2f66995b361e92da50a60be6191ba77a0e31434706b394a37` -
  after the Erase click: the point is gone.
- `new-p9-582-created.png`, sha256 `48ce47a0dc0c184f47628b92bb839dcbd5ae04f849308e08b55dbaef63bc15c1` -
  after the second Draw click at the same pixel: a point at tick 236 again, drawn as a plain node
  with no ring. Before the fix this capture showed the ring and the test failed at `keyPoint()`.

Build prerequisite: this build tree had no plugin modules, so the file's older
`arrowKeysMoveAPointThroughTheCommand` slot failed with `plugin-scan: 0 file(s)` before any product
change (see Other findings). Building the `tripleoscillator` module
(`cmake --build build --target tripleoscillator -j4`, `build-plugins-1.log`, EXIT 0) gave that slot
its instrument; the whole file then passes (`test-green-1.log`, `test-green-2.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted the
  product file only (`git apply -R fix.patch`, EXIT 0), rebuilt (`build-red-2.log`, EXIT 0), ran
  `ctest -R '^AutomationEditorEditingTest$'`: EXIT 8, `Actual (editor->keyPoint()): 236`,
  `Expected (-1): -1` (`test-red-2.log`). Restored (`git apply fix.patch`, EXIT 0), rebuilt
  (`build-green-2.log`, EXIT 0), reran: EXIT 0 (`test-green-2.log`). The first RED run before the
  fix was the same failure (`test-red-1.log`, EXIT 8).
- **The test is deterministic.** No clock, sleep, timer or race: the states are injected ticks
  (quantization set to one tick so the canvas click's tick is exact), and the driven actions are
  `QTest::mouseClick`/`QTest::keyClick` on the editor with fixed pixels. `processEvents()` only
  pumps the queued repaint/panel refresh; no assertion waits for time to pass.
- **The fix is at the cause and complete.** `update()` is the editor's only `dataChanged` slot
  (`AutomationEditor.cpp:187`); the guard reuses `keyPoint()`'s own definition of a missing choice
  and clears through `setKeyPoint(-1)`. Every other clear site (`setCurrentClip`, Escape,
  `moveKeyPoint`, the window's `clearCurrentClip` rescue) was checked above and stays consistent;
  the item-list re-selection path is unchanged in what the user sees.
- **No collateral damage.** No persistence, model, schema, command or save-format change: old
  projects load and render as before. The guard clears only when the tick is already absent, so it
  cannot reject or alter a data change that keeps the chosen point -
  `aDataChangeThatKeepsTheChosenPointKeepsTheChoice` pins that, and the file's six pre-existing
  slots still pass (`test-green-2.log`, 1/1; `test-family-1.log`, 4/4).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED with the code above.

## Other findings

- This build tree's `build/plugins` had no plugin modules, so `AutomationEditorEditingTest`'s
  pre-existing `arrowKeysMoveAPointThroughTheCommand` slot failed with
  `no instrument to drive (LMMS_TEST_PLUGIN_DIR)` and `plugin-scan: 0 file(s)` in `test-red-1.log`.
  Building `tripleoscillator` fixed the environment; the product is not involved. Left as is (no
  test change).
- `AutomationEditorWindow::clearCurrentClip()` (`AutomationEditor.cpp:2312-2316`) still reaches into
  `m_editor->m_clip` directly; the editor's own state is now safe but the encapsulation is worth a
  separate look. Not changed here.

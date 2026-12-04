FIXED

# cluster new-p23-196 — the lane chooser did not guard its separator items

Luna's patrol pointed at `src/gui/noteeditor/NoteEditorToolbar.cpp:310` ("a separator selection would call
`setLane` with data.toInt() 0"), confidence low, trigger "keyboard navigation lands on a separator".
The line has moved: the lane chooser is built by `NoteEditor::buildLaneChooser`
(`src/gui/noteeditor/NoteEditorToolbar.cpp:351-401`), which appends the nine note lanes
(`:354`, int data — `Velocity` is 0), `insertSeparator` (`:356`), the eight named controllers (`:360`,
QString data), `insertSeparator` (`:362`), then CC 0..127 (`:366`). The handler was:

```cpp
connect(m_laneBox, qOverload<int>(&QComboBox::currentIndexChanged), this,
    [this](int index) {
        m_laneBox->setToolTip(m_laneBox->itemText(index));
        const QVariant data = m_laneBox->itemData(index);
        if (data.userType() == QMetaType::QString) { setControllerLane(data.toString()); return; }
        setControllerLane(QString());
        setLane(static_cast<NoteLane>(data.toInt()));
    });
```

## What is real and what is not

Measured on this box with a scratch probe slot in `NoteEditorTest` (`logs/probe-1.log`, `probe-2.log`,
`probe-3.log`; the slot was removed before the commit — it is not in the diff):

- A separator carries **no data** and its item is **disabled**: item 9 `text "" type 0 (UnknownType)
  valid false enabled false selectable false`; item 10 is `Mod wheel (CC 1)` with `type 10 (QString)`.
  So `itemData(9)` is invalid and `data.toInt()` is 0 — `NoteLane::Velocity` (`include/NoteLanes.h:46`).
- **The finding's trigger does not reproduce on Qt 6.12.** Qt's own navigation skips the disabled item in
  every gesture driven: closed box `Key_Down` from index 8 → 10 and `Key_Up` 12 → 11; a wheel notch from 8
  → 10; `End` → 141, `Home` → 0, `PageDown` → 1; the open popup's view goes 8 → 10 → 11 → 12 → 13 and
  `End` → 141; a real mouse click on the separator's row (`QRect(0,25 259x2)`) leaves the box at 8.
- **The defect is real at the widget's data contract**: `setCurrentIndex(9)` — the combo's public
  current-index API, which emits the very signal the finding names — runs the handler with the invalid
  data and silently moves the editor from `Repeats` to `Velocity` **and clears the open controller lane**
  (`probe-3.log`: `direct index 9 → index 0 text "Velocity" lane 0 cc ""`). The product's own test already
  steps around that: `NoteEditorTest.cpp:1127` skips items with empty text, "a separator between the lane
  groups", so an unguarded index there was known to be wrong.

That is the verdict: the handler read data it never validated, and the state change it makes on those items
is wrong (a lane the user did not choose, and a lost controller curve); the fix is the guard the finding
asks for. The keyboard path the finding names is already safe in Qt 6.12 — the guard is what makes the
contract hold for any client of the widget, including the Qt 5.15 build this repo also supports
(`CMakeLists.txt:363-377`).

## The fix (at the cause)

`src/gui/noteeditor/NoteEditorToolbar.cpp:386-401` — the item's data is read first; an item with no data is
not a lane change, so the state is left alone and the box is put back on the item that shows it through the
one function that owns that mapping, `NoteEditor::setControllerLane` (`src/gui/noteeditor/NoteEditor.cpp:344`,
whose `setCurrentIndex` is behind a `QSignalBlocker`):

```cpp
const QVariant data = m_laneBox->itemData(index);
// A separator carries no data, so it names neither a lane's number nor a controller's id: an index
// that lands on one (or on no item at all) is not a lane change. Keep the lane as it is and put the
// box back on the item that shows it, so the box never draws a blank where the editor reports a lane.
if (!data.isValid())
{
    setControllerLane(m_state.controllerLane);
    return;
}
m_laneBox->setToolTip(m_laneBox->itemText(index));
```

`m_laneBox->setToolTip()` moved below the guard so the tooltip keeps naming the lane that is shown.
`isValid()`, not `toInt() != 0`, is the discriminator: `QVariant(0)` (Velocity) is valid, a separator is not.

Siblings and callers checked (all set the index from `findData`, never a separator index, so the guard
rejects nothing they use): `NoteEditor::setLane` (`NoteEditor.cpp:317`), `NoteEditor::setControllerLane`
(`:344`), the socket path `window.note_editor_set` (`src/gui/ControlCommandsNoteEditor.cpp:93-96`,
`:108`). The grid chooser beside it (`NoteEditorToolbar.cpp:262-263`) adds ten int items and no separator
(`insertSeparator` is called only at `:356` and `:362`), so it needs no guard.

## The tests

`tests/src/gui/NoteEditorTest.cpp` (helper `firstSeparator` at `:89`):

- `theLaneChooserIgnoresItsSeparators` (`:1234`) — the regression. A controller lane is open (`cc:1`),
  then a separator index is set: the controller lane must still be `cc:1` and the box must sit on the
  item that shows it; then `Pan` is open and a separator index is set: the lane must still be `Pan` and
  the box must read `Pan`.
- `theLaneChooserKeysAndWheelStepOverTheSeparators` (`:1256`) — the path beside the guard, unchanged by
  it: `Key_Down` / `Key_Up` / one wheel notch step over the separator to the next item and back, and the
  editor follows each of them.

## Commands and exit codes (all logs in `~/.config/kads/zene/state/runs/new-p23-196.r1/logs/`)

| what | command | log | EXIT |
|---|---|---|---|
| reachability probe (scratch slot, later removed) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest probeSeparators` | `probe-1.log` … `probe-3.log` | 0 |
| RED build (test in, fix out) | `cmake --build build --target NoteEditorTest -j4` | `build-6-red.log` | 0 |
| RED run | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `test-3-red.log` | **1** |
| GREEN build | `cmake --build build --target NoteEditorTest -j4` | `build-7-green.log` | 0 |
| GREEN run | same `./NoteEditorTest …` | `test-4-green.log` | **0** |
| family build | `cmake --build build --target zene NoteEditorFlTest NoteEditorStepInputTest -j4` | `build-8-targets.log` | 0 |
| family run | `cd build/tests && ctest -R 'NoteEditor' --output-on-failure` | `test-6-family.log` | 8 † |
| 4b: patch out | `git diff -- src/gui/noteeditor/NoteEditorToolbar.cpp > …/fix.patch` | `fix.patch` | 0 |
| 4b: reverse | `git apply -R …/fix.patch` | — | 0 |
| 4b: rebuild | `cmake --build build --target zene NoteEditorTest -j4` | `build-9-reverted.log` | 0 |
| 4b: run reverted | `./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `test-7-reverted.log` | **1** (FAIL: `controllerLane` `""`, expected `"cc:1"`, `NoteEditorTest.cpp(1244)`) |
| 4b: re-apply | `git apply …/fix.patch` | — | 0 |
| 4b: rebuild | `cmake --build build --target zene NoteEditorTest -j4` | `build-10-restored.log` | 0 |
| 4b: run restored | same `./NoteEditorTest …` | `test-9-restored.log` | **0** (4 passed) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 …/gui-lane-chooser.py . build/zene …/ui-harness` | `gui-harness-1.log` | **0** (6 checks ok) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | **0** (8 PASS, `RESULT: PASS`) |

† `test-6-family.log`: `NoteEditorTest`, `NoteEditorFlTest`, `NoteEditorStepInputTest` all **Passed**;
`ControlNoteEditor` **Failed** on one check that is not this bug: `a real instrument is available for the
conversion (devices=[])`. It fails the same way on the un-fixed binary of the 4b run
(`test-8-reverted-control.log`, EXIT=8, same `devices=[]`), so it is this build tree's empty plugin scan,
not the change. Earlier `test-5-family.log` (before `NoteEditorFlTest` / `NoteEditorStepInputTest` were
built) shows the same failure.

RED and GREEN are the same binary target and the same filter; only the product hunk differs.

## GUI evidence (`src/gui` change)

`ui-harness/lane-chooser-controller-cc1.png`, sha256
`73c711ce4b154777f778e88ad707d05be5bd4ced147488a4b48aa7e24d1e72c1`: the note editor's lane chooser, under
the keys, reads **"Mod wheel (CC 1)"** and the CC 1 curve is drawn below the notes — the field on the
controller lane it reports (the state a separator jump used to destroy).
`ui-harness/lane-chooser-note-pan.png`, sha256
`5fa0e47a367e5044de1d3470c584043899741d8bae3b36d8cf7ca08dbb2d53d7`: the same field reading **"Pan"** with
the pan lane (L 100 / C / R 100) under the notes, after the note lane replaced the curve. Both were driven
through `window.note_editor_set` — the command the chooser's own items run — and captured with the
product's `window.screenshot`; I opened both images and read the chooser's text in them.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted (`git apply -R fix.patch`, rebuild `build-9-reverted.log` EXIT=0): `test-7-reverted.log`
   EXIT=**1**, `FAIL! … theLaneChooserIgnoresItsSeparators() Actual "" Expected "cc:1"`.
   Restored (`git apply fix.patch`, rebuild `build-10-restored.log` EXIT=0): `test-9-restored.log`
   EXIT=**0**, 4 passed. The same RED/GREEN pair is in `test-3-red.log` (EXIT=1) and `test-4-green.log`
   (EXIT=0).
2. **The test is deterministic — no wall-clock timing, sleeps or races.** It reads the item the box adds
   itself (`firstSeparator`: the first index whose `itemData` is invalid) and drives the widget's own
   signal with `QComboBox::setCurrentIndex`; the companion test injects a `QWheelEvent` with a fixed
   `-120` angle delta and uses `QTest::keyClick`, then compares the current index and the editor's state
   synchronously. No `qWait`, no timer, no worker thread; the handler runs in the calling thread, so the
   assertions run after it has returned.
3. **The fix is at the cause and complete; every caller and sibling checked.** The cause was the
   unvalidated `itemData` read in the handler (`NoteEditorToolbar.cpp:388-394` before the fix), and the
   guard sits on that read. Callers of the same state — `setLane` (`NoteEditor.cpp:317`),
   `setControllerLane` (`:344`), `window.note_editor_set` (`ControlCommandsNoteEditor.cpp:93-96`, `:108`)
   — all pass a lane number or a controller id and reach `findData`, never a separator index; the guard
   leaves each of them unchanged. The grid chooser (`NoteEditorToolbar.cpp:262`) has no separator. The
   other string item type is still handled by the unchanged `QString` branch.
4. **No collateral damage.** No save/load, model or command is touched: the diff is one GUI lambda and a
   test, and the lane is view state, so old projects load and render as before (the parser and the file
   format are untouched). The guard is `!isValid()` and rejects only items that carry no data — the 140
   real items (`type 2` int and `type 10` QString, `probe-3.log`) all still pass it; `Velocity` is
   `QVariant(0)` and stays valid. The ordinary path is asserted by
   `theLaneChooserKeysAndWheelStepOverTheSeparators` (PASS in `test-6-family.log`), which crossed the
   separator with the keys and the wheel after the fix.
5. Not applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
6. **Realtime, undo, commands.** No audio-thread code in the diff: the changed lines run in a widget's
   `currentIndexChanged` lambda on the GUI thread (no allocation, lock, wait, I/O or log added; the
   `QVariant` read was already there). No command was added and no undo record is created — the lane is
   view state, so undo stays as it was (the family run's undo cases pass). The command snapshot is
   untouched (no `ControlCommands*` file in the diff).

## Other findings

- `ControlNoteEditor` fails in this build tree (`a real instrument is available for the conversion,
  devices=[]`) with and without this change (`test-6-family.log`, `test-8-reverted-control.log`): the
  instance's plugin scan lists no loadable instrument. Not this bug; left alone.
- FYI, not changed: `NoteEditor::setLane` (`NoteEditor.cpp:317`) calls `m_laneBox->setCurrentIndex`
  without a `QSignalBlocker`, unlike `setControllerLane`, so the handler re-enters once and terminates on
  the equal-index check. It is unchanged by this fix and the re-entry is harmless.

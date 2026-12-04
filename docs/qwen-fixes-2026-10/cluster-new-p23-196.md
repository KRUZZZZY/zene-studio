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

## Round 2 — what the review asked for, and what changed

Round 1 was sent back as **test-proves-nothing** on the GUI proof: the two pictures came from the control-socket
driver, which reached the chooser only through `window.note_editor_set` for ordinary lanes and never drove a
separator index. This round adds the GUI capture harness the review asked for,
`tests/src/gui/NoteEditorLaneChooserCaptureTest.cpp`, which runs the **real `GuiApplication` and main window**
(the pattern of `tests/src/gui/InspectorAddInsertCaptureTest.cpp` and `TrackManagerCpuColumnCaptureTest.cpp`),
opens a clip with a CC 1 curve, takes the **lane chooser widget's own current index** onto the separator's item
— the index change the handler guards — and renders the state the handler leaves with the product's
**`window.screenshot`** command (`src/gui/ControlCommandsShell.cpp:393-427`, the command the control socket
serves). Its assertions are the machine-checkable half: a `QSignalSpy` on `currentIndexChanged` must see exactly
that one emission, and then the editor must still report `cc:1` and the box must be back on the `cc:1` item and
render exactly as it did before the jump. The two PNGs of that run are **byte-identical**
(sha256 `a69fc5fcd3832a5b5e1765998de1738420409fd629b0a82609ddd418b0c25e36` both) — the jump left the whole
rendered window unchanged. Reverted, the same harness fails and its "after" picture shows the defect
(chooser on **Velocity**, the curve gone). The round-1 socket-driver picture of an ordinary lane is kept below
as a secondary check that the ordinary paths still work; it is no longer the fix's GUI proof.

## What is real and what is not

Measured on this box with a scratch probe slot in `NoteEditorTest` (round-1 logs `probe-1.log` … `probe-3.log`;
the slot was removed before the commit — it is not in the diff):

- A separator carries **no data** and its item is **disabled**: item 9 `text "" type 0 (UnknownType)
  valid false enabled false selectable false`; item 10 is `Mod wheel (CC 1)` with `type 10 (QString)`.
  So `itemData(9)` is invalid and `data.toInt()` is 0 — `NoteLane::Velocity` (`include/NoteLanes.h:46`).
- **The finding's keyboard trigger does not reproduce on Qt 6.12.** Qt's own navigation skips the disabled item
  in every gesture driven: closed box `Key_Down` from index 8 → 10 and `Key_Up` 12 → 11; a wheel notch from 8
  → 10; `End` → 141, `Home` → 0, `PageDown` → 1; the open popup's view goes 8 → 10 → 11 → 12 → 13 and
  `End` → 141; a real mouse click on the separator's row (`QRect(0,25 259x2)`) leaves the box at 8.
- **The defect is real at the widget's data contract**: `setCurrentIndex(9)` — the combo's public
  current-index API, which emits the very signal the finding names — runs the handler with the invalid data and
  silently moves the editor from `Repeats` to `Velocity` **and clears the open controller lane**
  (`probe-3.log`: `direct index 9 → index 0 text "Velocity" lane 0 cc ""`; round 2's reverted capture,
  `test-2-capture-reverted.log`: `separator index 9 emitted 1 change(s); the editor reports  and the box is on 0
  Velocity`). The product's own test already steps around that: `NoteEditorTest.cpp:1127` skips items with empty
  text, "a separator between the lane groups", so an unguarded index there was known to be wrong.

That is the verdict: the handler read data it never validated, and the state change it makes on those items is
wrong (a lane the user did not choose, and a lost controller curve); the fix is the guard the finding asks for.

## The fix (at the cause)

`src/gui/noteeditor/NoteEditorToolbar.cpp:386-401` — the item's data is read first; an item with no data is not
a lane change, so the state is left alone and the box is put back on the item that shows it through the one
function that owns that mapping, `NoteEditor::setControllerLane` (`src/gui/noteeditor/NoteEditor.cpp:344`, whose
`setCurrentIndex` is behind a `QSignalBlocker`):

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

Siblings and callers checked (all set the index from `findData`, never a separator index, so the guard rejects
nothing they use): `NoteEditor::setLane` (`NoteEditor.cpp:317`), `NoteEditor::setControllerLane` (`:344`), the
socket path `window.note_editor_set` (`src/gui/ControlCommandsNoteEditor.cpp:93-96`, `:108`). The grid chooser
beside it (`NoteEditorToolbar.cpp:262-263`) adds ten int items and no separator (`insertSeparator` is called
only at `:356` and `:362`), so it needs no guard.

## The tests

- `tests/src/gui/NoteEditorTest.cpp` (helper `firstSeparator` at `:89`) — `theLaneChooserIgnoresItsSeparators`
  (`:1234`), the interface-free regression: a controller lane is open (`cc:1`), then a separator index is set;
  the controller lane must still be `cc:1` and the box must sit on the item that shows it; then `Pan` is open and
  a separator index is set: the lane must still be `Pan`. `theLaneChooserKeysAndWheelStepOverTheSeparators`
  (`:1256`) is the path beside it: `Key_Down` / `Key_Up` / one wheel notch step over the separator and back.
- `tests/src/gui/NoteEditorLaneChooserCaptureTest.cpp` — `aSeparatorIndexLeavesTheLaneAndTheChooserAsTheyWere`,
  the GUI capture harness of round 2 (real main window, the widget's own index change, `window.screenshot`).

## Commands and exit codes

Round-1 logs are in `…/runs/new-p23-196.r1/logs/`, round-2 logs in `…/runs/new-p23-196.r2/logs/` (referenced as
`R1/`, `R2/` below).

| what | command | log | EXIT |
|---|---|---|---|
| reachability probe (scratch slot, removed) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest probeSeparators` | `R1/probe-1.log` … `-3.log` | 0 |
| R1 RED / GREEN (interface-free test) | `build --target NoteEditorTest`, then `./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `R1/test-3-red.log` / `R1/test-9-restored.log` | 1 / 0 |
| reconfigure for the new target | `cmake --build build --target NoteEditorTest` (Make runs cmake for the changed `tests/CMakeLists.txt`) | `R2/build-2-reconfigure.log` | 0 |
| build the capture harness | `cmake --build build --target NoteEditorLaneChooserCaptureTest -j4` | `R2/build-3.log` | 0 |
| capture, fix in | `cd build/tests && QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=R2/captures-fixed ./NoteEditorLaneChooserCaptureTest` | `R2/test-1-capture-fixed.log` | **0** |
| 4b: patch out | `git diff 8e48d6bd35..HEAD -- src/gui/noteeditor/NoteEditorToolbar.cpp > R2/fix.patch` | `R2/fix.patch` | 0 |
| 4b: reverse | `git apply -R R2/fix.patch` | — | 0 |
| 4b: rebuild reverted | `cmake --build build --target NoteEditorTest NoteEditorLaneChooserCaptureTest -j4` | `R2/build-4-reverted.log` | 0 |
| 4b: capture reverted | `… QWEN_CAPTURE_DIR=R2/captures-reverted ./NoteEditorLaneChooserCaptureTest` | `R2/test-2-capture-reverted.log` | **1** |
| 4b: regression reverted | `./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `R2/test-3-reverted.log` | **1** |
| 4b: restore | `git apply R2/fix.patch` | — | 0 |
| 4b: rebuild restored | `cmake --build build --target NoteEditorTest NoteEditorLaneChooserCaptureTest -j4` | `R2/build-5-restored.log` | 0 |
| 4b: capture restored | same capture command | `R2/test-4-capture-green.log` | **0** |
| 4b: regression restored | same test command | `R2/test-5-regression-green.log` | **0** |
| family run | `cd build/tests && ctest -R "NoteEditor" --output-on-failure` | `R2/test-6-family.log` | 8 † |
| gates (untracked file) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `R2/gates-1.log` | 1 (fork-sources, all-sources: the new file was still untracked) |
| gates (registered) | same | `R2/gates-2.log` | **0** (`RESULT: PASS`, 8 PASS) |

† `R2/test-6-family.log`: `NoteEditorTest`, `NoteEditorFlTest`, `NoteEditorStepInputTest` and
`NoteEditorLaneChooserCaptureTest` all **Passed**; `ControlNoteEditor` **Failed** on one check that is not this
bug: `a real instrument is available for the conversion (devices=[])`. It fails identically on the un-fixed
binary (`R1/test-8-reverted-control.log`, EXIT=8), so it is this build tree's empty plugin scan.

## GUI evidence

`R2/captures-fixed/lane-chooser-after-separator.png`, sha256
`a69fc5fcd3832a5b5e1765998de1738420409fd629b0a82609ddd418b0c25e36`: the real main window after the lane chooser
was taken to the separator's index — the Note Editor's lane chooser reads **"Mod wheel (CC 1)"** and the CC 1
curve is still drawn under the notes. Its twin `lane-chooser-before-separator.png` has the **same sha256**: the
interaction left the rendered state exactly as it was, which is what the guard is for. The log line that proves
the interaction happened: `separator index 9 emitted 1 change(s); the editor reports cc:1 and the box is on 10
Mod wheel (CC 1)`.
`R2/captures-reverted/lane-chooser-after-separator.png`, sha256
`8b10a1a1a88f6d8f50778dc67d749e2806437d521fe3210904a7318871ff5e`: the same harness with the product hunk
reverted — the chooser reads **"Velocity"**, the curve is gone, and the test fails at
`NoteEditorLaneChooserCaptureTest.cpp(154)`. I opened all three images and read the chooser's text in them.
Secondary (round 1, still valid): the control-socket driver's pictures
`R1/ui-harness/lane-chooser-controller-cc1.png` and `…-note-pan.png` show the field on a controller lane and on
`Pan` through `window.note_editor_set`.

## Self-check

1. **Both tests FAIL with the product change reverted and PASS with it.** Reverted (`git apply -R R2/fix.patch`,
   rebuild `R2/build-4-reverted.log` EXIT=0): the capture harness `R2/test-2-capture-reverted.log` EXIT=**1**
   (`Actual "" Expected "cc:1"`, `NoteEditorLaneChooserCaptureTest.cpp(154)`); the interface-free regression
   `R2/test-3-reverted.log` EXIT=**1** (`NoteEditorTest.cpp(1244)`). Restored (`git apply R2/fix.patch`, rebuild
   `R2/build-5-restored.log` EXIT=0): `R2/test-4-capture-green.log` EXIT=**0** and
   `R2/test-5-regression-green.log` EXIT=**0**. Round-1's pair (`R1/test-3-red.log` EXIT=1, `R1/test-9-restored.log`
   EXIT=0) is the same result on the earlier binary.
2. **Deterministic — no wall-clock timing, sleeps or races.** The seam is the widget itself: the tests read the
   separator index out of the model the box builds (`firstSeparator` — the first item whose `itemData` is
   invalid) and drive the product signal with `QComboBox::setCurrentIndex`; `QSignalSpy` counts the emissions and
   the assertions run after the handler returned, in the calling thread. The wheel case injects a fixed `-120`
   angle delta; the capture harness renders synchronously with `window.screenshot` after the index change and
   compares the box's own rendering byte-for-byte. No `qWait`, no timer, no worker thread, no sleep.
3. **At the cause and complete; callers and siblings checked.** The cause was the unvalidated `itemData` read in
   the handler (`NoteEditorToolbar.cpp:388-394` before the fix) and the guard sits on that read. Every path that
   sets this chooser's index — `setLane` (`NoteEditor.cpp:317`), `setControllerLane` (`:344`),
   `window.note_editor_set` (`ControlCommandsNoteEditor.cpp:93-96`, `:108`) — passes a lane number or a
   controller id through `findData` and cannot name a separator, so the guard changes none of them (the capture
   harness and the interface-free test drive both of those paths before the jump). The grid chooser
   (`NoteEditorToolbar.cpp:262`) has no separator; the `QString` branch is untouched.
4. **No collateral damage.** The diff touches no save/load, model or command: one GUI lambda, two test files and
   their registration. The lane is view state, so old projects load and render as before, and the guard rejects
   only items that carry no data — the 140 real items (`type 2` int, `type 10` QString, `R1/probe-3.log`) all
   still pass it, `Velocity` (`QVariant(0)`) included. The ordinary path is asserted by
   `theLaneChooserKeysAndWheelStepOverTheSeparators` and by the capture harness's setup
   (`window.note_editor_set` on `cc:1`), both green in `R2/test-6-family.log`.
5. Not applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
6. **Realtime, undo, commands.** No audio-thread code in the diff: the changed lines run in a widget's
   `currentIndexChanged` lambda on the GUI thread (no allocation, lock, wait, I/O or log added; the `QVariant`
   read was already there). No command was added and no undo record is created — the lane is view state, so undo
   is unchanged. The command snapshot is untouched (no `ControlCommands*` file in the diff); the capture harness
   only *invokes* the existing `window.screenshot` and `window.get_state`.
7. **GUI harness run and artifacts.** Driver: `tests/src/gui/NoteEditorLaneChooserCaptureTest.cpp`, run as
   `cd build/tests && QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=R2/captures-fixed ./NoteEditorLaneChooserCaptureTest`
   — EXIT=0, `Totals: 3 passed, 0 failed` (`R2/test-1-capture-fixed.log`), and in the ctest family,
   `NoteEditorLaneChooserCaptureTest ... Passed` (`R2/test-6-family.log`). Screenshots with their sha256 are
   under "GUI evidence" and in the proof manifest.

## Other findings

- `ControlNoteEditor` fails in this build tree (`a real instrument is available for the conversion, devices=[]`)
  with and without this change (`R2/test-6-family.log`, `R1/test-8-reverted-control.log`): the instance's plugin
  scan lists no loadable instrument. Not this bug; left alone.
- The first gate run of this round (`R2/gates-1.log`) failed `fork-sources` and `all-sources-reproduce` only
  because the new test file was untracked while `tests/all-sources.txt` already named it; after `git add` the same
  command passes (`R2/gates-2.log`). No gate, list or limit was changed.
- FYI, not changed: `NoteEditor::setLane` (`NoteEditor.cpp:317`) calls `m_laneBox->setCurrentIndex` without a
  `QSignalBlocker`, unlike `setControllerLane`, so the handler re-enters once and terminates on the equal-index
  check. It is unchanged by this fix and the re-entry is harmless.

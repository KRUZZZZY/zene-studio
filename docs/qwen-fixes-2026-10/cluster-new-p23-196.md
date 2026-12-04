FIXED

# cluster new-p23-196 — the lane chooser did not guard its separator items

Luna's patrol pointed at `src/gui/noteeditor/NoteEditorToolbar.cpp:310` ("a separator selection would call
`setLane` with data.toInt() 0"), confidence low, trigger "keyboard navigation lands on a separator".
The line has moved: the lane chooser is built by `NoteEditor::buildLaneChooser`
(`src/gui/noteeditor/NoteEditorToolbar.cpp:351-401`), which appends the nine note lanes (`:354`, int data —
`Velocity` is 0), `insertSeparator` (`:356`), the eight named controllers (`:360`, QString data),
`insertSeparator` (`:362`), then CC 0..127 (`:366`). The handler was:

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

## Round 3 — the evidence shape the review asked for (the product diff is untouched)

Round 2's manifest carried hashes that did not match the files it named (two captures overwrote one another
between runs, and the recorded values were typed by hand). Round 3 changes only the capture harness and this
report; the product fix is the same hunk as rounds 1-2.

- **The artifact is the note editor's own crop, not the whole window** — `QWidget::grab()` of the `NoteEditor`
  panel. Nothing that moves on its own (transport, CPU meter) is in it, so the picture is about the field the
  fix guards. A whole-window `window.screenshot` (`src/gui/ControlCommandsShell.cpp:393`, the command the
  control socket serves) is still written beside it for context and is never used as an oracle.
- **Each variant has its own basename**: `<variant>-before.png`, `<variant>-after.png`, `<variant>-window.png`,
  and its own directory, so a later run cannot overwrite an earlier one.
- **The harness writes `manifest.json`** from the bytes it just wrote (`path`, `bytes`, `sha256` per file, plus
  `variant`, `separator_index`, `emission_count`, `emissions`, and the state each picture shows:
  `editor_lane`, `editor_controller_lane`, `chooser_index`, `chooser_text`). No hash in this report or in the
  proof manifest is typed: they are quoted from these manifests or computed by the tool that reads them.
- **In-test determinism assertion**: every state is rendered twice in the same run and
  `QCOMPARE(cropOf(editor), before/after)` fails on any byte difference, so a capture that drifts fails the
  test instead of becoming evidence. Six fixed runs produced one identical crop (below).
- **The reverted control was captured in this session with the same harness source** (only the product hunk
  reversed and rebuilt), so the fixed crop is contrasted against `chooser_text: "Velocity"`, curve gone.
- **Evidence retained and verified**: the capture directories live under this run's log folder, and
  `sha256sum -c evidence/SHA256SUMS` (28 entries: every PNG plus every `manifest.json`) exits 0.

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
- **The defect is real at the widget's data contract**: the combo's public current-index API emits the very
  signal the finding names, and on a separator's index the handler reads the missing data as lane 0 — round 3's
  reverted control records exactly that (`captures/reverted/manifest.json`: `"chooser_text": "Velocity"`,
  `"editor_controller_lane": ""`, `"chooser_index": 0`). The product's own test already steps around it:
  `NoteEditorTest.cpp:1127` skips items with empty text, "a separator between the lane groups".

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
  the GUI capture harness: real `GuiApplication` and main window, the widget's own index change onto the
  separator, a `QSignalSpy` on the emission, the note editor's crop captured twice per state, and
  `manifest.json`.

## Commands and exit codes

Round-1 logs: `…/runs/new-p23-196.r1/logs/` (`R1/`), round 2: `…r2/logs/` (`R2/`), this round:
`…/runs/new-p23-196.r3/logs/` (`R3/`).

| what | command | log | EXIT |
|---|---|---|---|
| reachability probe (scratch slot, removed) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./NoteEditorTest probeSeparators` | `R1/probe-1.log` … `-3.log` | 0 |
| R1 RED / GREEN (interface-free test) | `build --target NoteEditorTest`, then `./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `R1/test-3-red.log` / `R1/test-9-restored.log` | 1 / 0 |
| R3: build the harness | `cmake --build build --target NoteEditorLaneChooserCaptureTest -j4` | `R3/build-1.log` | 0 |
| R3: fixed variant, five runs | `cd build/tests && for i in 1..5: QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=R3/captures/fixed-$i QWEN_CAPTURE_VARIANT=fixed ./NoteEditorLaneChooserCaptureTest` | `R3/test-1..5-capture-fixed.log` | 0, 0, 0, 0, 0 |
| 4b: patch out | `git diff 8e48d6bd35..HEAD -- src/gui/noteeditor/NoteEditorToolbar.cpp > R3/fix.patch` | `R3/fix.patch` | 0 |
| 4b: reverse | `git apply -R R3/fix.patch` | — | 0 |
| 4b: rebuild reverted | `cmake --build build --target NoteEditorTest NoteEditorLaneChooserCaptureTest -j4` | `R3/build-2-reverted.log` | 0 |
| 4b: capture reverted | `cd build/tests && … QWEN_CAPTURE_DIR=R3/captures/reverted QWEN_CAPTURE_VARIANT=reverted ./NoteEditorLaneChooserCaptureTest` | `R3/test-6-capture-reverted.log` | **1** |
| 4b: regression reverted | `./NoteEditorTest theLaneChooserIgnoresItsSeparators theLaneChooserKeysAndWheelStepOverTheSeparators` | `R3/test-7-reverted-regression.log` | **1** |
| 4b: restore | `git apply R3/fix.patch` | — | 0 |
| 4b: rebuild restored | `cmake --build build --target NoteEditorTest NoteEditorLaneChooserCaptureTest -j4` | `R3/build-3-restored.log` | 0 |
| 4b: capture restored (variant `fixed`, run 6) | same capture command into `R3/captures/fixed-6` | `R3/test-8-capture-green.log` | **0** |
| 4b: regression restored | same test command | `R3/test-9-regression-green.log` | **0** |
| family run | `cd build/tests && ctest -R "NoteEditor" --output-on-failure` | `R3/test-10-family.log` | 8 † |
| evidence check | `cd R3 && sha256sum -c evidence/SHA256SUMS` | 28 lines, every one `OK` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `R3/gates-1.log` | **0** (`RESULT: PASS`, 8 PASS) |

† `R3/test-10-family.log`: `NoteEditorTest`, `NoteEditorFlTest`, `NoteEditorStepInputTest` and
`NoteEditorLaneChooserCaptureTest` all **Passed**; `ControlNoteEditor` **Failed** on one check that is not this
bug: `a real instrument is available for the conversion (devices=[])`, the same failure it shows on the un-fixed
binary (`R1/test-8-reverted-control.log`, EXIT=8).

## GUI evidence

The proof the index moved is the harness's own line, from `R3/test-1-capture-fixed.log` (identical in
`R3/test-8-capture-green.log`):

```
variant fixed - separator index 9 emitted 1 change(s); the editor reports cc:1 and the box is on 10 Mod wheel (CC 1)
```

The artifact record is the harness's `manifest.json`, quoted from the file (reformatted for this page; every
value is copied from it) — `R3/captures/fixed-1/manifest.json`:

```json
{
    "chooser_index": 10,
    "chooser_text": "Mod wheel (CC 1)",
    "editor_controller_lane": "cc:1",
    "editor_lane": "velocity",
    "emission_count": 1,
    "emissions": [9],
    "files": [
        {"bytes": 20885, "name": "fixed-before.png", "path": "R3/captures/fixed-1/fixed-before.png", "sha256": "b9f3202bb3bb0a2393d4d130f094ae543e710c999a652a360d8e211c81f2e2ba"},
        {"bytes": 20885, "name": "fixed-after.png",  "path": "R3/captures/fixed-1/fixed-after.png",  "sha256": "b9f3202bb3bb0a2393d4d130f094ae543e710c999a652a360d8e211c81f2e2ba"},
        {"bytes": 156840, "name": "fixed-window.png", "path": "R3/captures/fixed-1/fixed-window.png", "sha256": "80e1ef5592635d1fac2573457538fcf727b87cfc0f9770b47266b380f7390ad3"}
    ],
    "separator_index": 9,
    "variant": "fixed"
}
```

(`path` is shortened to `R3/…` here; the file holds the absolute path.) And the reverted control, same harness
source, product hunk reversed — `R3/captures/reverted/manifest.json`:

```json
{
    "chooser_index": 0,
    "chooser_text": "Velocity",
    "editor_controller_lane": "",
    "editor_lane": "velocity",
    "emission_count": 1,
    "emissions": [9],
    "files": [
        {"bytes": 20885, "name": "reverted-before.png", "path": "R3/captures/reverted/reverted-before.png", "sha256": "b9f3202bb3bb0a2393d4d130f094ae543e710c999a652a360d8e211c81f2e2ba"},
        {"bytes": 20285, "name": "reverted-after.png",  "path": "R3/captures/reverted/reverted-after.png",  "sha256": "c949b3e361d7eeeb35f9e947e1dc67cda7f6315c27741e5bd83fd6d1bac0d96d"},
        {"bytes": 156175, "name": "reverted-window.png", "path": "R3/captures/reverted/reverted-window.png", "sha256": "5feba7cc0d97f8b39ab26441cf4b0a822c92ac51a7f65350daaa2c543b0d2b00"}
    ],
    "separator_index": 9,
    "variant": "reverted"
}
```

What the two crops show, read in the images themselves: `fixed-after.png` has the lane chooser reading
**"Mod wheel (CC 1)"** with the CC 1 ramp drawn in the lane; `reverted-after.png` has it reading **"Velocity"**
with the notes' velocity stems and no curve. The fixed harvest is deterministic: the six fixed runs
(`captures/fixed-1` … `fixed-6`) have one `fixed-after.png` hash, `b9f3202b…`, and each run asserts its own
double capture. `R3/evidence/SHA256SUMS` lists all 28 files and `sha256sum -c` passes on every one.

## Self-check

1. **Both tests FAIL with the product change reverted and PASS with it.** Reverted (`git apply -R R3/fix.patch`,
   rebuild `R3/build-2-reverted.log` EXIT=0): the capture harness `R3/test-6-capture-reverted.log` EXIT=**1**
   (`Actual "" Expected "cc:1"`, `NoteEditorLaneChooserCaptureTest.cpp(181)`), and the interface-free regression
   `R3/test-7-reverted-regression.log` EXIT=**1** (`NoteEditorTest.cpp(1244)`). Restored (`git apply R3/fix.patch`,
   rebuild `R3/build-3-restored.log` EXIT=0): `R3/test-8-capture-green.log` EXIT=**0** and
   `R3/test-9-regression-green.log` EXIT=**0**. The same pair is in `R1/test-3-red.log` (1) and
   `R1/test-9-restored.log` (0).
2. **Deterministic — no wall-clock timing, sleeps or races.** The seam is the widget: the tests read the
   separator index out of the model the box builds (`firstSeparator` — the first item whose `itemData` is
   invalid) and drive the product signal with `QComboBox::setCurrentIndex`; `QSignalSpy` records the emission
   and the assertions run after the handler returned, in the calling thread. Every captured state is rendered
   twice and compared in the test, the crop excludes the transport and the CPU meter, and six separate runs
   produced one identical crop. The wheel case injects a fixed `-120` angle delta. No `qWait`, timer, sleep or
   worker thread.
3. **At the cause and complete; callers and siblings checked.** The cause was the unvalidated `itemData` read in
   the handler (`NoteEditorToolbar.cpp:388-394` before the fix) and the guard sits on that read. Every path that
   sets this chooser's index — `setLane` (`NoteEditor.cpp:317`), `setControllerLane` (`:344`),
   `window.note_editor_set` (`ControlCommandsNoteEditor.cpp:93-96`, `:108`) — passes a lane number or a
   controller id through `findData` and cannot name a separator, so the guard changes none of them (both paths
   run before the jump in the harness and in the interface-free test). The grid chooser
   (`NoteEditorToolbar.cpp:262`) has no separator; the `QString` branch is untouched.
4. **No collateral damage.** The diff touches no save/load, model or command: one GUI lambda, two test files and
   their registration. The lane is view state, so old projects load and render as before, and the guard rejects
   only items that carry no data — the 140 real items (`type 2` int, `type 10` QString, `R1/probe-3.log`) all
   still pass it, `Velocity` (`QVariant(0)`) included. The ordinary path is asserted by
   `theLaneChooserKeysAndWheelStepOverTheSeparators` and by the harness's setup
   (`window.note_editor_set` on `cc:1`), both green in `R3/test-10-family.log`.
5. Not applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
6. **Realtime, undo, commands.** No audio-thread code in the diff: the changed lines run in a widget's
   `currentIndexChanged` lambda on the GUI thread (no allocation, lock, wait, I/O or log added; the `QVariant`
   read was already there). No command was added and no undo record is created — the lane is view state, so undo
   is unchanged. The command snapshot is untouched (no `ControlCommands*` file in the diff); the harness only
   invokes the existing `window.screenshot`, `window.get_state`, `clip.controllers_set` and
   `window.note_editor_set`.
7. **GUI harness, command, exit code, artifacts.** `tests/src/gui/NoteEditorLaneChooserCaptureTest.cpp`, built
   with `R3/build-1.log` (EXIT=0) and run as
   `cd build/tests && QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=R3/captures/fixed-1 QWEN_CAPTURE_VARIANT=fixed ./NoteEditorLaneChooserCaptureTest`
   — EXIT=0, `Totals: 3 passed, 0 failed` (`R3/test-1-capture-fixed.log`), and in the ctest family,
   `NoteEditorLaneChooserCaptureTest ... Passed` (`R3/test-10-family.log`). The pictures are named with their
   `sha256` by the harness's `manifest.json` (quoted above), and the run's evidence is retained under
   `R3/captures/` with `R3/evidence/SHA256SUMS` verified by `sha256sum -c` (EXIT=0).
8. **Proof fits the claim.** The screenshots in the proof manifest are the manifest-records of the files at those
   paths, generated by reading `manifest.json` and re-hashing the files (not typed), and the review's mismatch is
   gone: the checker's computed hashes and the recorded ones agree, as `sha256sum -c evidence/SHA256SUMS` shows
   for every one of the 28 entries.

## Other findings

- `ControlNoteEditor` fails in this build tree (`a real instrument is available for the conversion, devices=[]`)
  with and without this change (`R3/test-10-family.log`, `R1/test-8-reverted-control.log`): the instance's plugin
  scan lists no loadable instrument. Not this bug; left alone.
- `NoteEditor::setLane` (`NoteEditor.cpp:317`) calls `m_laneBox->setCurrentIndex` without a `QSignalBlocker`,
  unlike `setControllerLane`, so the handler re-enters once and terminates on the equal-index check. It is
  unchanged by this fix and the re-entry is harmless.

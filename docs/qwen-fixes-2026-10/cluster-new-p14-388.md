FIXED

# Cluster new-p14-388 — LCD spin-box accessible values disagree with displayed values

## The finding is REAL

`src/gui/AccessibleWidgets.cpp:300-309` (pre-fix numbering; `lcdText()` at `:302-305`) reads the shown value
for `LcdSpinBox` as `model()->value() + lcd->displayOffset()` — the number `LcdSpinBox::update()`
(`src/gui/widgets/LcdSpinBox.cpp:65-70`) paints (`setValue(model()->value() + m_displayOffset)`). But
`ValueControl`, the `QAccessibleValueInterface` for the same widget (`valueControl()`,
`src/gui/AccessibleWidgets.cpp:269-272`), reported the raw model value and wrote it straight back:

- `currentValue()` returned `m->value<float>()` (pre-fix `:156`);
- `maximumValue()` / `minimumValue()` returned the raw bounds (pre-fix `:157-158`);
- `setCurrentValue()` called `model->setValue(number)` (pre-fix `:167`).

With a nonzero display offset — the mixer's channel number is the product case: `MixerChannelView` sets offset
1 so channel 0 displays as 1 — model value 60 with offset 1 shows `61`, the value interface reported `60`,
and setting the interface to `61` stored model `61`, which displays as `62`. The existing test
`theOtherControlsSayWhatTheyAre` (`tests/src/gui/KnobKeyboardTest.cpp:984-988`) already asserted the offset is
in the shown text ("6" for model 5, offset 1) but never read the value interface, so the split went unseen.

`LcdFloatSpinBox` has a dead `m_displayOffset` member (`include/LcdFloatSpinBox.h:84`, initialised 0 at
`src/gui/widgets/LcdFloatSpinBox.cpp:62,76`, never read or written elsewhere, no accessor) and its `update()`
(`:138-167`) paints the raw model value; `lcdText()` likewise reads the raw value for it
(`src/gui/AccessibleWidgets.cpp:306-308`). So only `LcdSpinBox` carries a real offset, and the fix keys off
`LcdSpinBox::displayOffset()` (`include/LcdSpinBox.h:52-61`), which is 0 for every other `ValueControl`
widget (knob, fader, float LCD, bar editor).

## The fix

`src/gui/AccessibleWidgets.cpp:156-159` — `currentValue()`, `maximumValue()` and `minimumValue()` add
`displayOffset()`; `minimumStepSize()` is unchanged (a step is a delta, unaffected by a translation).
`src/gui/AccessibleWidgets.cpp:161-169` — `setCurrentValue()` subtracts the offset before storing, keeping the
existing non-numeric rejection (`value.toFloat(&converted)`). The helper at `:190-195` returns the
`LcdSpinBox` display offset, 0 for any other widget, so knobs, faders and float LCDs behave exactly as before.
`.cpp` only: no header change, no new product file, `src/gui/AccessibleWidgets.cpp` is already registered in
`tests/fork-sources.txt:2411`, so no registration edit is needed.

Siblings checked: `ValueAnnouncer::announce()` (`src/gui/AccessibleWidgets.cpp:96-113`) sends
`value->currentValue()` in its `QAccessibleValueChangeEvent`, so announcements now carry the shown number too —
the same correction, no separate change. `doAction` increase/decrease steps the model by one step either way
(translation-invariant). `LcdSpinBox::enterValue()` (`src/gui/widgets/LcdSpinBox.cpp:183-202`) and
`MixerChannelLcdSpinBox::enterValue()` (`src/gui/widgets/MixerChannelLcdSpinBox.cpp:84-96`) still prompt with
the raw model bounds — a separate dialog path, not the accessible value interface this finding names; left
unchanged and noted below.

## Regression test

`tests/src/gui/KnobKeyboardTest.cpp`, slot `lcdSpinBoxValueInterfaceMatchesTheDisplayedNumber`,
next to the existing offset-text assertion in `theOtherControlsSayWhatTheyAre`. It builds the finding's own
scenario (model 60, range 0–99, offset 1) and asserts: shown text `61`; `currentValue()` 61;
`minimumValue()` 1; `maximumValue()` 100; `minimumStepSize()` 1; `setCurrentValue(61)` leaves the model at
60; `setCurrentValue(62)` stores model 61 and the text reads `62`; a non-numeric value changes nothing;
`setCurrentValue(200)` clamps through the model to 99 and reports back 100. A second, offset-free LCD
(model 5, 0–100) asserts the unchanged contract: 5/0/100 reported, `setCurrentValue(7)` stores 7.

Round 2 (the send-back was that the round-1 screenshot showed the mixer window but not the accessible
value): the same slot now also builds a real window with the offset `LcdSpinBox` on an
`LcdAccessibleBoard`, drives it through `QAccessibleValueInterface` (read current/min/max, set 61, set 62),
records each result, asserts the field's own painted string (`displayTextForTest()`,
`include/LcdWidget.h:66`) is `62`, and captures the board to `lcd-accessible-offset.png` via the file's
existing `capturePath()` seam. The gated slot `lcdSpinBoxAccessibleProofPicture` writes the same board and
numbers to `$ZENE_GUI_PROOF_DIR` when that variable is set (a no-op otherwise, like the file's other proof
shots) — that is the screenshot in `proof.json`: the LCD cell shows `62` and the lines below are the
interface's own reported and written numbers from the same calls.

## Commands and exit codes

Round-1 logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-388.r1/logs`; round-2 logs (the
screenshot send-back) are in `.../new-p14-388.r2/logs` and are the ones that matter now. Round 2 made no
product-code change — only the test gained the proof board — and re-proved red/green there:

| # | command (from the worktree unless noted) | log (r2) | exit |
|---|------------------------------------------|----------|------|
| R1 | `cmake --build build --target KnobKeyboardTest -j4` (board added) | `build-1.log` | 0 |
| R2 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` (path assertion wrong for the default capture dir) | `test-1.log` | **8** |
| R3 | rebuild + rerun after dropping that assertion | `build-3.log`, `test-3.log` | 0, **0** |
| R4 | `./KnobKeyboardTest lcdSpinBoxValueInterfaceMatchesTheDisplayedNumber lcdSpinBoxAccessibleProofPicture`, then with `ZENE_GUI_PROOF_DIR=<r2 logs>` | `test-named-2.log`, `proof-shot-3.log` | 0, 0 |
| R5 | `git diff c0482f9ec4 HEAD -- src/gui/AccessibleWidgets.cpp > fix.patch` + `git apply -R` + rebuild + ctest | `build-6-red-patched.log`, `test-4-red-patched.log` | 0, 0, 0, **8** |
| R6 | `git apply fix.patch` + rebuild + ctest | `build-7-reapplied.log`, `test-5-green-reapplied.log` | 0, 0, **0** |
| R7 | `ctest -R '^(KnobKeyboardTest\|CanvasKeyboardTest\|AccessibilityWalkTest)$' --output-on-failure` (from `build/tests`) | `test-family.log` | **0** (3/3) |
| R8 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 |
| R9 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-388` (after the round-2 commit) | `submit-2.log` | **0** |

The proof picture (`lcd-accessible-offset.png` in the r2 log folder, sha256
`ddb1bf06ffebd82224cf6d4c510783072b9161088059edd115c843a5be2c3aa1`, opened and checked): an LCD cell
painting `62`, then `LCD shows (model 60 + offset 1): 61  text(Value)=62`,
`accessible currentValue=61 minimumValue=1 maximumValue=100 step=1`,
`setCurrentValue(61) -> model=60  setCurrentValue(62) -> model=61 (shows 62)` and the invariant line —
every number produced by the accessible calls in `refreshLcdBoard()`, not typed in. The round-1 shell
capture (`r1 logs/shots/shell-mix.png`) is superseded by this one and no longer cited as proof.

Round 1 (for the record):

| # | command | log | exit |
|---|---------|-----|------|
| 1 | `cmake --build build --target KnobKeyboardTest -j4` (test written, product unmodified) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | `test-1-red.log` | **8** |
| 3 | `cmake --build build --target zene KnobKeyboardTest -j4` (fix applied) | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R '^KnobKeyboardTest$' --output-on-failure` | `test-2-green.log` | **0** |
| 5 | `git diff -- src/gui/AccessibleWidgets.cpp > .../logs/fix.patch` then `git apply -R .../logs/fix.patch` | `fix.patch` | 0, 0 |
| 6 | `cmake --build build --target zene KnobKeyboardTest -j4` then `ctest -R '^KnobKeyboardTest$' --output-on-failure` | `build-3-red-patched.log`, `test-3-red-patched.log` | 0, **8** |
| 7 | `git apply .../logs/fix.patch`, rebuild, rerun | `build-4-reapplied.log`, `test-4-green-reapplied.log` | 0, 0, **0** |
| 8 | `cmake --build build --target CanvasKeyboardTest AccessibilityWalkTest -j4` then `ctest -R '^(KnobKeyboardTest\|CanvasKeyboardTest\|AccessibilityWalkTest)$' --output-on-failure` | `build-family.log`, `test-family.log` (first attempt: binaries not built, EXIT=8, "Not Run"), `test-family-2.log` | 0, **0** (3/3) |
| 9 | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene .../logs/shots` | `gui-screenshot.log` | 0 |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-388` (pre-commit) | `submit-1-precheck.log` | 1 |
| 12 | same, after the commit | `submit-2.log` | **0** |

The failure at #2, verbatim from `test-1-red.log`:

```
FAIL!  : KnobKeyboardTest::lcdSpinBoxValueInterfaceMatchesTheDisplayedNumber() Compared floats are not the same (fuzzy compare)
   Actual   (value->currentValue().toFloat()): 60 (0x1.ep+5)
   Expected (61.f)                           : 61 (0x1.e8p+5)
   Loc: [../../tests/src/gui/KnobKeyboardTest.cpp(1025)]
Totals: 52 passed, 1 failed, 0 skipped, 0 blacklisted, 2602ms
```

#6 repeated the failure with the product hunk reverse-applied (`EXIT=8`); #7 shows it restored (`EXIT=0`).
The other 52 slots pass in both runs.

Gates (#10), all rows `PASS`: `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures`, `complexity` (no new item in my files), `file-length`
(no new item in my files); `RESULT: PASS`, unpiped `EXIT=0`.

GUI harness (#9, round 1): `PASS: shell control-surface driver (every check held)`, `EXIT=0`
(`gui-screenshot.log`). Superseded in round 2 by the proof picture in the table above, which shows the
accessible read/write results themselves rather than a window that merely contains an LCD.

## Registration

Nothing new to register: `src/gui/AccessibleWidgets.cpp` is already in `tests/fork-sources.txt:2411`
(fork-new, so no `tests/upstream-modifications.txt` entry), and `tests/src/gui/KnobKeyboardTest.cpp` is an
existing test file. The fix is `.cpp`-only; `zene` plus the test binaries were rebuilt.

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Independent first red run before the fix: `test-1-red.log`, `EXIT=8`, failing at
   `KnobKeyboardTest.cpp(1025)` with actual 60 vs expected 61. Patch-revert control: `git diff` of the product
   file to `fix.patch` (`EXIT=0`), `git apply -R` (`EXIT=0`), rebuild (`build-3-red-patched.log`, `EXIT=0`),
   ctest `EXIT=8` (`test-3-red-patched.log`). Restored: `git apply` (`EXIT=0`), rebuild
   (`build-4-reapplied.log`, `EXIT=0`), ctest `EXIT=0` (`test-4-green-reapplied.log`), matching the first
   green run (`test-2-green.log`, `EXIT=0`). The family run (`test-family-2.log`, 3/3) passes with the fix.
   Round 2 re-proved both directions on the extended test: `test-4-red-patched.log` `EXIT=8` with the product
   hunk reverse-applied, `test-5-green-reapplied.log` `EXIT=0` restored (table rows R5–R6).
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
   The seam is the model and the offset themselves: the slot sets `IntModel(60, 0, 99)` and
   `lcd.setDisplayOffset(1)`, then reads and writes through the real `QAccessibleValueInterface`. No timer, no
   `QTest::qWait`, no event-loop wait, no file or network input, no `QSKIP`/`QEXPECT_FAIL`; it runs entirely on
   the GUI thread in-process (the round-2 board's captures are synchronous `grab().save()` calls driven by
   the same assertions, rows R3–R4).
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
   The cause is the split between the shown number (`lcdText()`, `src/gui/AccessibleWidgets.cpp:302-305`,
   and the paint at `src/gui/widgets/LcdSpinBox.cpp:67`) and the value interface. All four accessors plus the
   setter are now offset-consistent (`src/gui/AccessibleWidgets.cpp:156-169,190-195`).
   `minimumStepSize()` deliberately carries no offset (a delta). `ValueAnnouncer` (`:96-113`) reads
   `currentValue()`, so announcements are corrected by the same change. `doAction` stepping is
   translation-invariant. `LcdFloatSpinBox`'s offset member is dead (never read/written, no accessor), so it
   is untouched; every non-LCD `ValueControl` gets offset 0 and is byte-for-byte the old behaviour. The
   keyboard/wheel paths (`applyKeyStep`, `spinKey`) operate on the model directly and already matched the
   display, so they are unchanged.
4. **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
   No limit or new check was added: the non-numeric rejection and the model's own clamping are the existing
   behaviour, asserted in the test (200 → model 99 → reported 100). The change is confined to what the
   accessible interface reports and accepts for an offset `LcdSpinBox`; model values, painting, saved data and
   undo are untouched, so old projects load and display exactly as before. The offset-free control case in the
   test (5/0/100, set 7 → 7) and the full `KnobKeyboardTest` (53 slots), `CanvasKeyboardTest` and
   `AccessibilityWalkTest` runs prove the neighbouring behaviour is unchanged.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
   Not applicable: the verdict is FIXED, and the defect reproduces on the unmodified product code
   (`test-1-red.log`, actual 60 vs shown 61 at `KnobKeyboardTest.cpp(1025)`).

Realtime: `ValueControl` runs on the GUI thread in response to accessibility queries. The change adds one
`qobject_cast` and two float additions per call; it allocates nothing beyond the `QVariant` it already
returned, frees nothing, takes no lock, waits on nothing and logs nothing. No undo or command change: no
`ControlCommands*` file is touched and no control command was added.

## Other findings

- `LcdSpinBox::enterValue()` (`src/gui/widgets/LcdSpinBox.cpp:183-202`) and
  `MixerChannelLcdSpinBox::enterValue()` (`src/gui/widgets/MixerChannelLcdSpinBox.cpp:84-96`) prompt with the
  raw model bounds and value while the field shows the offset number (e.g. a mixer channel prompts
  0–127 while it displays 1–128). Same class of mismatch as this finding but a different dialog path; not
  changed here, as the finding names the value interface.
- `LcdFloatSpinBox` carries an unused `m_displayOffset` member (`include/LcdFloatSpinBox.h:84`) with no
  accessor and no reader. Dead code; removing it was out of scope.

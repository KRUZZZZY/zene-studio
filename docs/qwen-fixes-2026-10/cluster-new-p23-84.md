FIXED

# cluster new-p23-84 - DevicePicker keyboard navigation can land on a disabled (non-loadable) row

## Verdict evidence (REAL, fixed)

* A row this build cannot load is built disabled: `itemFor()` clears `Qt::ItemIsEnabled`
  (`src/gui/shell/DevicePicker.cpp:83`, pre-fix numbering) and says so in its State column
  (`stateText()`, `:68`). Such rows are real on this host: the Effect picker lists the LADSPA
  example devices (Mono Amplifier, Simple Delay Line, the Sine Oscillators, Stereo Amplifier)
  greyed with "Cannot be loaded in this build" - seen in the capture below and in the RED run's
  catalogue probe (`test-red-2.log`: Instrument picker row 0 "Sine Oscillator ..." and row 2
  "White Noise Source" both `enabled=false`).
* `moveCurrent()` (pre-fix `:227-239`) built its `shown` list from every non-hidden top-level
  item, with no enabled check, so Up/Down/PageUp/PageDown from the search field counted and
  targeted disabled rows - while `applyFilter()` (`:191`) already picked only an enabled first
  row and `selectedDevice()` (`:223`) rejects a disabled current row, and `accept()` (`:259`)
  keeps the dialog open on an empty selection. The keyboard path was the one place that ignored
  the enabled flag.
* Measured pre-fix behaviour on this Qt (6.12): with a blocked row between two loadable ones,
  Down from the first loadable row does not reach the third - the highlight stays on the first
  (`test-red-proof.log`: `picker after Down: current= "Staged Device A" selected= "dev-9001"`,
  FAIL at the `staged.at(2)` comparison). Qt's `setCurrentItem()` refuses the disabled row, so
  stepwise navigation is stuck retrying it; on a Qt where it sticks, the highlight lands on the
  blocked row and Enter picks nothing, as the finding describes. Either way the cause is the
  same list construction.

## The fix (`src/gui/shell/DevicePicker.cpp`, fork-new file, no header change)

* `moveCurrent()` (`:227-242`): the `shown` list now takes only rows that are shown **and**
  enabled (`:235`), so the step/clamp arithmetic runs over loadable rows only; an empty list
  (nothing loadable shown) still returns without moving.
* `applyFilter()` (`:194`, sibling): the current row is also reset to the first loadable row
  when it is disabled, not only when it is null or hidden - the same enabled-only rule its own
  first-row search (`:191`) already used.
* Deliberately unchanged: `shownRows()` / `shownRowText()` (`:200-216`) still count and read
  every shown row including disabled ones - they stay listed and readable, with their State
  text, exactly as before. No other caller of the picker changes behavior: `pick()` callers
  (EffectRackView, DevicePanel, ClipEffectsDialog, PatcherCanvas, LayerRackPanel,
  InstrumentCommandMenus, DeviceActionMenu) only receive the chosen `dev-<n>`, which is now
  reachable from every loadable row by keyboard. Driving the keys with the focus on the rows
  widget itself also skips the blocked row (Qt's native cursor movement does not land on a
  disabled item; asserted in the regression test) - no extra event filter was needed.

## Regression test

`tests/src/gui/DevicePanelTest.cpp::devicePickerKeyboardSkipsDisabledRows` (registered in
`tests/upstream-modifications.txt` this commit): stages a blocked row between loadable rows at
the top of the real picker - the exact state `itemFor()` builds (DeviceRole id, State text,
`ItemIsEnabled` cleared) - above the catalogue's own rows, then drives the picker's own keys
through its search field (`QTest::keyPress` on `devicePickerSearch`, the widget whose
`eventFilter` answers the arrows) and asserts, deterministically with no sleeps or timing:

* Down skips the blocked row and `selectedDevice()` is the next loadable row's id; Up returns.
* PageDown/PageUp step 10 over loadable rows only; stepping Down to exhaustion ends on the last
  loadable row with a non-empty selection.
* The same skip with the focus on the rows widget.
* A highlight left on a row that becomes non-loadable is moved to a loadable row by the next
  filter pass.
* With nothing loadable left, Down moves nothing and the selection is empty.

Staging is necessary for determinism: this build's test catalogue lists exactly one loadable
device per kind (Effect: Amplifier; the rest are the greyed LADSPA rows), so no host-independent
"loadable-disabled-loadable" triple exists in the real catalogue. The staged rows copy
`itemFor()`'s construction field for field and sit in the real picker, driven by its real key
path; the catalogue's own disabled rows are visible in the capture below the staged ones.

## Screenshot

`device-picker-skips-disabled-row.png` (sha256
`1b225859712af6753d6b40b01baab54b2d0d8d9b7aa47fdcf7db8f558964f18f`), captured by the regression
slot itself with `QWEN_CAPTURE_DIR` set, via the product's own `window.screenshot`
(`window=active`, falling back to the dialog's `grab()`), immediately after the Down press: search
field focused, "Staged Device B" greyed with "Cannot be loaded in this build" between A and the
highlighted "Staged Device 3", the real LADSPA rows below greyed the same way, caption
"22 device(s)". I opened the PNG and verified it shows that state before naming it here.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-84.r1/logs`)

| step | command | exit | log |
| --- | --- | --- | --- |
| RED (first run of the test, pre-fix; catalogue had 1 loadable effect) | `cmake --build build --target DevicePanelTest -j4` then `./DevicePanelTest devicePickerKeyboardSkipsDisabledRows` | build 0, test 1 | `build-2.log`, `test-red-1.log` / `test-red-2.log` (probe rows) |
| RED (staged-row test, pre-fix) | same | build 0, test 1 (FAIL at Down comparison, highlight stuck on A) | `build-4.log`, `test-red-3.log` |
| GREEN (single slot, fixed) | same | build 0, test 0 (`current= "Staged Device 3" selected= "dev-9003"`) | `build-7.log`, `test-green-3.log` |
| screenshot | `QWEN_CAPTURE_DIR=<logs> ./DevicePanelTest devicePickerKeyboardSkipsDisabledRows` (from `build/tests`) | 0 | `test-capture-final.log` |
| product build | `cmake --build build --target zene -j4` | 0 | `build-10.log` |
| family | `cd build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` | 0 | `test-family-final.log` |
| picker siblings | `cd build/tests && ctest -R 'EffectRackAddTest\|InspectorAddInsertCaptureTest' --output-on-failure` | 0 (after building both targets, `build-11.log`; first attempt was Not Run/exit 8 because the binaries did not exist yet) | `test-siblings-2.log` |
| 4b revert proof | `git diff -- src/gui/shell/DevicePicker.cpp > logs/fix.patch && git apply -R logs/fix.patch` (exit 0), rebuild `DevicePanelTest` (0), run slot: **FAIL exit 1** (`test-red-proof.log`, stuck on A) | 1 | `build-red-proof.log`, `test-red-proof.log` |
| 4b re-apply | `git apply logs/fix.patch` (0), rebuild `DevicePanelTest zene` (0), run slot: **PASS exit 0** | 0 | `build-green-proof.log`, `test-green-proof.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, all 8 items PASS) | `feature-check-1.log` |

## Self-check

1. **The regression test FAILS without the fix and PASSES with it.** Step 4b above: with
   `fix.patch` reverse-applied the slot FAILs (exit 1, `test-red-proof.log`: after Down the
   current row is still "Staged Device A", not the third row); with it applied the slot PASSes
   (exit 0, `test-green-proof.log`). Recorded from the logs, not estimated.
2. **Deterministic: no wall-clock timing, sleeps or races.** Keys are `QTest::keyPress` on the
   real search field; expected rows are read from the widget tree itself (`loadablePickerRows`
   over shown+enabled rows); the blocked row is staged synchronously before any key is sent.
   No `QSKIP`/`qWait`/sleep was added (checked in the diff).
3. **Fix at the cause and complete.** The cause was the enabled-blind list in `moveCurrent()`;
   it now builds the same enabled-only list `applyFilter()` and `selectedDevice()` already
   assumed. Siblings checked: `applyFilter()`'s current-row reset (fixed, same rule), rows-focus
   native navigation (verified by test - Qt skips disabled items there), and `shownRows()` /
   `shownRowText()` (intentionally unchanged: disabled rows remain listed and readable).
   `accept()` needed no change - it already refuses an empty selection.
4. **No collateral damage.** Only keyboard highlight movement inside the picker changes; the
   catalogue, row contents, counts, `selectedDevice()` contract and all `pick()` callers are
   untouched, so no saved project or data path changes. No new limit or check rejects any
   legitimate caller - a fully disabled list behaves as an empty shown list did before
   (no movement). The whole `DevicePanelTest` family and both sibling picker suites pass.
5. **Realtime/undo/commands.** GUI-thread dialog code only; nothing on the audio thread, no
   allocation/locking/logging added to any realtime path, no undo involvement, and no control
   command was added (the `window.screenshot` use is the existing command, called from the test
   only).
6. **Registration and gates.** `DevicePicker.cpp` is already fork-listed
   (`tests/fork-sources.txt`); the changed test file got its `tests/upstream-modifications.txt`
   reason in this commit. `feature_check.py` exits 0 with every item PASS (`feature-check-1.log`);
   new functions are within the complexity limit (gate: PASS, no new item flagged).
7. **ALREADY-FIXED / FALSE-POSITIVE evidence ask:** not applicable - the verdict is FIXED (REAL),
   proven by the red/green exits in item 1 rather than by a code citation alone; the defect code
   (pre-fix `moveCurrent()` enabled-blind list) is cited under "Verdict evidence" above.

## Other findings

* On this Qt (6.12), `QTreeView::setCurrentItem()` refuses a disabled item, so pre-fix Down was
  stuck on the previous row rather than highlighting the blocked one; the finding's "Enter then
  does nothing" symptom is the Qt-agnostic form of the same defect. Noted here only - the fix
  removes the dependence on that refusal.
* The test build's catalogue lists exactly one loadable effect and one loadable instrument
  (the LADSPA example devices are all non-loadable in this build); if a future build loads the
  LADSPA host, those greyed rows become pickable and the screenshot's lower rows will be enabled
  - the regression test does not depend on that either way.

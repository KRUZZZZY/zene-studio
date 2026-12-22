FIXED

## What was wrong

`ComboBox::showMenu()` ran the item menu with `QMenu::exec()` - a nested event loop that does not return
until the menu is dismissed - and then cleared its pressed state and repainted on `this`
(`src/gui/widgets/ComboBox.cpp:137-171` before this change, `m_menu.exec(...)` at 161/165). Choosing an
entry runs `ComboBox::setItem()` → `model()->setValue()`, so a slot connected to the model's
`dataChanged` that rebuilds its panel deletes the ComboBox - and the child `QMenu` that is running the
loop - before `exec()` returns. The work after the menu then wrote `m_pressed` and called `update()` on a
freed widget.

Real, and reproduced: the new regression test segfaults inside the second slot with the old code and
passes with this fix (logs below).

## The fix

`src/gui/widgets/ComboBox.cpp:146-177`, `include/ComboBox.h:70-77`:

- the item menu is no longer the `QMenu m_menu` member (`include/ComboBox.h` no longer holds one); it is
  a heap `std::unique_ptr<QMenu>` owned by `showMenu()` for the length of the loop
  (`src/gui/widgets/ComboBox.cpp:151`), so nothing the box does can free the menu while it runs;
- the box's `destroyed()` closes it (`:153`), which ends the loop, so `exec()` returns with the popup
  gone instead of the popup outliving its box;
- the work after the menu is guarded with `QPointer<ComboBox> const self(this)` (`:150`) -
  `if (!self) { return; }` (`:174`) - so a box deleted by its own chosen entry is never touched again.

`setItem()` is unchanged; its connection moved from the constructor beside the old member to the menu's
creation (`:152`).

## Red / green and the reversal proof

Test: `tests/src/gui/ComboBoxMenuLifetimeTest.cpp:189`
`anItemThatDeletesTheComboBoxLeavesShowMenuNothingToTouch()`, with the normal path beside it
(`:169` `choosingAnItemAppliesItAndClosesTheMenu()`). Both run from `build/tests`.

| Phase | Exact command | EXIT | Result |
|---|---|---:|---|
| Initial RED (no fix yet) | `ctest -R '^ComboBoxMenuLifetimeTest$' --timeout 120 --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 | 0/1 passed: `ComboBoxMenuLifetimeTest (SEGFAULT)`, `Received signal 11` in `anItemThatDeletesTheComboBoxLeavesShowMenuNothingToTouch` 7 ms into it. The normal-path slot passed. |
| Reversal RED (fix reverted, rebuilt) | `ctest -R '^ComboBoxMenuLifetimeTest$' --timeout 120 --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/test-3-reverted.log 2>&1; echo EXIT=$?` | 8 | 1/1 failed: `ComboBoxMenuLifetimeTest (SEGFAULT)` after 5.11 s. |
| Restored GREEN (fix re-applied, rebuilt) | `ctest -R 'ComboBox\|KnobKeyboard' --timeout 300 --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/test-4-restored.log 2>&1; echo EXIT=$?` | 0 | 3/3 passed: `KnobKeyboardTest 4.38 sec`, `ComboBoxMenuLifetimeTest 1.48 sec`, `ComboBoxMenuCaptureTest 3.42 sec`. |

The reversal itself (each printed its own EXIT):

```sh
git diff -- src/gui/widgets/ComboBox.cpp include/ComboBox.h > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/fix.patch   # EXIT=0
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/fix.patch                                                  # EXIT=0
git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/fix.patch                                                     # EXIT=0
```

Builds before each run (a header changed, so the header's targets were rebuilt):

| Phase | Exact command | EXIT |
|---|---|---:|
| Initial RED | `cmake --build build --target zene ComboBoxMenuLifetimeTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/build-2.log 2>&1; echo EXIT=$?` | 0 |
| Fix built (green family) | `cmake --build build --target zene ComboBoxMenuLifetimeTest ComboBoxMenuCaptureTest KnobKeyboardTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/build-3.log 2>&1; echo EXIT=$?` | 0 |
| Reversal RED | `cmake --build build --target zene ComboBoxMenuLifetimeTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/build-5-reverted.log 2>&1; echo EXIT=$?` | 0 |
| Restored GREEN | `cmake --build build --target zene ComboBoxMenuLifetimeTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/build-6-restored.log 2>&1; echo EXIT=$?` | 0 |

## GUI evidence (the change is under src/gui)

Harness: `tests/src/gui/ComboBoxMenuCaptureTest.cpp` - the real `GuiApplication`, a panel that rebuilds
itself from the value the menu writes, the combo box's own arrow opened by a mouse press, every image
rendered by the product's `window.screenshot` command.

| What | Exact command | EXIT |
|---|---|---:|
| GUI harness | `QWEN_CAPTURE_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/captures QT_QPA_PLATFORM=offscreen ./ComboBoxMenuCaptureTest > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/gui-harness-1.log 2>&1; echo EXIT=$?` (run in `build/tests`) | 0 |

Captures (opened and checked this session):

- `logs/captures/combo-menu-before.png` (sha256 `213fad176966f3048293a05199a30a82a769c3215ee528417539249c0b961467`):
  the shell with the stage's combo box reading **Sine**.
- `logs/captures/combo-menu-chosen.png` (sha256 `94abcf65d1d4ace0e6873b01eca031c4e52146bbc6b20322ed7d082ecbe40f45`):
  after the arrow-menu's third entry was chosen - the same shell, still running, with the rebuilt panel's
  combo box reading **Saw** (`rebuilt 2 time(s)`). The regression test drives this same interaction and
  segfaults when the product change is reverted (`test-3-reverted.log`, EXIT=8); the harness itself was
  not re-run against the reverted code.
- `logs/captures/combo-menu-open.png` is present but shows the main window: the offscreen platform names
  no active window, so `window.screenshot`'s `window: "active"` form fell back to the main window
  (`popup captured: false` in `gui-harness-1.log`). It is not used as evidence.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` with
`FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-13.r1/logs/feature-check`
(`gate-feature-check.log`, exit 0):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Files

- `src/gui/widgets/ComboBox.cpp`, `include/ComboBox.h` - the fix.
- `tests/src/gui/ComboBoxMenuLifetimeTest.cpp` - the regression (new).
- `tests/src/gui/ComboBoxMenuCaptureTest.cpp` - the GUI capture harness (new).
- `tests/CMakeLists.txt`, `tests/all-sources.txt` (re-derived with the manifest's own recipe; +2 lines) -
  registration.
- `tests/upstream-modifications.txt` - the two inherited files declared with reasons.

## Self-check

- **The regression FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-3-reverted.log`, `EXIT=8`, `SEGFAULT`. Restored: `test-4-restored.log`, `EXIT=0`, `1.48 sec`.
  The initial run before the fix was written (`test-1-red.log`) also failed with `EXIT=8`.
- **The test is deterministic.** No sleeps and no wall clock. The popup is driven by a zero timer
  (`QTimer::singleShot(0, ...)`, `ComboBoxMenuLifetimeTest.cpp:134`) armed before the blocking
  `showMenu()` call, so it fires on the first turn of the menu's own event loop and on every run in the
  same order; the entry is then triggered through `QMenu::triggered`, the path a click takes. The
  use-after-free is made observable by poisoning: every freed block in the test binary gets its first 64
  bytes overwritten (`operator delete(void*, std::size_t)`, `:97`), so the old code's `update()` on the
  dead box faults on 100 % of runs instead of reading a stale, still-mapped pointer. That is the
  technique `LinkedModelGroupViewLifetimeTest.cpp` uses for its allocator probe, and it is why the two
  RED runs both died at the same place.
- **The fix is at the cause and complete.** Every caller of `showMenu()` goes through the same function
  and gets the same behaviour: the arrow in `ComboBox::mousePressEvent`,
  `ComboBox::keyPressEvent` (Space/Return/Alt+Down) and the accessible action
  (`src/gui/AccessibleWidgets.cpp:210` invokes the slot). `m_menu` had exactly one user - this file - so
  removing the member left no other reader; the header is not otherwise touched. `contextMenuEvent`
  keeps its own local `CaptionMenu`; `selectNext/selectPrevious/wheelEvent/setItem` are unchanged.
  Siblings of the deleted member were checked: nothing else in `src/`, `include/` or `tests/` reads a
  ComboBox's `QMenu` child (only `dynamic_cast<const ComboBox*>` for the control kind in
  `src/gui/widgets/ControlCues.cpp:123`).
- **No collateral damage.** No data or project format is touched, so old projects load and save as
  before. No limit or check was added. The visible menu behaviour is unchanged - same entries in the same
  order, the current item still the active action, the same placement above/below the box - and when the
  box is destroyed the popup now closes instead of being torn down with it, which looks the same. Menu
  state is per call, which also removes the old `m_menu.clear()` reuse: opening the menu twice still
  offers exactly the model's items (`test-4-restored.log`, `choosingAnItemAppliesItAndClosesTheMenu`).
- **Realtime / undo / commands.** GUI-thread code only: `showMenu()` runs from a mouse press, a key press
  or an accessibility action, never from the audio thread, and the new allocation is the menu the user
  asked for. No undo step is added or changed and no control command is touched
  (`commands_snapshot.json` unchanged).
- **Verdict ALREADY-FIXED / FALSE-POSITIVE.** Not claimed - the code above shows the old
  `m_menu.exec(...)` followed by `m_pressed = false; update();` and the RED run reproduces the fault.

## Other findings

- `include/ComboBox.h` still carries `m_background`, `m_arrow` and `m_arrowSelected`, which nothing has
  read since `paintEvent` was rewritten to draw from the design tokens; the test run shows the matching
  `Error loading icon pixmap "combobox_bg"` warnings. Not touched here (outside this finding).
- The first green family run failed in the capture harness on `panel.rebuilds() == 1`: the model emits
  `dataChanged` more than once per `setValue`, so the panel rebuilt twice. The harness now asserts "at
  least one rebuild" and reports the count; the product behaviour was not involved.

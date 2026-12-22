FIXED

# cluster new-p21-130 — the device card's Actions menu must not be its button's child while it runs

## Verdict and evidence

REAL, fixed. Before the fix, `actionsButton()` in `src/gui/shell/DeviceCard.cpp` (was lines 167–184)
built the popup as `new QMenu(actions)` and handed it to `QToolButton::setMenu` with
`InstantPopup`: the menu stayed a QObject child of the ⋯ button for its whole visible life.
The sibling path into the same menu already did the opposite: `DeviceCard::contextMenuEvent`
(now `src/gui/shell/DeviceCard.cpp:385-396`) builds the menu as the card's child, fills it, then
`menu.setParent(nullptr)` before `menu.exec(...)`, with the comment that one of its entries
(Remove) retires the card while the menu's own event loop runs.

That Remove entry is real: `src/gui/shell/DeviceActionMenu.cpp:116-118` dispatches
`plugin.unload`, and `DevicePanel::retire()` (`src/gui/shell/DevicePanel.cpp:206-214`) hides the
card and `deleteLater()`s it. The card is the ⋯ button's parent chain, so a card destroyed while
the popup executes (synchronously by a dying parent widget, or when the nested popup loop
processes the deferred delete) took the executing menu and its button with it — the same
ownership defect the context menu had (new-p17-49 / new-p9-104), left behind in the button path.

Qt documentation checked this session (`QToolButton::setMenu`, qtoolbutton.html): "Ownership of
the menu is not transferred to the tool button" — the menu's lifetime is its QObject parent, which
is exactly why detaching it below must be paired with an explicit owner handover on hide.

## The fix

`src/gui/shell/DeviceCard.cpp:178-197` (`actionsButton`):

- `aboutToShow`: fill the menu while it is still the button's child (entries keep naming the
  button as their dialogs' widget, as before; the card is now captured as a `QPointer`, as the
  sibling entries in `DeviceActionMenu.cpp` already do), then `menu->setParent(nullptr)` —
  emitted at the start of the popup/`exec` Qt runs for `InstantPopup`, before any entry can fire.
- `aboutToHide`: if the button is still alive it takes the menu back (`setParent(actions)`), so a
  hidden menu dies with its button exactly as before and `actions->menu()` stays valid; if the
  button is gone (the Remove path), the menu `deleteLater()`s itself instead of leaking.
- `actions` destroyed: a menu detached by a hand-emitted `aboutToShow` (no popup, hence no hide —
  the idiom `InstrumentSetupUiTest`/`CarlaVst2TestSupport` test helpers use) is let go there when
  it is not visible; a visible menu is left to its `aboutToHide`.

No commands, entries, order, anchors or behaviour change while the card lives; nothing touches
the audio thread, undo, or saved data. `QToolButton::setMenu`/`InstantPopup` are retained, so
the three existing test helpers that read `actions->menu()` keep working unchanged.

## Regression tests

`tests/src/gui/DevicePanelTest.cpp:1567` `theActionsMenuIsNotTheButtonsChild` and `:1603`
`removingADeviceFromTheActionsMenuDoesNotDestroyTheMenu`. Both build a real card over a loaded
effect, open the ⋯ menu through the button's own `showMenu()` slot (which does not return until
the popup closes), and — from a `QTimer::singleShot(0)` inside the popup's nested loop, no
sleep or wall clock — record the visible menu's `parentWidget()`. The first closes the menu;
the second triggers its Remove entry, then asserts the menu was not the button's/card's child
and that the card is retired (`QPointer` null after the deferred delete is processed).
The second also captures evidence shots when `ZENE_UI_SHOT_DIR` is set (inert otherwise, the
`InstrumentSetupUiTest` precedent).

Sibling tests exercised: the full `DevicePanelTest` family (including
`theCardsActionMenuOffersEachAction`, which emits `aboutToShow` by hand and triggers entries),
`InstrumentSetupUiTest` and `CarlaVst2HostingTest` (both use the same hand-emitted
`aboutToShow` helper on this menu) — all pass.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-130.r1/logs`

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target DevicePanelTest -j4` (RED build) | 0 | build-1.log |
| 2 | `cd build/tests && ./DevicePanelTest theActionsMenuIsNotTheButtonsChild removingADeviceFromTheActionsMenuDoesNotDestroyTheMenu` (RED, no fix) | 2 | test-red-1.log — both FAIL: `'host != actions && host != card' returned FALSE` |
| 3 | `cmake --build build --target DevicePanelTest zene -j4` (GREEN build) | 0 | build-2.log |
| 4 | same test command with fix | 0 | test-green-1.log |
| 5 | `cd build/tests && ctest -R DevicePanelTest --output-on-failure` | 0 | test-ctest-1.log, test-ctest-final.log |
| 6 | `cmake --build build --target InstrumentSetupUiTest -j4` + `ctest -R InstrumentSetupUiTest` | 0 / 0 | build-3.log, test-ctest-2.log |
| 7 | `cmake --build build --target CarlaVst2HostingTest -j4` + `ctest -R CarlaVst2HostingTest` | 0 / 0 | build-4.log, test-ctest-3.log |
| 8 | 4b revert: `git diff -- src/gui/shell/DeviceCard.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch`, rebuild `DevicePanelTest`, rerun the two tests | 0 / 0 / 2 | build-red2.log, test-red2.log (final cycle: build-red3.log, test-red3.log) |
| 9 | 4b restore: `git apply …/logs/fix.patch`, rebuild `DevicePanelTest zene`, rerun tests / ctest | 0 / 0 / 0 | build-green2.log, test-green2.log; build-green3.log, test-green3.log, test-ctest-final.log |
| 10 | `ZENE_UI_SHOT_DIR=…/logs/shots ./DevicePanelTest removingADeviceFromTheActionsMenuDoesNotDestroyTheMenu` (from build/tests, after build-5.log build EXIT 0) | 0 | test-shot.log |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | feature-check-1.log — all 8 gates PASS |

## GUI evidence

Driver: the test above opens the real card's ⋯ menu via its button's `showMenu()`, grabs the
executing menu, then triggers its Remove entry and grabs the panel afterwards. Both images were
opened and checked this session:

- `logs/shots/device-actions-menu.png` (sha256 `32ad4098afc9a4e527c0193a5ff058d6ee59ad3cd8ef02ddcd09ee0b3b02a6c5`)
  — the open Actions menu: Bypass, Open Editor, Presets, A/B, Replace With…, Move Left/Right,
  Remove, and the insert/copy/parameters entries.
- `logs/shots/device-panel-after-remove.png` (sha256 `ab3c0814a98aa2e88d641cf3f5de1238d9097789cb0bb0ce946751ec0058d167`)
  — the same panel after Remove: the device card is gone, only the channel heading and
  "Add device" remain.

TSan: not run (does not run on this box). The change is GUI-thread QObject parenting only; no
cross-thread state is added.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it: rows 2 vs 4
  above, and the final 4b cycle rows 8–9 on the shipped test file — `test-red3.log` EXIT 2
  (both new tests FAIL `'host != actions && host != card' returned FALSE` with
  `DeviceCard.cpp` reverted via `git apply -R fix.patch`) vs `test-green3.log` EXIT 0 and
  `test-ctest-final.log` EXIT 0 (`ctest -R DevicePanelTest`) with the patch applied.
- Deterministic, no wall-clock/sleeps/races: the seam is the popup's own nested event loop.
  `QToolButton::showMenu()` does not return until the popup closes; a `QTimer::singleShot(0)`
  queued before it fires inside that loop, finds the visible menu, records its parent, triggers
  Remove (second test) and closes the menu itself. Outcomes are read from the recorded parent
  widget and a `QPointer<DeviceCard>`, never from elapsed time.
- Fix at the cause, callers/siblings consistent: the cause was QObject parenting of the
  executing popup (`src/gui/shell/DeviceCard.cpp:177`, before). Every path that can show this
  menu was checked: mouse `InstantPopup` and `showMenu()` (both emit `aboutToShow` before any
  entry can fire, where the menu is now detached), hand-emitted `aboutToShow` enumeration
  (covered by the `destroyed` handler; exercised by `InstrumentSetupUiTest` and
  `CarlaVst2HostingTest`, row 6–7 EXIT 0), and the sibling right-click path
  (`contextMenuEvent`, `DeviceCard.cpp:385-396`), which already detached and is unchanged.
  Menu entries capture their widget as `QPointer` in `DeviceActionMenu.cpp` (e.g. `:62,71,87,102,128`),
  so an entry firing after the card is gone already ran with no anchor; the button keeps
  `setMenu`/`InstantPopup`, so `actions->menu()` callers (three test helpers) are unaffected.
- No collateral damage: no project/save format, limit or check was added or changed — nothing
  persists differently and no caller can be rejected by this change. While the card lives the
  menu offers identical entries in identical order anchored to the identical widget (filled
  before detaching), and a hidden menu is re-owned by its live button, so lifetime outside the
  popup is as before. Full `DevicePanelTest`, `InstrumentSetupUiTest` and
  `CarlaVst2HostingTest` suites pass (rows 5–7).
- ALREADY-FIXED / FALSE-POSITIVE evidence item: not applicable — the verdict is FIXED; the
  defect's reality is the RED evidence above (`test-red1.log`/`test-red3.log`: the executing
  menu's parent was the button itself).
- No new skip: the new tests use `QVERIFY(!loadAnEffect(channel).isEmpty())`, no `QSKIP`.
- Gates: row 11, EXIT 0, all PASS (complexity/file-length: no new item in changed files).
- Registration: `tests/src/gui/DevicePanelTest.cpp` gained one line in
  `tests/upstream-modifications.txt:6415`; `src/gui/shell/DeviceCard.cpp` is fork-NEW
  (`tests/fork-sources.txt`), so no registration line is owed for it. File ends with a newline.
- Audio thread / undo / commands: none touched; no control command added.
- Screenshot: see GUI evidence above (menu grabbed executing via its own button's `showMenu()`,
  then Remove chosen; both images opened and checked, sha256 recorded there and in proof.json).

## Other findings

None within the searched paths. Other `InstantPopup` button menus in the shell (e.g.
`ShellOverflowButton`) keep the parented-menu pattern but their entries do not unload and retire
the owning widget, so they are outside this finding's scope and were not changed.

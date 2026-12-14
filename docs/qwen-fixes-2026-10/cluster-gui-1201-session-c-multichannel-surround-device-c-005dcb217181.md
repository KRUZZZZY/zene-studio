FIXED

gui-1201-session-c-multichannel-surround-device-c-005dcb217181: FIXED

Finding: "Amplifier Pins opens an orphaned blank connector window" - the device card's pins button left a blank
196x257 window beside the usable pin matrices.

## Evidence (the finding is real, and Luna's root cause is right)

- `src/gui/PinConnector.cpp:90` (constructor): `m_subWindow = getGUI()->mainWindow()->addWindowedWidget(m_scrollArea);`
  and `:132` `m_scrollArea->setWidget(this);` - the connector already windows itself (scroll area in its own
  SubWindow) and sits inside that scroll area.
- `src/gui/shell/DeviceCard.cpp:428-434` (before the fix): `auto* view = model->instantiateView();` then
  `m_pins = getGUI()->mainWindow()->addWindowedWidget(view);` - a second SubWindow around the same widget. Qt
  reparents the connector out of the scroll area into the card's window, so the connector's own window stays behind,
  empty. `DeviceCard::openPins` is the only caller of `AudioPortsModel::instantiateView()` (`src/core/AudioPortsModel.cpp:490`).
- Reproduced on this branch with the regression test with the fix reversed: the click opens 2 windows (below).

## Fix

- `src/gui/shell/DeviceCard.cpp` `openPins()`: keep the connector the model instantiates (`m_pins = model->instantiateView()`),
  set its control address as before, and show it with the new `PinConnector::showWindow()`; no second window.
  The "%1 - pins" `setWindowTitle` on the connector is dropped: it titled a widget that is not a window; the
  connector's own window is titled `"%1 Pin Connector"` from the model's parent (`PinConnector.cpp:81-88`).
- `closeEditor()`: `m_pins->closeWindow()` (the connector's own close, which deletes its window and the connector
  with it) instead of `delete` on the wrapping window; the pointer is cleared.
- `include/DevicePanel.h`: `m_pins` is now `QPointer<PinConnector>` (forward declaration added).
- `include/PinConnector.h` / `src/gui/PinConnector.cpp`: new `showWindow()` (update properties, show scroll area and
  window, raise); `toggleVisibility()`'s show branch now calls it. Reopening an open window raises it instead of
  hiding it. Other users of `PinConnector` (`MixerModesTest.cpp:930`, `PinConnectorTest.cpp`, `WidePinRoutingGuiTest`,
  `AccessibilityWalkTest`) construct it directly and are unchanged; all pass (below).

Not touched: `SubWindow` float-out/detach behaviour (a floated SubWindow keeps its own frame hidden and shows the
content as the top-level window - by design, `src/gui/SubWindow.cpp:205-220`). No audio thread, no undo step, no
control command (the ControlCommandsSnapshot canary is untouched). The four product files are already in
`tests/fork-sources.txt` (`include/DevicePanel.h`, `include/PinConnector.h`, `src/gui/PinConnector.cpp`,
`src/gui/shell/DeviceCard.cpp`), so no registration changes were needed.

## Regression test

`tests/src/gui/PinConnectorTest.cpp`, slot `theCardsPinsButtonOpensOneWindowHoldingTheConnector`. It builds a real
`DeviceCard` over a stub `Effect` whose `audioPortsModel()` is the test model, clicks the card's "Route ... audio
pins" button in the real GUI (`guitest::startGui`), and requires exactly one new `QMdiSubWindow` in the workspace,
holding the `PinConnector`, with the connector on screen; closing the card must leave none behind. It uses only APIs
that exist on the base (`DeviceCard`, `closeEditor`, `PinConnector`), so with the fix reversed it builds and fails on
its behaviour assertion. No timers, sleeps or races.

## Commands (EXIT codes copied from the logs / Haiku's runs of exactly these commands)

Patch: `git diff -- include/DevicePanel.h include/PinConnector.h src/gui/PinConnector.cpp src/gui/shell/DeviceCard.cpp > logs/fix.patch && git apply -R logs/fix.patch` -> EXIT=0 (logs/fix.patch)

RED (fix reversed), final test:
- `git apply -R logs/fix.patch` EXIT=0
- `cmake --build build --target PinConnectorTest -j4 > logs/red-build-4.log 2>&1` EXIT=0
- `cd build/tests && ctest -R PinConnectorTest --output-on-failure > logs/red-test-4.log 2>&1` **EXIT=8**:
  `FAIL!  : PinConnectorTest::theCardsPinsButtonOpensOneWindowHoldingTheConnector() Compared values are not the same
  Actual (opened.size()): 2  Expected (1): 1  Loc: PinConnectorTest.cpp(250)` (4 passed, 1 failed)

GREEN (fix reapplied):
- `git apply logs/fix.patch` EXIT=0
- `cmake --build build --target zene PinConnectorTest DevicePanelTest MixerModesTest WidePinRoutingGuiTest AccessibilityWalkTest -j4 > logs/green-build-4.log 2>&1` EXIT=0
- `PINCONNECTOR_SHOT=logs/pins-opened.png ctest -R PinConnectorTest --output-on-failure > logs/green-test-6.log 2>&1` **EXIT=0** (100% passed)
- `ctest -R "DevicePanelTest|MixerModesTest|WidePinRoutingGuiTest|AccessibilityWalkTest|PinConnectorTest" --output-on-failure > logs/green-test-7.log 2>&1` **EXIT=0** (5/5 passed)
- Earlier runs of the same sequence on an earlier revision of the test body (only its screenshot helper differed after the
  assertion that fails): red-test-1/2/3 EXIT=8 with the same `2 vs 1` failure; green-test-1..5 EXIT=0.

GUI evidence: `logs/pins-opened.png` (sha256 `915c6bb78f29df57d241fd8eb512393eda45721cb3971e37889658f5c1e2df35`, 3784 bytes):
the window the click opened - the Input/Output pin matrices of the device card's connector - written by the test
when `PINCONNECTOR_SHOT` is set (`window.screenshot` with `window=active` when the window has focus, else the window's
own `grab()`, the precedent of `ChannelPickDialogTest.cpp:93`; the offscreen platform has no active window, so the
grab path ran). The earlier capture of the main window is not used: it does not contain the floated window.

Gates: `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` EXIT=0:
fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item); RESULT: PASS.

## Self-check

- Verdict backed by evidence seen this session: yes - RED run shows 2 windows where the contract says 1.
- Test fails without the fix and passes with it: red-test-4 EXIT=8, green-test-6 EXIT=0 (above).
- Test uses no wall-clock/sleeps/races: it clicks and checks the resulting windows synchronously.
- Callers/siblings: the only caller of `instantiateView()` is `DeviceCard::openPins`; the other `PinConnector` users are
  unchanged and their tests pass (green-test-7).
- No skip added (`QSKIP`/`QEXPECT_FAIL`): none in the new test.
- New functions CCN <= 10: the complexity gate reports no new item.
- Not verified: a manual look at the real application (only the offscreen test and its capture); TSan (not available).

## Other findings

- `PinConnector::~PinConnector()` calls `closeWindow()`, which re-closes a window that may be mid-destruction when the
  scroll area deletes the connector; it works today (tests pass) but is fragile. Not changed here.

Delegation: Haiku ran the RED/GREEN builds and test runs (4 starts: the first red run, then three red/green proof
runs as the test's screenshot helper was refined) and reported exit codes and failing lines; I verified the logs and
looked at the PNG myself. DeepSeek was not used.

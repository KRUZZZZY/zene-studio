FIXED

Cluster new-p17-55 (BUG 7): device menu actions could act on stale state.

## Verdict and cause

REAL, now fixed. In `src/gui/EffectDeviceMenu.cpp` `addParameterEntries`, the Fold, delta and
Recorder entries captured the device's state when the menu was built and dispatched the inverse of
that captured value:

- Fold: `const bool folded = effect->deviceOptions().folded;` then `args.insert("folded", !folded);`
- Delta: `const bool listening = effect->deltaTap().enabled();` then `args.insert("on", !listening);`
- Record: `const bool recording = recorder->recording();` then `args.insert("on", !recording);`

If a control command changed the device while its menu was open, clicking the entry re-asserted the
already-current value (a successful no-op) instead of flipping it.

All three commands already toggle when their flag is left out, so the fix dispatches a true toggle:

- `src/core/ControlCommandsDeviceParams.cpp:160` — `options->folded = args.value("folded").toBool(!options->folded);`
- `src/core/ControlCommandsDeviceParams.cpp:405` — `const bool on = args.value("on").toBool(!effect->deltaTap().enabled());`
- `src/core/ControlCommandsRecorder.cpp:79` — `args.value("on").toBool(!recorder->recording())`

The entry text and check state still describe the device at build time (unchanged); only the
dispatched arguments changed. No new control command was added, no audio-thread code touched, no
saved-data change (fold/delta/record semantics identical when the menu is not stale).

Sibling check (definition of done 3): the other paths into these commands already dispatch a true
toggle or a set-from-current-widget-state — `src/gui/shell/DeviceCard.cpp:286-290` (delta button
passes the button's live `on`), `DeviceCard.cpp:310-322` + `:274` (fold button passes the clicked
state and the command decides). No other menu entry in this file captured a value and inverted it:
the A/B `Toggle A/B` already sends `action=toggle` (`src/gui/EffectDeviceMenu.cpp:229-235`).

## Round 2 (reviewer send-back)

The external weakening check flagged two `QSKIP`s I had copied into the new test file
(`if (!m_haveModules) { QSKIP(...) }` and `if (effect == nullptr) { QSKIP(...) }`). Both are
removed: the amplifier module is now asserted in `initTestCase()` (this test target is registered
with the plugin directory in `tests/CMakeLists.txt`, so a missing module is a build failure, never
a skip), and the capture case asserts `effect != nullptr` directly. `m_haveModules` is gone. The
re-proof below is the round-2 run (r2 log folder); the round-1 logs remain in the r1 folder.

## Regression test

New file `tests/src/gui/EffectDeviceMenuToggleTest.cpp` (the existing `EffectDeviceMenuTest.cpp`
grew past the 500-code-line file-length gate with these cases, so they live in their own file,
registered in `tests/CMakeLists.txt` beside `EffectDeviceMenuTest` and in `tests/fork-sources.txt`
+ `tests/all-sources.txt`):

1. `aToggleEntryTogglesTheCurrentStateNotTheStateWhenTheMenuWasBuilt` — builds the menu, flips each
   device behind its back with the bare toggle command, triggers the entry, and asserts the device
   flipped (fold, delta, and recorder all covered).
2. `aStaleFoldEntryUnfoldsTheCardItWasBuiltFor` — the GUI evidence: builds the menu on a real
   Amplifier, folds it behind the menu's back, triggers "Fold", and renders the Device card the entry
   acted on with the product's own `window.screenshot` (grab() fallback on this offscreen platform,
   the `ChannelPickDialogTest.cpp` pattern). Screenshot:
   `<logs>/shots/effect-device-menu-fold-unfolds.png`, sha256
   `2b43eb615af78f47bd2642bea748d553f5792496df2e21b4ed09b5b0799edcd0` (identical in the round-2
   capture) — the unfolded Amplifier card with its parameters (Wet/Dry mix, Panning, Right gain,
   Volume, Left gain) drawn. I opened the PNG this session and verified it shows that state.

## Evidence (commands and EXIT codes)

Round 2 (current; logs in `new-p17-55.r2/logs/`):

| step | command | EXIT | log |
|---|---|---|---|
| GREEN (skip removed) | `cmake --build build --target EffectDeviceMenuToggleTest -j4`; `ctest -R 'EffectDeviceMenuToggleTest$'` | 0, 0 | `01-build-green.log`, `02-test-green.log` |
| RED without fix (4b) | `git diff be86a89e2f HEAD -- src/gui/EffectDeviceMenu.cpp > fix.patch && git apply -R fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R 'EffectDeviceMenuToggleTest$'` | 8 | `03-build-red.log`, `04-test-red.log` (both cases FAIL at the stale-inverse assertion; `Totals: 2 passed, 2 failed, 0 skipped`) |
| GREEN with fix (4b) | `git apply fix.patch` (EXIT 0), rebuild `EffectDeviceMenuToggleTest EffectDeviceMenuTest DevicePanelTest DeviceToolsChainTest zene` (EXIT 0) | 0 | `05-build-green2.log` |
| Family | `QWEN_CAPTURE_DIR=<r2>/logs/shots ctest -R 'EffectDeviceMenuToggleTest$\|EffectDeviceMenuTest$\|DevicePanelTest$\|DeviceToolsChainTest$'` | 0 (4/4 passed) | `06-test-family.log`; PNG above (sha256 as cited) |
| Gates | `python3 feature_check.py <worktree>` | 0 (all 8 PASS) | `07-feature-check.log` |

Round 1 history (r1 logs, superseded): the same RED/GREEN/family proof against the cases' first
home in `EffectDeviceMenuTest.cpp` (logs 01-14), then against the standalone file (16-26); gates
needed two registration fixes (file-length, then staging for the `git ls-files`-derived manifest).

## Self-check

- **Decision with evidence**: REAL — the three captured-inverse dispatches above, and the three
  toggle fallbacks in the command handlers that make a bare dispatch a true toggle.
- **Test matrix**: normal path (menu built, no external change: entries still fold/unfold, delta
  on/off, record/stop — covered by the pre-existing `EffectDeviceMenuTest` cases, still passing);
  failure path (state flips while the menu is open: the new cases, RED without the fix, GREEN with
  it); exhaustion/reconfiguration: none applicable (no limits added, no saved data touched);
  audio-thread constraints: GUI-side dispatch only, nothing new on the audio thread, no new
  allocations or locks there; platform: offscreen Qt test, same as the sibling menu tests.
- **RED/GREEN proof**: r2 `04-test-red.log` EXIT=8 (fix reverse-applied; `Totals: 2 passed, 2 failed,
  0 skipped`), r2 `06-test-family.log` EXIT=0 (fix applied) — both seen this session, with the exact
  assertion text. The test is deterministic: no sleeps or timing; the modal-free menu is triggered
  synchronously and the flip-behind-its-back is a direct command invocation before the trigger.
- **Fix at the cause, complete**: all three captured-inverse sites in the file fixed; siblings
  checked (DeviceCard fold/delta, A/B toggle) and already correct. No new control command, so the
  ControlCommandsSnapshot canary is unmoved.
- **No collateral damage**: labels, check states and command ids unchanged; `DevicePanelTest`,
  `DeviceToolsChainTest` and the full `EffectDeviceMenuTest` pass in the family run.
- **Gates**: r2 `07-feature-check.log` — all 8 rows PASS, EXIT=0.
- **No skips added**: the round-1 `QSKIP`s were removed (see Round 2 above); the new test file
  contains no `QSKIP`/`QEXPECT_FAIL`, and `04-test-red.log` shows `0 skipped`.
- **GUI evidence**: the changed entries were triggered directly (not via a control command) and the
  resulting card state captured and opened/verified — see the Regression test section.
- **Screenshot driver command** (also in proof.json `note`):
  `cd build/tests && QWEN_CAPTURE_DIR=<logs>/shots ctest -R 'EffectDeviceMenuToggleTest$|EffectDeviceMenuTest$|DevicePanelTest$|DeviceToolsChainTest$' --output-on-failure`, EXIT=0.

## Other findings

None fixed here. Unrelated pre-existing warnings seen in test logs (not investigated): ALSA/JACK
absence on this box, and `JO-ID ... already in use` warnings in `EffectDeviceMenuTest`.

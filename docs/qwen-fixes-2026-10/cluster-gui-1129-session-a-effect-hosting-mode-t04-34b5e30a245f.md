FIXED

# Cluster gui-1129-session-a-effect-hosting-mode-t04-34b5e30a245f: Hosting submenu displays a raw refusal enum

## Verdict: REAL

`hostingStatusText()` interpolated the wire token straight into the menu line. Before the fix
(`src/gui/EffectHostingMenu.cpp:76`, the removed line in `logs/fix.patch`):

```cpp
const QString state = hosting.value(QStringLiteral("state")).toString();
return state.isEmpty() ? QMenu::tr("Hosting: unknown") : QMenu::tr("Hosting: %1").arg(state);
```

The token is an internal enum name produced by `stateName()` (`src/core/OutOfProcessHosting.cpp:155-166`:
`in-process`, `separate-process`, `client-exited`, `refused-no-client`, `refused-crash-loop`) and inserted
into the device entry as `hosting.state` (`src/core/ControlCommandsOutOfProcessSupport.cpp:264`). An
in-tree effect that is absent from this build's family table - the Amplifier in the sweep, and equally a
missing plug-in - resolves to `refused-no-client` (`hostedDeviceState`,
`src/core/ControlCommandsOutOfProcessSupport.cpp:220-246`), which is the string the menu printed.

Reproduced on this tree before the fix, through the real widget (RED run, `logs/test-red-1.log`, EXIT 8):

```
FAIL!  : EffectHostingMenuTest::theSubmenuLineExplainsARefusedHosting() '!line.contains(state)' returned FALSE. (Hosting: refused-no-client)
```

`theLineExplainsTheHostingState` failed the same way for every state: Actual `"Hosting: in-process"`,
`"Hosting: separate-process"`, `"Hosting: client-exited"`, `"Hosting: refused-no-client"`,
`"Hosting: refused-crash-loop"`, `"Hosting: some-future-state"`.

## Fix (at the cause)

`src/gui/EffectHostingMenu.cpp:70-99`: a private `hostingStateText()` turns each state token into a sentence,
and `hostingStatusText()` now returns that sentence. Nothing else changed: the submenu still reads the same
`oop.get_state` entry, and `addEffectHostingMenu` still compares the raw token for the checkbox and the
Restart enablement (`src/gui/EffectHostingMenu.cpp:114-133`), so the wire vocabulary stays the single source
of truth for *driving* the device and is only translated for *reading* it.

| state token | line the menu shows |
| --- | --- |
| `in-process` | `Hosting: runs inside Zene` |
| `separate-process` | `Hosting: runs in its own process` |
| `client-exited` | `Hosting: its process exited, so it runs inside Zene` |
| `refused-no-client` | `Hosting: stays inside Zene, as this build ships no client for it` |
| `refused-crash-loop` | `Hosting: stays inside Zene after repeated crashes` |
| empty or a token this build does not know | `Hosting: unknown` |

The last row is the exhaustion path: a state a newer build introduces reads as unknown instead of leaking a
token this build cannot explain. `hostingStatusText` keeps its signature (`include/EffectHostingMenu.h:50-51`),
so both callers (`src/gui/EffectView.cpp:179`, `src/gui/shell/DeviceActionMenu.cpp:122`) are served by the one
change. GUI-thread only: no audio-thread code, no command, no undo step, nothing saved or loaded.

## Test matrix

| path | how it is covered |
| --- | --- |
| normal: `in-process` | `theLineExplainsTheHostingState(in this process)`, plus the updated `theLineNamesTheState` |
| reconfiguration: `separate-process` | `theLineExplainsTheHostingState(separate process)`; the checkbox still follows the token (existing `theSubmenuFollowsTheDevicesEntry`, which skips on this host - see "Not done") |
| failure: `client-exited`, `refused-crash-loop` | the two data rows of the same test |
| refusal (the sweep's case): `refused-no-client` | data row **and** `theSubmenuLineExplainsARefusedHosting`, which drives `addEffectHostingMenu` on a real effect on a real mixer channel and reads the submenu's first action |
| exhaustion: empty state, unknown future token | `theLineExplainsTheHostingState(nothing reported)` and `(a state this build does not know)`, plus `theLineNamesTheState`'s empty-entry assertion |
| audio thread | not applicable: no engine, render or play path is touched |
| supported platforms / Qt 5 | plain `QString`/`QMenu::tr` only, no Qt-6-only API, no platform API |

Prerequisites confirmed before editing: `EffectHostingMenuTest` is registered in `tests/CMakeLists.txt:1643`
with `LMMS_TEST_PLUGIN_DIR` (line 3034) and `QT_QPA_PLATFORM=offscreen` (line 4524); both changed product
files are already in `tests/fork-sources.txt:1200,2395`, and the test file is already in
`tests/upstream-modifications.txt:2501`; the build tree was configured and `zene` built.

## Regression test

`tests/src/gui/EffectHostingMenuTest.cpp`:

- `theLineExplainsTheHostingState_data/theLineExplainsTheHostingState` - a table over all five states plus
  the empty and unknown cases; each row compares the exact sentence and additionally asserts the label does
  not contain the token itself and contains no `-`. No plugin module is needed.
- `theSubmenuLineExplainsARefusedHosting` - builds a mixer channel whose chain holds an effect the host
  cannot load (the same recipe `aLoadedDummyEffectHasADeviceAddress` uses), reads that device's
  `hosting.state` from `oop.get_state` (asserting it is not empty), builds the Hosting submenu with the
  product call and asserts the first action's text is not the token.
- `theLineNamesTheState` keeps its role but expects the sentence now; its empty-entry assertion is unchanged.
- `dumpSubmenu()` writes the shown submenu to `EFFECT_HOSTING_PROOF_PNG` when that variable is set, the
  convention `tests/src/gui/BitInvaderViewLengthTest.cpp:103-107` already uses. Off by default: the test
  writes no file in a normal run.

## Commands and results (every log in this run's `logs/` folder)

| Step | Command | EXIT |
| --- | --- | --- |
| build the test target (pre-fix) | `cmake --build build --target EffectHostingMenuTest -j4 > logs/build-red-1.log 2>&1; echo EXIT=$?` | 0 |
| RED, product code unmodified | `cd build/tests && ctest -R '^EffectHostingMenuTest$' --output-on-failure > logs/test-red-1.log 2>&1; echo EXIT=$?` | 8 - `Hosting: refused-no-client` in the widget test, raw token in 6 of 7 table rows |
| build the fix | `cmake --build build --target zene EffectHostingMenuTest -j4 > logs/build-green-1.log 2>&1; echo EXIT=$?` | 0 |
| GREEN (+ the submenu PNG) | `EFFECT_HOSTING_PROOF_PNG=logs/gui/effect-hosting-submenu.png ctest -R '^EffectHostingMenuTest$' --output-on-failure > logs/test-green-1.log 2>&1; echo EXIT=$?` | 0 - 100% tests passed out of 1 |
| build the family | `cmake --build build --target DevicePanelTest -j4 > logs/build-family-1.log 2>&1; echo EXIT=$?` | 0 |
| family run | `cd build/tests && ctest -R '^(EffectHostingMenuTest\|DevicePanelTest)$' --output-on-failure > logs/test-family-1.log 2>&1; echo EXIT=$?` | 0 - 100% tests passed out of 2 |
| 4b save the product patch | `git diff -- src/gui/EffectHostingMenu.cpp > logs/fix.patch; echo EXIT=$?` | 0 |
| 4b revert it | `git apply -R logs/fix.patch; echo EXIT=$?` | 0 |
| 4b rebuild reverted | `cmake --build build --target zene EffectHostingMenuTest -j4 > logs/build-4b-reverted.log 2>&1; echo EXIT=$?` | 0 |
| 4b RED | `cd build/tests && ctest -R '^EffectHostingMenuTest$' --output-on-failure > logs/test-4b-red.log 2>&1; echo EXIT=$?` | 8 - same `Hosting: in-process` / `Hosting: refused-no-client` failures |
| 4b re-apply | `git apply logs/fix.patch; echo EXIT=$?` | 0 |
| 4b rebuild | `cmake --build build --target zene EffectHostingMenuTest -j4 > logs/build-4b-reapplied.log 2>&1; echo EXIT=$?` | 0 |
| 4b GREEN restored | `cd build/tests && ctest -R '^EffectHostingMenuTest$' --output-on-failure > logs/test-4b-green.log 2>&1; echo EXIT=$?` | 0 - 100% tests passed out of 1 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | 0 - all 8 rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length: "no new item in your files") |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui > logs/gui-harness-1.log 2>&1; echo EXIT=$?` | 0 - `PASS: shell control-surface driver (every check held)` |

### Screenshots

| file | sha256 | what it shows |
| --- | --- | --- |
| `logs/gui/effect-hosting-submenu.png` (387x75) | `5e3991f13721c54cd687449fde8084cdc356e4c452f6461f550f033756d66673` | the driven Hosting submenu, rendered by `QMenu::grab()` inside the test: `Hosting: stays inside Zene, as this build ships no client for it` over the disabled `Run in a separate process` and `Restart its process` |
| `logs/gui/shell-arrange.png` | `b115fc76c16a2ca9f220ea8c0c9645ecde79f54c544c76a5ea08396b26119ec4` | `window.screenshot` of the running `zene` binary (GUI harness, arrange view) |
| `logs/gui/shell-mix.png` | `be024bd66aa70e1ff3851fec8e36ba71559f59360bfcf975e7fcb0bd175ac556` | the same, mix view |
| `logs/gui/shell-edit.png` | `1c3d179b49c8dd246ed58b6fdc0dc4216f622199e815fa8d50444144392cd35a` | the same, edit view |

The control socket's `window.screenshot` grabs `mainWindow()` or, with `window: "active"`,
`QApplication::activeWindow()` (`src/gui/ControlCommandsShell.cpp:405-427`); a `QMenu` popup is neither, so
the submenu itself is captured by the test's own `grab()` behind `EFFECT_HOSTING_PROOF_PNG` - the seam
`BitInvaderViewLengthTest` already uses for a rendered-widget proof. The socket screenshots above come from
the GUI-harness run of the same binary.

## Siblings checked

- `addEffectHostingMenu` (`src/gui/EffectHostingMenu.cpp:101`): the mode checkbox, its enablement, its
  tooltip and Restart still read the raw `hosting.state` / `can_restart` fields - unchanged, so driving the
  device is untouched.
- Both callers go through the one function: the effect view's context menu
  (`src/gui/EffectView.cpp:179`) and the device card's action menu
  (`src/gui/shell/DeviceActionMenu.cpp:122`).
- The device card already turns the same hosting answer into words
  (`src/gui/shell/DeviceCardState.cpp:63-66`: "Quarantined after repeated crashes", "Crashed - restart it
  from Hosting"), and deliberately stays silent for `refused-no-client` (a device without a client is not a
  problem there) - the menu now follows the same convention; nothing to change.
- The agent surface keeps the tokens on purpose: `oop.get_state`'s `hosting.state`
  (`src/core/ControlCommandsOutOfProcessSupport.cpp:264`) is machine vocabulary and is not a GUI label.
- `hostingStatusText`'s header declaration and doc comment (`include/EffectHostingMenu.h:50-51`) still
  describe it correctly ("the line's text for one device entry"); no header change, but `zene` and both
  test targets were rebuilt anyway.

## Not done / limits

- `theSubmenuFollowsTheDevicesEntry` (pre-existing) skips on this host - "this host loads no effect module" -
  so the separate-process *widget* path was not exercised here; that state's sentence is covered by the
  data-driven row. I added no skip: my new tests need no plugin module.
- I did not right-click an Amplifier in the real application by hand; the evidence is the widget-level test
  and the rendered submenu.
- `ctest` was run for the two tests that cover the changed file, not the whole suite.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** `logs/test-4b-red.log`
  EXIT 8 (`'!line.contains(state)' returned FALSE. (Hosting: refused-no-client)`, and the table rows expect
  the sentence); `logs/test-4b-green.log` EXIT 0, 1/1 passed. Revert/re-apply: `git apply -R logs/fix.patch`
  EXIT 0, `git apply logs/fix.patch` EXIT 0; both rebuilds EXIT 0 (`logs/build-4b-reverted.log`,
  `logs/build-4b-reapplied.log`).
- **Deterministic:** no timers, sleeps or wall-clock reads. Both tests are pure table/string assertions on
  `hostingStatusText`, plus one synchronous widget build: `addEffectHostingMenu` calls
  `ControlRegistry::instance()->invoke("oop.get_state")` and builds the actions in that call, so the action
  text is final when the call returns. The only event-loop touch is `QCoreApplication::processEvents()`
  inside `dumpSubmenu`, which runs only when `EFFECT_HOSTING_PROOF_PNG` is set; it is an event
  synchronisation hook, not a timeout, and the assertions do not depend on it.
- **At the cause and complete:** the single place that formatted the label is fixed
  (`src/gui/EffectHostingMenu.cpp:95-99`) and the mapping covers every token `stateName()` can produce
  (`src/core/OutOfProcessHosting.cpp:155-166`), with an unknown fallback for future ones. Callers and
  siblings listed above; none of them relied on the label being the token (the old assertions did, and they
  are the ones updated here).
- **No collateral damage:** no saved data, project format, command, undo step, limit or audio-thread code is
  touched; `oop.get_state`'s wire vocabulary is unchanged, and the submenu's enabled/checked state still
  comes from the same tokens. `DevicePanelTest` (the device card that reads hosting) still passes.
- **Verdict is FIXED**, not ALREADY-FIXED or FALSE-POSITIVE, so no not-real evidence applies; the pre-fix
  code and the failing run are quoted above.
- **Gates:** `feature_check.py` EXIT 0, all 8 rows PASS (`logs/gates-1.log`).
- **Realtime:** no engine, render, play-handle or mixer-channel code is touched; the added code runs when a
  menu is built, on the GUI thread, and allocates nothing on the audio path.
- **Sibling commands:** no `ControlCommands*`/`ControlReversibilityTable*` file changed, so there is no
  sibling command set to re-check; the fixed code only reads `oop.get_state`.

## Other findings

- `window.screenshot` cannot render a popup menu (see above). A `window: "popup"` variant would let a driver
  see submenu labels; out of scope for this cluster.
- `EffectHostingMenuTest::theSubmenuFollowsTheDevicesEntry` still skips on a host whose test plugin
  directory holds no loadable effect module, although `initTestCase` reports 36 LV2 plugins loaded. That
  skip predates this fix and was left untouched.

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-a-effect-hosting-mode-t04-34b5e30a245f`
-> `logs/submit-check-1.log`, EXIT 0, `RESULT: PASS - submit`, no FAIL item; the five ASK items are the
bullets of `## Self-check` above. The proof manifest for this run is
`~/.config/kads/zene/state/runs/gui-1129-session-a-effect-hosting-mode-t04-34b5e30a245f.r1/logs/proof.json`
(regression-test artifact with `red_exit` 8 / `green_exit` 0, the submenu and shell screenshots with their
sha256, and the gate log).

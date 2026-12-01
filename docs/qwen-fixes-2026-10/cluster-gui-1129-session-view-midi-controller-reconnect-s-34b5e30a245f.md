FIXED

# gui-1129-session-view-midi-controller-reconnect: the Edit item opens a status dialog

Round 1 read the finding against the shipped menu-item contract and reported FALSE-POSITIVE. The send-back
settles that: the owner's acceptance criterion wins over the existing menu record, and it asks for a reachable
Edit-menu status dialog showing bound, live and lost counts, zeros included, instead of a checkbox that only
arms re-connection. This round implements that and replaces round 1's verdict.

## What changed

| File | Change |
| --- | --- |
| `src/gui/MidiReconnectAction.cpp` | The Edit item is no longer checkable and no longer arms anything by itself. Triggering it opens the status dialog: a counts line (`QLabel`, objectName `midiReconnectCounts`) reading what `midi.reconnect_status` reports **including zeros**, a switch (`QCheckBox`, objectName `midiReconnectArm`) that drives `midi.reconnect_arm`, and Close. The dialog is re-created on each request, so the counts are read again rather than left over. The item's own text now always carries the counts (`midiReconnectText`), so the menu never reads as "nothing here"; a reply that failed disables the item and shows the bare name, never a false "0 bound, 0 live, 0 lost". |
| `include/MidiReconnectAction.h` | Same two declarations as before (`addMidiReconnectAction`, `midiReconnectText`), comments updated. The dialog factory and the counts formatter are file-local: no new export, no new file, no registration change (`src/gui/MidiReconnectAction.cpp` and `include/MidiReconnectAction.h` are already in `tests/fork-sources.txt:2420` and `:1283`). |
| `docs/KNOWN-LIMITATIONS.md:2415` | The interface record now describes the dialog (counts with zeros) and the switch. |
| `tests/src/gui/MidiReconnectActionTest.cpp` | Five regression tests, below. |

Arming did not go away: it moved into the dialog, through the same `midi.reconnect_arm` command the checkbox
used. The malformed-config guard from cluster `new-p12-2` still drives it — through the new control.

## Test matrix

| Path | Test | What it proves |
| --- | --- | --- |
| Normal (the finding's path) | `theItemOpensTheStatusDialog` | The Edit item is not checkable; triggering it opens a visible dialog; its counts line reads **`0 bound, 0 live, 0 lost`** on a session with nothing bound; the arm switch is in it. |
| Counts, non-zero | `theTextNamesWhatIsBound` | `midiReconnectText` = `MIDI Controller Reconnect (3 bound, 2 live, 1 lost)`; the dialog's counts line renders the same formatter's text. |
| Reconfiguration | `theDialogSwitchArmsAndDisarms` | Clicking the dialog's switch twice flips `midi.reconnect_status`'s `enabled` both ways, and the switch re-syncs from the reply. |
| Persistence / save guard | `armSwitchDoesNotOverwriteAMalformedConfig` | The same switch again, over a malformed `zene.xml`: the file stays byte-identical. |
| Rendering | `theDialogRenders` | `dialog->grab()` is a real non-empty image under offscreen; with `ZENE_UI_SHOT` set the same grab is saved as the evidence PNG. |
| Failure (reply not ok) | left out, said so | `midi.reconnect_status` declares no `requires` (`src/core/ControlCommandsMidiReconnect.cpp:150-190`) and cannot be unregistered from a test, so a failing reply cannot be produced without tearing the engine down. The branch is `src/gui/MidiReconnectAction.cpp:68-75`: "Status unavailable", switch disabled. Not exercised by a test. |
| Exhaustion | none | The dialog holds no bounded resource. |
| Audio thread | none | All of it is UI-thread widget construction on a menu trigger; no process/render code is touched. |
| Platforms | — | Qt 5/6 API only: `QDialog`, `QVBoxLayout`, `QDialogButtonBox`, `QLabel`, `QCheckBox`, `QPointer`, `qEnvironmentVariable` (Qt 5.10+). No Qt-6-only call, no `windows.h` name. |

## RED and GREEN (steps 4 and 4b)

The product patch, reversed and reapplied, with the test rebuilt each time. Product files in the patch:
`src/gui/MidiReconnectAction.cpp`, `include/MidiReconnectAction.h`.

| Step | Command | Result |
| --- | --- | --- |
| Save the patch | `git diff -- src/gui/MidiReconnectAction.cpp include/MidiReconnectAction.h > logs/fix.patch` | EXIT=0, 162 lines |
| **Reverse** it | `git apply -R logs/fix.patch` | EXIT=0 (`git status`: only the test file modified) |
| Build, fix reverted | `cmake --build build --target zene MidiReconnectActionTest -j4 > logs/build-red-2.log 2>&1` | EXIT=0 |
| **RED**, fix reverted | `ctest -R '^MidiReconnectActionTest$' --output-on-failure > logs/test-red-2.log 2>&1` (from `build/tests`) | **EXIT=8**; `Totals: 2 passed, 5 failed`; `theTextNamesWhatIsBound` ("Actual MIDI Controller Reconnect" vs "...(0 bound, 0 live, 0 lost)"), `theItemOpensTheStatusDialog` (`'!reconnect->isCheckable()' returned FALSE`), `theDialogSwitchArmsAndDisarms`, `theDialogRenders` and `armSwitchDoesNotOverwriteAMalformedConfig` (`'dialog != nullptr' returned FALSE`) all fail |
| Reapply | `git apply logs/fix.patch` | EXIT=0 |
| Build, fix restored | `cmake --build build --target zene MidiReconnectActionTest -j4 > logs/build-green-2.log 2>&1` | EXIT=0; "Built target MidiReconnectActionTest" |
| **GREEN**, fix restored | `ZENE_UI_SHOT=<log>/gui-dialog.png ctest -R '^MidiReconnectActionTest$' -V > logs/test-green-2.log 2>&1` | **EXIT=0**; `Totals: 7 passed, 0 failed, 0 skipped`; all five tests PASS by name |
| Family | `ctest -R 'MidiReconnect\|ControlMidiReconnect' --output-on-failure > logs/test-family-1.log 2>&1` | EXIT=0; `100% tests passed out of 4` (3 passed, `ControlMidiReconnect` skipped — a pre-existing skip in that socket test, not mine) |
| Confirmation at the committed tree | `cmake --build build --target zene MidiReconnectActionTest -j4 > logs/build-head-1.log 2>&1`, then `ZENE_UI_SHOT=<log>/gui-dialog.png ctest -R 'MidiReconnect\|ControlMidiReconnect' --output-on-failure > logs/test-head-1.log 2>&1` | build EXIT=0, test EXIT=0; `100% tests passed out of 4`; `gui-dialog.png` re-rendered with the same sha256, so the committed tree is the tested one |

An earlier identical cycle (`build-red-1.log`, `test-red-1.log`, `build-green-1.log`, `test-green-1.log`,
EXIT=8 then EXIT=0) was run before the last refinement of `showMenuStatus`; the pair above is the final one.

## GUI evidence

The GUI harness is this repository's control-socket run of the real binary under `QT_QPA_PLATFORM=offscreen`
(the environment has no X server: no `Xvfb`, no `xdotool`, no `DISPLAY`), driven by
`logs/gui-drive.py` (launch, `control.ping` until `engine_ready`, `window.get_state`, `window.screenshot`,
`window.command_palette`, `window.screenshot window:"active"`, `control.quit`).

| Step | Command | Result |
| --- | --- | --- |
| Harness run | `python3 logs/gui-drive.py build/zene logs > logs/gui-harness.log 2>&1` | EXIT=0; `zene exit code: 0` |
| Main window | inside the run: `window.screenshot {"path": ".../gui-main-window.png"}` | ok, 1600x1000, sha256 `3b24a1d4672a67003df17138babe55545de296e21c8205b989f5e3c20cd7c4ef` |
| A dialog through the socket | `window.command_palette` then `window.screenshot {"window": "active"}` | ok, **720x460** — the palette dialog, sha256 `5a7633ea5f6b138a2883a9f4492b8c7676eb08fa1a7cb5257cef6d41d94cf31c`. So the socket *can* capture a dialog under offscreen. |
| The new dialog | `ZENE_UI_SHOT=<log>/gui-dialog.png ctest -R '^MidiReconnectActionTest$' -V` (the same offscreen platform, the real widget tree, grabbed by `theDialogRenders`) | EXIT=0; `gui-dialog.png`, sha256 `3272b568a58e441a2885e4a3b57b71a9aa762b77b4630df1b217e76f43ed94be`; it shows `0 bound, 0 live, 0 lost`, `Re-attach unplugged controllers automatically` (checked) and `Close` |

Why the dialog image is not a `window.screenshot`: no control command activates a menu `QAction` (the palette
lists 1039 entries and runs the highlighted one only on a key or click), and this box has no way to send
either. The socket route reaches dialogs that a *command* opens, which the palette capture above proves; the
product's dialog is opened by the menu item, so it is captured from the same widget tree under the same
offscreen platform, and the capture paths are named exactly in the manifest.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED:
  `git apply -R logs/fix.patch`, rebuild (`build-red-2.log` EXIT=0), `ctest` → **EXIT=8**, `Totals: 2 passed,
  5 failed`, failures named above. GREEN: `git apply logs/fix.patch`, rebuild (`build-green-2.log` EXIT=0),
  `ctest` → **EXIT=0**, `Totals: 7 passed, 0 failed, 0 skipped`.
- **The test is deterministic.** No sleeps, timers, wall clock or threads. The dialog is found through
  `QApplication::allWidgets()` by its object name after the action is triggered synchronously; its state comes
  from the same `midi.reconnect_status` the UI calls; the render test only grabs the widget. Inputs are fixed
  JSON objects and fixed byte strings in a `QTemporaryDir`.
- **The fix is at the cause and complete: every caller and sibling checked.** `addMidiReconnectAction` has one
  caller (`src/gui/MainWindow.cpp:434`); nothing else reads `midiReconnectText` or the action's `data()`; the
  command family is untouched (no new command, no schema change, so `ControlCommandsSnapshot` does not move).
  `midi.reconnect_status` and `midi.reconnect_arm` are the same two commands the menu used before; the dialog
  is a new view of them, not a second path.
- **No collateral damage.** No project or config format changes: the arm switch still persists through
  `saveConfigFile()` and the malformed-config guard still holds it (`armSwitchDoesNotOverwriteAMalformedConfig`,
  PASS). The menu item's `data()` now names `midi.reconnect_status` (it is what the item shows); no code reads
  it. A status reply that fails leaves the item disabled with the bare name instead of claiming zeros.
- **GUI evidence.** Given above: harness run EXIT=0 with the main-window and active-window screenshots, and the
  dialog screenshot with its sha256 and the exact command that produced it.
- **Realtime.** Nothing added runs on the audio thread; the change is UI-thread widget construction on a menu
  trigger, `midi.reconnect_status` is read-only, and `midi.reconnect_arm` was already driven from this menu.
- **Undo.** Opening the dialog is not an undo step; the arm switch invokes the same command the checkbox did, so
  the undo behaviour is unchanged.

## Other findings

- The sweep's row for this control carries `tooltip ''`, but `src/gui/MidiReconnectAction.cpp:116-117` sets one,
  and its name for the row ("View MIDI controller reconnect status") appears nowhere in the product. Worth a
  look where the sweep enumerates menu actions.
- `ControlMidiReconnect` skips on this box (pre-existing: it needs a real ALSA-sequencer client); it is listed
  as skipped in `test-family-1.log`, and I added no skip.
- `tests/upstream-modifications.txt:5478` lists `tests/src/gui/MidiReconnectActionTest.cpp` with the reason
  "# A malformed config can be overwritten with defaults" (added by tooling, not by me). Not touched.

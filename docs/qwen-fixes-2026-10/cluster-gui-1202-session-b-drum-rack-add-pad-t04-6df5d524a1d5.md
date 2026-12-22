FIXED

# cluster gui-1202-session-b-drum-rack-add-pad-t04: the drum-rack status line speaks API

Verdict: **REAL, FIXED**. `DrumRackPanel::run` built its success line from the command it had just invoked, so
every successful edit in the Drum Rack Pads window read as a wire id: `track.drum_rack_pad_add: done`,
`track.drum_rack_pad_set: done`, `plugin.load: done`. That is exactly the shape T04 forbids
(`~/.local/share/zene-bunny-fix/ux-sweep/ux-heuristics.md:32`: "raw ids or keys instead of names: snake_case,
ui.menu.x, UUIDs, enums (ugly)"). The fix names the action at each control, so the panel reads
`Add Pad: done`, `Rename pad: done`, `Add Amplifier: done`, `Bypass Amplifier: done`, `Remove Amplifier: done`.

## Evidence of the defect (this branch, before the fix)

- `src/gui/DrumRackPanel.cpp:114` (base `4a2f1a27c`, the line the finding names):
  `m_status->setText(result.ok ? tr("%1: done").arg(command) : result.errorMessage);`
  - the success text is the **command key**; the failure text is the reply verbatim. The panel's seven call sites
    all passed a wire id and nothing else.
- Reproduced in this session on the unmodified product code by the new test (`test-1-red.log`, EXIT=8), which
  prints what the status line held:

  ```
  FAIL!  : DrumRackPanelTest::theStatusLineNamesTheActionNotTheCommand() 'text == QObject::tr("%1: done").arg(action)' returned FALSE. (track.drum_rack_pad_add: done)
  FAIL!  : ... (track.drum_rack_pad_set: done)            <- the name field
  FAIL!  : ... (track.drum_rack_pad_set: done)            <- the trigger-key box
  FAIL!  : ... (track.drum_rack_pad_set: done)            <- the Sample... button
  FAIL!  : ... (plugin.load: done)                        <- Effects > Add Effect > Amplifier
  FAIL!  : ... (plugin.bypass: done)
  FAIL!  : ... (plugin.unload: done)
  ```

  The two ids the sweep saw (`track.drum_rack_pad_add`, `plugin.load`) are the first and the fifth of those.
- The sweep's control is this panel's own Add Pad... button (`src/gui/DrumRackPanel.cpp:76-82`: tooltip "A new pad
  playing a sample file, on the next free key"), opened from the folder's Folder menu
  (`src/gui/TrackFolderMenu.cpp`, "Drum Rack Pads..."). Both are driven for real by the new test.

## The fix (the cause, in one function plus its callers)

`src/gui/DrumRackPanel.cpp` (+`include/DrumRackPanel.h`, 2 declarations):

1. `run()` takes the control's own words: `run(const QString& label, const QString& command, const QJsonObject& args)`
   (`include/DrumRackPanel.h:101-103`, `src/gui/DrumRackPanel.cpp:111-117`). The success line is
   `tr("%1: done").arg(label)` — the same arrangement `TakeLanesPanel::run` already uses
   (`include/TakeLanesPanel.h:83-85`, `src/gui/TakeLanesPanel.cpp:238-243`).
2. `setPad()` passes a label through to it (`include/DrumRackPanel.h:105`, `src/gui/DrumRackPanel.cpp:120-126`).
3. All seven call sites give the words a person reads on the control they used:
   - `Add Pad` — Add Pad... (`:81`)
   - `Rename pad` — the name field (`:171`, via `setPad`)
   - `Set the trigger key` — the trigger-key box (`:180`, via `setPad`)
   - `Replace the sample` — Sample... (`:188`, via `setPad`)
   - `Add %1` — Effects > Add Effect > <effect> (`:262-264`)
   - `Bypass %1` / `Switch %1 On` — the bypass entry, the same words as the menu item (`:272-280`)
   - `Remove %1` — the remove entry (`:273-285`)

Nothing else moves: the commands, their arguments, their replies, the rows, the Effects menu's contents, the
`controlCommand` properties the harness reads, and the failure line (`result.errorMessage`) are byte-for-byte what
they were. No control command was added or changed.

## Test matrix

| path | case | where |
| --- | --- | --- |
| normal (every success line) | click Add Pad..., then the name field, the key box and Sample..., then Effects > Add/Bypass/Remove Amplifier: each status names the action and none contains a command key | `DrumRackPanelTest::theStatusLineNamesTheActionNotTheCommand` |
| failure | Sample... answered with a file that is not there: the line is the engine's own refusal ("…no sample file…") and never `: done` | same test, last block |
| exhaustion | the 65th pad is refused by the command (`ControlCommandsDrumRack.cpp:329-332`, `MaxPads` = 64); the panel shows refusals verbatim, which this fix does not touch | existing `DrumRackPadsTest` (pad-add refusals) + the failure block above |
| reconfiguration | Add Pad... makes a third row and the status and `rowCount()` agree; the rebuilt rows replace the old widgets | new test + existing `thePanelEditsPadsThroughTheCommands` (old labels/buttons deleted) |
| audio thread | not touched: the diff adds no process/play/period code, no allocation, no lock, no signal; it is `QLabel::setText` and `tr()` strings on the GUI thread | `git diff` |
| platforms | `tr`, `QStringLiteral`, `QDir::temp()`, `QToolButton`, `QSpinBox`, `qEnvironmentVariable` (Qt 5.10+); no Qt-6-only API, no absolute-path assertion | `git diff` |

## RED, then GREEN (step 4)

```
cmake --build <worktree>/build --target DrumRackPanelTest -j 4      > build-2-red.log     EXIT=0
cd build/tests && ctest -R DrumRackPanelTest --output-on-failure    > test-1-red.log      EXIT=8   <- RED
cmake --build <worktree>/build --target zene DrumRackPanelTest -j 4 > build-3-green.log   EXIT=0
cd build/tests && ctest -R DrumRackPanelTest --output-on-failure    > test-2-green.log    EXIT=0   <- GREEN
```

Before any edit the same target passed (`test-0-baseline.log`, 1/1, EXIT=0), and the header change rebuilt every
target that includes `include/DrumRackPanel.h`: `zene` (through `src/gui/DrumRackPanel.cpp` and
`src/gui/TrackFolderMenu.cpp`) and `DrumRackPanelTest` (`build-3-green.log`, "Built target zene").

## 4b — the test catches the bug (product hunks only, tests untouched)

`logs/4b-commands.log`, copied verbatim:

```
git diff -- src/gui/DrumRackPanel.cpp include/DrumRackPanel.h > fix.patch                      EXIT=0
git apply -R fix.patch                                                                         EXIT=0
cmake --build build --target DrumRackPanelTest (reverted)                                      EXIT=0
ctest -R DrumRackPanelTest (reverted)                                                          EXIT=8
git apply fix.patch                                                                            EXIT=0
cmake --build build --target zene DrumRackPanelTest (restored)                                 EXIT=0
ctest -R DrumRackPanelTest (restored)                                                          EXIT=0
```

The reverted run fails for the reported reason and only in the new case (`test-6-red-reverted.log`): the seven
assertions quoted above, `0% tests passed, 1 tests failed out of 1`. The restored run: `100% tests passed out of 1`
(`test-7-green-restored.log`). The product patch is `logs/fix.patch`.

## Family (green)

```
cd build/tests && ctest -R 'DrumRackPanelTest|DrumRackPadsTest|TrackFolderMenuTest' --output-on-failure -V
                                                                       > test-8-family-final.log  EXIT=0
```

`100% tests passed out of 3`: `DrumRackPadsTest` 11/11 (the command side: save/reopen, undo/redo, refusals),
`TrackFolderMenuTest` 11/11 (the menu that opens this panel), `DrumRackPanelTest` 5/5 — its two older cases, the
new case, and the init/cleanup pair. `build-4-family-targets.log` EXIT=0 built the two that the first family run
found "Not Run" (`test-3-family.log`).

## Gates (step 5)

`gate-1-feature-check.log` — `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, unpiped
`EXIT=0`, 3 changed files:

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

`gate-0-baseline.log` is the same table on the untouched base (`EXIT=0`, 0 changed files): nothing was red before
this work and nothing is red after it. No gate, limit or baseline was changed. `gate-2-with-report.log` (`EXIT=0`)
is the same table on the tree with this report added.

`submit-check-1.log` — `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
gui-1202-session-b-drum-rack-add-pad-t04-6df5d524a1d5`, `EXIT=0`, `RESULT: PASS - submit`: commits on the branch,
working tree clean, this report, the changed test, and the gates all PASS; its five ASK items are answered one by
one in the Self-check below.

## GUI artifact

The changed entry point driven for real, then rendered (`test-5-shot2.log`, EXIT=0):

```
ZENE_DRUMRACK_SHOT=<logs>/drum-rack-status.png ctest -R DrumRackPanelTest --output-on-failure -V   EXIT=0
QINFO  : DrumRackPanelTest::theStatusLineNamesTheActionNotTheCommand() captured the pad panel with its own
         grab() (no active window on this platform): ".../logs/drum-rack-status.png"
```

The PNG shows the three rows (bassdrum01 36, snare01 37, the new snare02 38), the Add Pad... button, and the
status line **"Add Pad: done"** — the line the sweep saw as `track.drum_rack_pad_add: done`.
`sha256 e0e0cb5f34ef6d1e4e6277e184667281b702c03df64063a4e60fd5036f84fc14`.

The mechanism is the one the two accepted capture harnesses use with the same fallback
(`tests/src/gui/TrackManagerCpuColumnCaptureTest.cpp`, `tests/src/gui/InspectorAddInsertCaptureTest.cpp`): the
test asks the product's `window.screenshot` (`window: "active"`) first and, when the offscreen platform names no
active top-level window, renders the panel with `QWidget::grab()` and says so in the log. `window.screenshot`
itself refuses in a test process that builds no `MainWindow` (`src/gui/ControlCommandsShell.cpp:406-407`:
`mainWindow()`, which is `controlMainWindow()`, is null -> `noInterface`), which is why the fallback fired here and
why the mechanism is recorded rather than claimed.

## Files

```
 include/DrumRackPanel.h                 |  7 ++++---   (run()/setPad() take a label)
 src/gui/DrumRackPanel.cpp               | 31 ++++++++++++++++-------------   (the cause and its 7 call sites)
 tests/src/gui/DrumRackPanelTest.cpp     | 60 ++++++++++++++++++++++++++++++++++  (the regression + capture)
 docs/qwen-fixes-2026-10/cluster-gui-1202-session-b-drum-rack-add-pad-t04-6df5d524a1d5.md   (this report)
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `ctest -R DrumRackPanelTest` **EXIT=8**, seven assertions FALSE on `track.drum_rack_pad_add: done`,
  `track.drum_rack_pad_set: done` (x3), `plugin.load: done`, `plugin.bypass: done`, `plugin.unload: done`
  (`test-6-red-reverted.log`). Restored: **EXIT=0**, `100% tests passed out of 1` (`test-7-green-restored.log`).
  Both built each way (`build-7-red-reverted.log`, `build-8-green-restored.log`, EXIT=0); the command list with
  every exit code is `4b-commands.log`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It clicks the real `QToolButton`s
  (`QTest::mouseClick` on Add Pad... and Sample...) and types into the real `QLineEdit`/`QSpinBox`
  (`QTest::keyClick`/`keyClicks` + Return), triggers the real `QAction`s in the Effects menu, and reads
  `panel->statusText()` — no `QTest::qWait`, no sleep, no threshold. The only seams are the panel's existing
  static sample chooser (`DrumRackPanel::setSampleChooser`, which the older cases already use) and the
  `ZENE_DRUMRACK_SHOT` environment variable, which only writes a PNG. The panel's 500 ms refresh timer cannot
  race the assertions: `refresh()` writes the status line only when `track.drum_rack_get_state` fails
  (`src/gui/DrumRackPanel.cpp:133-137`), and it succeeds throughout this test.
- **The fix is at the cause and complete; every caller and sibling was checked.** Callers of the changed `run()`
  are the seven sites listed above; all now pass the control's words, and `setPad()`'s three callers pass a label
  too. Two paths into the same function family were checked and deliberately left alone because they do not run a
  command through `run()`: `refresh()`'s failure line (`:133-137`, the engine's refusal verbatim) and
  `effectDevices()`'s `plugin.list` (`:290-305`, no status line). The sibling panel
  `src/gui/LayerRackPanel.cpp:120` still has the identical `tr("%1: done").arg(command)` line for the **Layer Rack**
  panel — a different panel with its own statuses and its own finding; it is recorded under Other findings with the
  line rather than changed here, because this finding names the Drum Rack panel and its behaviour outside the bug
  must not change. The header declaration and the definition changed together, and both targets that include the
  header were rebuilt (`zene`, `DrumRackPanelTest`).
- **No collateral damage.** No reply field, error kind, argument schema, command id, undo step, save format or
  control command changed — only which string the status label shows, and only on success. The failure path still
  shows the engine's words (asserted), old projects and saved data are untouched (no serialisation, no model, no
  journal), and no limit or check was added, so nothing can reject a caller that legitimately exceeds one. The
  family run proves it: `DrumRackPadsTest` 11/11 (save/reopen, undo/redo, refusals), `TrackFolderMenuTest` 11/11,
  `DrumRackPanelTest` 5/5 (`test-8-family-final.log`, EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed. The verdict is REAL, evidenced at
  `src/gui/DrumRackPanel.cpp:114` on base `4a2f1a27c` and reproduced by the RED run above.

## Other findings (not fixed here)

1. `src/gui/LayerRackPanel.cpp:120` — the Layer Rack panel's `run()` has the same
   `tr("%1: done").arg(command)` line, so its statuses read `layer.add: done` and kin. Same class, different panel,
   its own finding.
2. `ControlTrackFolderTranscript` fails in this tree on a silent render: `-400.0 dBFS` for every render it makes
   (`test-3-family.log`, EXIT=8). It drives `track.*`, `mixer.*` and `render.*` over the control socket and never
   opens this panel, and the failure is a render producing no audio; it is not caused by this diff and was left as
   found.
3. `src/core/ControlCommandsDrumRack.cpp:276` and `:289` refuse a non-folder or non-pad with the raw id
   (`"%1 is not a folder track (a drum rack is one)"` with `trackIdOf(track)`). The panel would show that verbatim
   through `refresh()` (`src/gui/DrumRackPanel.cpp:135`), but only if its folder stopped being a folder; fixing the
   wording means changing the id vocabulary every command shares, which is out of this finding's scope.

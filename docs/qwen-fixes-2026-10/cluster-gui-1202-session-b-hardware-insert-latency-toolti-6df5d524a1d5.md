FIXED

# Cluster gui-1202-session-b-hardware-insert-latency-toolti-6df5d524a1d5 - the Hardware Insert form printed its raw command id

Luna's GUI sweep (050/m0-train-59, control flip `b-hardware-insert-latency-tooltip: T04`, severity nit): a mixer
channel's Hardware I/O menu > Hardware Insert... opens the shared command form with `Command ID:
mixer.hardware_insert` under its fields, although the menu entry already names the command in words.

## Verdict: REAL

- The producer left the footer flag at its default. `src/gui/shell/ShellMenuParts.cpp:39-50` built
  `CommandCall{QLatin1String(id), fixed, defaults, title, ask, showResult}` - six of the seven fields, so
  `showCommandId` stayed `true` (`include/CommandForm.h:66`). The entry that reaches it was
  `src/gui/MixerHardwareMenu.cpp:148` (then `add(hardware, "Hardware Insert...", "mixer.hardware_insert", self, true)`).
- The footer prints the id whenever that flag is true: `src/gui/CommandForm.cpp:204-212` (`if (m_call.showCommandId)`,
  caption `tr("Command ID: %1")`, object name `commandFormId`).
- The contract that says it should not: `include/CommandForm.h:62-66` - "Off for a dialog a person opened from a menu
  entry that already names the command in words - its title says it, and an id is not a name the interface speaks
  (gui-1129: the launcher's Grid Size...)". The entry says "Hardware Insert...", and the helper titles the form with
  those words minus the ellipsis (`src/gui/shell/ShellMenuParts.cpp:43`), so the dialog already names the command.
- Reproduced in the real dialog before the fix: `logs/test-6-red-rt.log`, EXIT=8,
  `FAIL!  : RealtimeExportMenuTest::theHardwareFormEntriesHideTheirRawCommandId() 'form->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr' returned FALSE. (Hardware Insert... prints the raw command id 'mixer.hardware_insert')`
  at `tests/src/gui/RealtimeExportMenuTest.cpp(133)`.

## Fix (smallest change at the cause)

The shared entry helper gains the flag the call type already has, and the Hardware I/O submenu's form entries opt out:

```cpp
// include/ShellMenuParts.h
 LMMS_EXPORT QAction* add(QMenu* menu, const char* label, const char* id, const QJsonObject& fixed, bool ask,
 	const QJsonObject& defaults = {}, bool showResult = false, bool showCommandId = true);

// src/gui/shell/ShellMenuParts.cpp
 	return addCommandAction(menu, tr(label), QLatin1String(id),
 		[id, fixed, ask, defaults, showResult, title, showCommandId] {
 			CommandCall call{QLatin1String(id), fixed, defaults, title, ask, showResult};
 			call.showCommandId = showCommandId;
 			return call;
 		});

// src/gui/MixerHardwareMenu.cpp - one worded producer for this submenu's dialogs
 QAction* form(QMenu* menu, const char* label, const char* id, const QJsonObject& fixed, bool showResult = false)
 {
 	return add(menu, label, id, fixed, true, {}, showResult, false);
 }
 ...
 	form(hardware, "Hardware Insert...", "mixer.hardware_insert", self);
 	form(hardware, "Render Through Hardware (Real Time)...", "render.realtime", {}, true);
 	form(hardware, "Cue Mixes...", "mixer.cue_master", {});
 	form(hardware, "Interface Channels...", "audio.io_setup", {});
```

The type (`include/CommandForm.h:62-66`) and the shared footer (`src/gui/CommandForm.cpp:204-212`) are untouched, so
every other form keeps its id, and the socket/palette/list surfaces that speak ids are unchanged.

## Callers and siblings checked

| Producer | Form? | Id now | Why that is right |
|---|---|---|---|
| `src/gui/MixerHardwareMenu.cpp:148` Hardware Insert... | yes, `ask` | **hidden** | the finding: the entry names the command in words |
| `src/gui/MixerHardwareMenu.cpp:153` Render Through Hardware (Real Time)... | yes | **hidden** | same submenu and producer: "Render Through Hardware (Real Time)" names render.realtime |
| `src/gui/MixerHardwareMenu.cpp:155` Cue Mixes... | yes | **hidden** | same submenu: "Cue Mixes" names mixer.cue_master |
| `src/gui/MixerHardwareMenu.cpp:156` Interface Channels... | yes | **hidden** | same submenu: "Interface Channels" names audio.io_setup |
| `src/gui/MixerHardwareMenu.cpp:149` Measure Insert Latency | no (`ask` false; floats the reply) | never drawn | no form |
| `src/gui/MixerHardwareMenu.cpp:157` Hardware Routing | no (`ask` false; floats the answer) | never drawn | no form |
| `addSurroundMenu`'s Downmix Options... (`:169`) and every other `menuparts::add` caller | yes | shown (unchanged) | a different submenu, not the reported surface; their default stays `true` |
| `src/gui/CommandPalette.cpp:389`, `src/gui/CommandListDialog.cpp` | yes | shown | those surfaces *are* command ids |

The other way into the same function: `addHardwareMenu` is called from `src/gui/MixerChannelView.cpp:539` (a channel's
context menu) and `src/gui/MixerModeBar.cpp:261` (the mixer mode bar's master menu); both build the entries through
this helper, so both paths are fixed. The wider type - `CommandCall::showCommandId` - is unchanged, and every entry
that does not pass the new argument keeps the documented default. No command, reversibility row or snapshot changed.

## Regression test

`tests/src/gui/RealtimeExportMenuTest.cpp` (the file that already drives this submenu's entries and forms):

- `theHardwareFormEntriesHideTheirRawCommandId` builds the real Hardware I/O menu with `addHardwareMenu`, finds each of
  its four form entries by label, checks the action declares the command, **triggers that action**, and asserts on the
  form it opened: no `commandFormId` label, no label holding a `Command ID:` caption. A description may name a command
  in words (`mixer.hardware_insert_ping` does), so the assertion is on the caption, not on every label.
- `theHardwareInsertFormIsTheCommandsOwnForm` asserts the Hardware Insert dialog is still the command's own form:
  `windowTitle() == "Hardware Insert"` and the five fields `enabled`, `send`, `return`, `mix`, `latency_frames`;
  `ZENE_HARDWARE_INSERT_FORM_SHOT` saves the dialog picture for the evidence run (not an assertion).

No clock, sleep, timer or thread: `QAction::trigger()` runs the slot synchronously and `runCommand` creates and
`show()`s the `CommandForm` inside that call (`src/gui/CommandRun.cpp:144-148`), so `openForm()` sees it at once.

The first version of these two slots sat in `tests/src/gui/MixerWindowsTest.cpp`; the `file-length` gate then failed on
that file (548 code lines, over 500 - it stood at 498 before). The slots moved to `RealtimeExportMenuTest.cpp`, which
already drives this submenu, and `MixerWindowsTest.cpp` is untouched by this cluster.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal - the entry's form | new slot: no id caption, no `Command ID:` label, for all four form entries of the submenu |
| Normal - the form is still the command's | second slot: window title and the five argument fields |
| Normal - every other form keeps its id | `CommandFormTest` (`formtest.units`, a default `session.set_grid` form) and `MasteringReleaseGuiTest` (`mastering.song_add`) in the family run |
| Failure | untouched: a refused run keeps the form open with its reason; the new slots only read the form they opened |
| Exhaustion | not applicable: a caption's presence, no limit or count |
| Reconfiguration | not applicable: `showCommandId` is a property of the call, not saved state; no config or project data is read |
| Audio thread | untouched: UI-thread menu lambdas; no render, process or play code |
| Platforms | a `bool` parameter and a member assignment; Qt 5.15 and Qt 6 compile it (no Qt-6-only API) |

## Commands (EXIT codes copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-hardware-insert-latency-toolti-6df5d524a1d5.r1/logs/`

| Step | Command | EXIT |
|---|---|---|
| RED-first build (test then in MixerWindowsTest) | `cmake --build build --target MixerWindowsTest -j4 > logs/build-1-red.log` | 0 |
| RED-first run | `cd build/tests && ctest -R '^MixerWindowsTest$' --output-on-failure > logs/test-1-red.log` | **8** (`FAIL!` at `MixerWindowsTest.cpp(390)`, 13 passed / 1 failed) |
| GREEN build | `cmake --build build --target zene MixerWindowsTest RealtimeExportMenuTest CommandFormTest MasteringReleaseGuiTest -j4 > logs/build-2-green.log` | 0 |
| GREEN family run | `cd build/tests && ctest -R '^(MixerWindowsTest\|RealtimeExportMenuTest\|CommandFormTest\|MasteringReleaseGuiTest)$' --output-on-failure > logs/test-2-green.log` | **8** (my own text assertion was too broad: the form's description names `mixer.hardware_insert_ping`; narrowed to the `Command ID:` caption) |
| Rebuild after narrowing | `cmake --build build --target MixerWindowsTest -j4 > logs/build-2b-green.log` | 0 |
| Family run | same `ctest -R` as above `> logs/test-2c-green.log` | **0** (4/4) |
| 4b: product diff | `git diff -- include/ShellMenuParts.h src/gui/shell/ShellMenuParts.cpp src/gui/MixerHardwareMenu.cpp > logs/fix.patch` | DIFF_EXIT=0 |
| 4b: revert | `git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| 4b: build without the fix | `cmake --build build --target zene MixerWindowsTest -j4 > logs/build-3-reverted.log` | 0 |
| 4b: run without the fix | `cd build/tests && ctest -R '^MixerWindowsTest$' --output-on-failure > logs/test-3-reverted.log` | **8** (`FAIL!` at `MixerWindowsTest.cpp(390)`) |
| 4b: reapply | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| 4b: build with the fix | `cmake --build build --target zene MixerWindowsTest RealtimeExportMenuTest CommandFormTest MasteringReleaseGuiTest -j4 > logs/build-4-reapplied.log` | 0 |
| 4b: run with the fix | `cd build/tests && ctest -R '^(MixerWindowsTest\|RealtimeExportMenuTest\|CommandFormTest\|MasteringReleaseGuiTest)$' --output-on-failure > logs/test-4-reapplied.log` | **0** (4/4) |
| Gates (first run) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log` | **1**, `FAIL file-length: new file over 500 lines: tests/src/gui/MixerWindowsTest.cpp (548)` |
| Move: revert the test edit | `git diff -- tests/src/gui/MixerWindowsTest.cpp > logs/test-mixerwindows.patch && git apply -R logs/test-mixerwindows.patch` | TESTDIFF_EXIT=0, REVERT_TEST_EXIT=0 |
| RED with the final test: revert product | `git apply -R logs/fix.patch` | REVERT_PRODUCT_EXIT=0 |
| RED build | `cmake --build build --target zene RealtimeExportMenuTest MixerWindowsTest -j4 > logs/build-5-red-rt.log` | 0 |
| RED run | `cd build/tests && ctest -R '^RealtimeExportMenuTest$' --output-on-failure > logs/test-6-red-rt.log` | **8** (`FAIL!` at `RealtimeExportMenuTest.cpp(133)`) |
| GREEN: reapply product | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| GREEN build | `cmake --build build --target zene MixerWindowsTest RealtimeExportMenuTest CommandFormTest MasteringReleaseGuiTest -j4 > logs/build-7-green-rt.log` | 0 |
| GREEN family run | `cd build/tests && ctest -R '^(RealtimeExportMenuTest\|MixerWindowsTest\|CommandFormTest\|MasteringReleaseGuiTest)$' --output-on-failure > logs/test-8-green-family.log` | **0** (4/4) |
| The dialog picture | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_HARDWARE_INSERT_FORM_SHOT=<logs>/shots/hardware-insert-form.png ./RealtimeExportMenuTest theHardwareInsertFormIsTheCommandsOwnForm > logs/test-9-shot.log` | **0** (3 passed, 0 failed, 0 skipped) |
| GUI harness (socket) | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 <logs>/gui-drive.py <worktree>/build/zene <logs>/shots <worktree>/tests > logs/gui-3.log` | **0** (5/5 checks) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log` | **0**, `RESULT: PASS` (8 PASS, 0 FAIL) |

`<worktree>` is this worktree, `<logs>` the log folder above. An earlier harness run, `logs/gui-1.log` (EXIT=1), failed
on two wrong assumptions of that driver itself (a fresh project has one channel; `mixer.hardware_get`'s key is
`latency`, not `latency_frames`); the corrected driver is `logs/gui-drive.py`, and `gui-2.log`/`gui-3.log` are its
passing runs.

## GUI evidence

- `logs/shots/hardware-insert-form.png` - the Hardware Insert dialog the entry leaves on screen, grabbed by the test
  after it triggered the real `QAction`: the command's description, `Channel 1 (ch-3)` fixed, the Enabled / Latency
  (frames) / Mix / Return / Send fields, Run and Cancel - and **no** `Command ID: mixer.hardware_insert` line.
  Driver: the `test-9-shot.log` row above, EXIT=0.
  sha256 `73ad2f161c54e621dc66898cb2ba585d34bbb1c9e384de86fe10cb848077bb55`.
- `logs/shots/zene-hardware-io-mixer.png` - the running `zene` over the control socket with the mixer on screen (the
  panel whose channel menu holds the Hardware I/O submenu), captured by `window.screenshot`; the same driver asked
  `mixer.hardware_get` for that channel and read the insert back. Driver: the `gui-3.log` row above, EXIT=0.
  sha256 `e02d6f071c5c490b2326a181c04d68b11e46031b068fb7245aa64b29657ef3ad`.
- `logs/shots/hardware-insert-form-before.png` (sha256 `bbad2f7392ae6dfda62eee110c66cab80d000d3e876e0f42780675cba0d16fe3`)
  and `logs/shots/hardware-insert-form-after.png` (sha256 `73ad2f161c54e621dc66898cb2ba585d34bbb1c9e384de86fe10cb848077bb55`)
  - the same Hardware Insert dialog from the same slot in two builds that differ only by `logs/fix.patch`: the first
  shows `Command ID: mixer.hardware_insert` under the fields (the finding's own observation), the second does not.
  Drivers: `test-14-before-shot.log` and `test-15-after-shot.log`, both `SHOT_EXIT=0` (3 passed, 0 failed, 0 skipped).
  The after picture is byte-for-byte the earlier `hardware-insert-form.png`, so the two independent builds agree.
- `logs/shots/s1/zene-hardware-io-mixer.png` - the re-verification run of the control-socket harness (`logs/gui-4.log`,
  `GUI_EXIT=0`, 5/5): the real `zene` with the mixer on screen, captured by `window.screenshot`, and the same driver
  read `mixer.hardware_get` back for the channel the submenu is built for. Its sha256 is
  `e02d6f071c5c490b2326a181c04d68b11e46031b068fb7245aa64b29657ef3ad` - byte-identical to the earlier
  `zene-hardware-io-mixer.png`, so the app-level picture reproduces too.

## Re-verification (independent session, same branch)

The whole chain was run again from the committed branch state, so none of the numbers below is taken from the earlier
run: the test binary was rebuilt from these sources, the product files were reverted and reapplied with a freshly
generated patch, and the picture pair was captured in those two builds.

| Step | Command | EXIT |
|---|---|---|
| Build at HEAD | `cmake --build build --target RealtimeExportMenuTest -j4 > logs/build-8-head-test.log` | `BUILD_EXIT=0` |
| GREEN at HEAD | `cd build/tests && ctest -R '^RealtimeExportMenuTest$' --output-on-failure > logs/test-10-head-green.log` | `EXIT=0` (1/1) |
| 4b: product patch | `git diff 13dab9a9f2^ 13dab9a9f2 -- include/ShellMenuParts.h src/gui/MixerHardwareMenu.cpp src/gui/shell/ShellMenuParts.cpp > logs/fix.patch` | `DIFF_EXIT=0` (80 lines) |
| 4b: reverse applies cleanly | `git apply -R --check logs/fix.patch` | `CHECK_REVERT_EXIT=0` |
| 4b: revert | `git apply -R logs/fix.patch` | `REVERT_EXIT=0` |
| 4b: build without the fix | `cmake --build build --target zene RealtimeExportMenuTest -j4 > logs/build-9-red-4b.log` | `BUILD_EXIT=0` (recompiled `gui/shell/ShellMenuParts.cpp.o` and `gui/MixerHardwareMenu.cpp.o`) |
| 4b: RED run | `cd build/tests && ctest -R '^RealtimeExportMenuTest$' --output-on-failure > logs/test-11-red-4b.log` | **`EXIT=8`**: `FAIL!` at `RealtimeExportMenuTest.cpp(133)`, `5 passed, 1 failed` |
| 4b: reapply | `git apply logs/fix.patch` | `APPLY_EXIT=0` |
| 4b: build with the fix | `cmake --build build --target zene RealtimeExportMenuTest MixerWindowsTest CommandFormTest MasteringReleaseGuiTest -j4 > logs/build-10-green-4b.log` | `BUILD_EXIT=0` |
| 4b: GREEN family | `cd build/tests && ctest -R '^(RealtimeExportMenuTest\|MixerWindowsTest\|CommandFormTest\|MasteringReleaseGuiTest)$' --output-on-failure > logs/test-12-green-family.log` | **`EXIT=0`** (4/4) |
| Before picture, product reverted | `git apply -R logs/fix.patch`, `cmake --build build --target zene RealtimeExportMenuTest -j4 > logs/build-11-before-shot.log`, then `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_HARDWARE_INSERT_FORM_SHOT=logs/shots/hardware-insert-form-before.png ./RealtimeExportMenuTest theHardwareInsertFormIsTheCommandsOwnForm > logs/test-14-before-shot.log` | `REVERT_EXIT=0`, `BUILD_EXIT=0`, `SHOT_EXIT=0` (3 passed) |
| After picture, fix re-applied | `git apply logs/fix.patch`, `cmake --build build --target zene RealtimeExportMenuTest MixerWindowsTest CommandFormTest MasteringReleaseGuiTest -j4 > logs/build-12-after-shot.log`, then the same slot with `...-after.png` `> logs/test-15-after-shot.log` | `APPLY_EXIT=0` (status clean), `BUILD_EXIT=0`, `SHOT_EXIT=0` (3 passed) |
| Final family | `cd build/tests && ctest -R '^(RealtimeExportMenuTest\|MixerWindowsTest\|CommandFormTest\|MasteringReleaseGuiTest)$' --output-on-failure > logs/test-16-final-family.log` | `CTEST_EXIT=0` (4/4) |
| GUI harness, control socket | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 <logs>/gui-drive.py <worktree>/build/zene <logs>/shots/s1 <worktree>/tests > logs/gui-4.log` | `GUI_EXIT=0` (5/5 checks, `PASS: gui-1202 hardware insert driver`) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log` | `GATES_EXIT=0`, `RESULT: PASS` (8 PASS, 0 FAIL) |
| Completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-b-hardware-insert-latency-toolti-6df5d524a1d5 > logs/submit-3.log` | `SUBMIT_EXIT=0`, `RESULT: PASS - submit` |

The two pictures are the same dialog, same build settings, same slot - only the product change differs:
`logs/shots/hardware-insert-form-before.png` (no fix) shows `Command ID: mixer.hardware_insert` under the fields;
`logs/shots/hardware-insert-form-after.png` (fix applied) shows the same fields and buttons without that line. That is
the finding's own observation, seen and photographed in the running dialog.

## Self-check

Each submit-check ASK, answered with the evidence:

- **? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  `logs/test-6-red-rt.log` EXIT=8 - product files reverted with `git apply -R logs/fix.patch`
  (REVERT_PRODUCT_EXIT=0), rebuilt (`logs/build-5-red-rt.log` EXIT=0), `FAIL!` at
  `RealtimeExportMenuTest.cpp(133)` "Hardware Insert... prints the raw command id 'mixer.hardware_insert'".
  `logs/test-8-green-family.log` EXIT=0 - patch reapplied (`APPLY_EXIT=0`), rebuilt
  (`logs/build-7-green-rt.log` EXIT=0), 4/4 tests passed, `RealtimeExportMenuTest` among them. The same red/green
  pair was shown earlier in `MixerWindowsTest` (`test-3-reverted.log` EXIT=8, `test-4-reapplied.log` EXIT=0) before
  the slots moved.
  The re-verification run repeated it from the committed tree with its own build: `logs/test-11-red-4b.log` EXIT=8
  (`5 passed, 1 failed`, `FAIL!` at `RealtimeExportMenuTest.cpp(133)`, `REVERT_EXIT=0`, `BUILD_EXIT=0` in
  `logs/build-9-red-4b.log`) and `logs/test-16-final-family.log` CTEST_EXIT=0 (4/4) with `APPLY_EXIT=0` and
  `BUILD_EXIT=0` in `logs/build-12-after-shot.log`. `logs/test-10-head-green.log` is the same test green at HEAD
  before any revert (EXIT=0).
- **? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  No clock, sleep, timer or thread. The seam is `QAction::trigger()`: it runs the connected slot synchronously, and
  `runCommand` creates and `show()`s the `CommandForm` inside that call (`src/gui/CommandRun.cpp:144-148`), so
  `openForm()` reads the form before the action returns. The only values are the literal labels and command ids in
  the slot's `entries` table; the picture is behind `ZENE_HARDWARE_INSERT_FORM_SHOT` and is not an assertion.
- **? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** The cause is the shared producer leaving `showCommandId` at `true`, so `menuparts::add` passes it and
  this submenu's four form entries pass `false` (the table above lists each producer: the four form entries, the two
  entries without forms, the Surround submenu and every other `add` caller, the palette and the Command Lists dialog).
  The other two routes into `addHardwareMenu` (`src/gui/MixerChannelView.cpp:539`, `src/gui/MixerModeBar.cpp:261`)
  build through the same helper and are fixed with it. `CommandCall::showCommandId` and the footer are untouched, so
  every entry that does not pass the new argument is byte-for-byte what it was.
- **? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** The flag is interface state on a call, not project state: no
  serialized field is read or written, no loader, saver or undo record changes, and no limit or check was added. The
  family run shows the forms that keep their id still show it: `CommandFormTest` EXIT=0 (`formtest.units` and a
  default `session.set_grid` form) and `MasteringReleaseGuiTest` EXIT=0 (`mastering.song_add`).
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** Not applicable - the verdict is FIXED, and the reproduction on this branch is `logs/test-6-red-rt.log`
  (EXIT=8) with the contract at `include/CommandForm.h:62-66` and the footer at `src/gui/CommandForm.cpp:204-212`.

Further checks:

- **Realtime, undo, commands:** nothing new on the audio thread (menu construction and a `bool` assignment on the UI
  thread; no render, process or play code touched); no undo step is involved or added; no control command was added or
  changed, so the `ControlCommandsSnapshot` canary is unmoved.
- **Registration and gates.** `include/ShellMenuParts.h`, `src/gui/shell/ShellMenuParts.cpp`,
  `src/gui/MixerHardwareMenu.cpp` and `tests/src/gui/RealtimeExportMenuTest.cpp` are all fork-NEW and already in
  `tests/fork-sources.txt`; no new file was added, so `tests/upstream-modifications.txt` is untouched and both list
  files keep their trailing newline. `logs/gates-2.log` EXIT=0, `RESULT: PASS` (8 PASS, 0 FAIL); the re-verification
  run is `logs/gates-3.log` GATES_EXIT=0, `RESULT: PASS` (8 PASS, 0 FAIL), and `logs/submit-3.log` SUBMIT_EXIT=0,
  `RESULT: PASS - submit`.

## Other findings

None noticed in the code this change touches.

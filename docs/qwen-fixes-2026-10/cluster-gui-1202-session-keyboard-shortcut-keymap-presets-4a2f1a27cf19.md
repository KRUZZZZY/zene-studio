ALREADY-FIXED

# Cluster gui-1202-session-keyboard-shortcut-keymap-presets-4a2f1a27cf19: the Keyboard Shortcuts list has no Presets control

**Verdict: ALREADY-FIXED.** The reported control is on this branch: the editable Keyboard Shortcuts table
(Project tools > Customise > Keyboard Shortcuts... -> `CommandLists::shortcuts()`) carries a **Presets...** menu with
the four shipped maps, each entry running the registered `shortcuts.preset_apply`. It was put there by commit
`3e7bd26d32` ("gui-1202-session-keyboard-shortcut-keymap-presets: the Customise shortcuts list offers the shipped
keyboard maps") for the sibling cluster id `...-6df5d524a1d5`; that commit is an ancestor of this branch's HEAD
(`git merge-base --is-ancestor 3e7bd26d32 HEAD` -> exit 0), and nothing has removed the control since.

I made no product change in this session. I proved the control is present and that its regression test really pins it:
the test passes on HEAD (exit 0) and fails with the product change reversed (exit 8), both runs in this session's logs.

## The code, as it is on this branch

| Where | What it shows |
| --- | --- |
| `src/gui/CommandLists.cpp:222-230` | `ListExtra presets = extra("Presets...", "shortcuts.preset_apply", {}, false);` then one `ListMenuEntry` per `shortcutPresets()` entry (`preset.name`, a `shortcuts.preset_apply` call with `preset` fixed, the description as tooltip, objectName `shortcutPreset_<id>`); `out.extras` (`:231-232`) now ends `Bind a Plug-in... Export... Import... presets resetAll`. |
| `src/gui/CommandListDialog.cpp:161` | `else { button->setMenu(entryMenu(extra, i)); }` - an extra whose `menu` is non-empty becomes a menu button instead of a one-shot button; every other extra keeps `clicked -> runExtra(i)`. |
| `src/gui/CommandListDialog.cpp:346-357` | `entryMenu()` builds the `QMenu` (label, objectName, tooltip, `controlCommand` property, `triggered -> runMenuEntry`), and `runMenuEntry()` (private in `include/CommandListDialog.h:132-133`) refuses an index outside the spec with `InvalidArgs`. |
| `include/CommandListDialog.h:61-68`, `:78-80` | `struct ListMenuEntry {label, call, tip, name}` and `ListExtra::menu`; `extra()`/`readExtra()` (`include/CommandListBuild.h`) leave `menu` empty, so no other list changed shape. |
| `src/gui/CommandLists.cpp:171` + `src/gui/shell/ShellCommandMenusCustomise.cpp:44` | the menu the sweep walked: `populateCustomise()` -> `list(menu, "Keyboard Shortcuts...", [] { return CommandLists::shortcuts(); })`. |
| `src/gui/ControlCommandsShortcuts.cpp:451-459`, `:503` | `applyPreset` writes the timestamped `shortcuts-backup-yyyyMMdd-HHmmss-zzz.json` in the workspace before it replaces the map - the file the criterion names. |
| `docs/050-features/Q050-202.md:10` | the intended contract: "The Keyboard Shortcuts page has a **Presets...** menu that invokes the same commands." The Customise editor is the second surface onto the same command. |
| `tests/src/gui/ShortcutsPageTest.cpp:211-241` | the regression test, `theCustomiseListOffersTheShippedKeyboardMaps`. |

## What I ran in this session

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-keyboard-shortcut-keymap-presets-4a2f1a27cf19.r1/logs`.
Every command below was run from the worktree (`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-keyboard-shortcut-keymap-presets-4a2f1a27cf19`)
unless the command says `build/tests`.

| Step | Command | EXIT | What the log shows |
| --- | --- | --- | --- |
| baseline build | `cmake --build build --target ShortcutsPageTest -j 4 > LOG/build-1-baseline.log 2>&1` | 0 | `[100%] Built target ShortcutsPageTest` |
| **GREEN on HEAD** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-1-green.log 2>&1` | **0** | `1/1 Test #660: ShortcutsPageTest ... Passed 3.94 sec`, `100% tests passed out of 1` |
| the product patch under test | `git diff 3e7bd26d32^ 3e7bd26d32 -- include/CommandListDialog.h src/gui/CommandListDialog.cpp src/gui/CommandLists.cpp > LOG/fix.patch` | 0 | 134 lines: exactly the commit's product hunks, no test hunk |
| proof (4b): reverse it | `git apply -R --3way LOG/fix.patch > LOG/revert-1.log 2>&1` | **0** | `Applied patch to 'src/gui/CommandLists.cpp' cleanly.` (and the dialog + header); `git diff HEAD --stat` after it: `3 files changed, 5 insertions(+), 60 deletions(-)` |
| rebuild reverted | `cmake --build build --target ShortcutsPageTest -j 4 > LOG/build-2-red.log 2>&1` | 0 | `[100%] Built target ShortcutsPageTest`, `EXIT=0` |
| proof (4b): **RED** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-2-red.log 2>&1` | **8** | `FAIL!  : ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps() 'presets != nullptr' returned FALSE. (the customizable Keyboard Shortcuts list has no Presets... control)` at `ShortcutsPageTest.cpp(222)`; `Totals: 8 passed, 1 failed, 0 skipped` |
| proof (4b): restore | `git apply --3way LOG/fix.patch > LOG/restore-1.log 2>&1` | **0** | three `Applied patch ... cleanly` lines; `git diff HEAD` empty and `git status --porcelain` empty afterwards |
| rebuild restored (all header dependants + `zene`) | `cmake --build build --target zene ShortcutsPageTest CommandFormTest PanelShortcutsTest PluginShortcutsTest ShortcutsCommandsTest AccessibilityWalkTest WorkspaceAccessTest ControllerMappingEditorTest -j 4 > LOG/build-3-green-restored.log 2>&1` | 0 | `[100%] Built target ControllerMappingEditorTest`, `EXIT=0` |
| **GREEN again, driven case + capture** | `cd build/tests && ZENE_SHORTCUTS_LIST_SHOT=LOG/shortcuts-list-presets-gui-1202.png ./ShortcutsPageTest theCustomiseListOffersTheShippedKeyboardMaps > LOG/test-3-green-case-screenshot.log 2>&1` | **0** | `PASS   : ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps()`, `Totals: 3 passed, 0 failed, 0 skipped` |
| **GREEN again, whole file** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-4-green-restored.log 2>&1` | **0** | `1/1 Test #660 ... Passed 2.89 sec` |
| family | `cd build/tests && ctest -R '^(ShortcutsPageTest\|CommandFormTest\|PanelShortcutsTest\|PluginShortcutsTest\|ShortcutsCommandsTest\|AccessibilityWalkTest\|WorkspaceAccessTest\|ControllerMappingEditorTest)$' --output-on-failure > LOG/test-5-family.log 2>&1` | **0** | `100% tests passed, 0 tests failed out of 8` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | **0** | `RESULT: PASS` - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files" |

The reverse apply needed `--3way`: a later lane added `RowAction::showCommandId` in the same header hunk region
(`include/CommandListDialog.h:59-63`), so a plain `git apply -R` refuses (`error: patch does not apply`). The 3-way
reverse kept that later line and removed only the gui-1202 additions (the reverse stat is `5 insertions(+), 60
deletions(-)`, not a clean 60/60), so the RED build is HEAD minus this fix, with the other lane's change intact.

## The driven interaction (screenshot)

`LOG/shortcuts-list-presets-gui-1202.png`, 80,967 bytes, sha256
`099bf963bc91c1d1fbf0c262d09081bdf0581912dd116ef326485fd0a05ba6c3`, produced by the driven case above (the case
drives the real widgets: `ShellCommandMenus::populateCustomise` -> the real "Keyboard Shortcuts..." `QAction` ->
the real `CommandListDialog` -> the real `Presets...` menu's `ableton-live` and then `accessibility` `QAction`s). It
shows the table (Scope/ID/Keys/Default/Overridden/Command/Conflict) with the button row ending
`Bind a Plug-in...  Export...  Import...  Presets... ▾  Reset All  Refresh  Close`, and the Results log reading
`Ableton Live: done / Preset: ableton-live / ... Backup: .../shortcuts-backup-20261203-124247-618.json` followed by
`Accessibility: done`. So the control the finding says is missing is visible and its menu applies the maps and writes
the backup file. The capture is the test's own `capture()` helper (the product's `window.screenshot` when the platform
reports the dialog active, else the dialog's `grab()`); the offscreen platform logs `does not support raise()`, and
the image is the dialog's own 1040x640 size, so what it shows is the dialog either way.

## Test matrix (verified, not written before an edit - there was none)

| Path | What it is | Evidence |
| --- | --- | --- |
| normal | real Customise menu -> the list -> `Presets...` -> Ableton Live (`transport.record` reads `F9`) -> Accessibility (`Ctrl+R`); the dialog re-reads its own table after each apply | `test-3-green-case-screenshot.log` exit 0, PNG above |
| failure (refused map) | an id that is not a shipped map is the command's own typed `not_found` (`src/gui/ControlCommandsShortcuts.cpp:476-487`); a menu index outside the spec is `InvalidArgs` (`src/gui/CommandListDialog.cpp:354-357`) | `ShortcutsCommandsTest` in the family run, exit 0; the `InvalidArgs` branch is unreachable from the GUI (the menu is built only from `shortcutPresets()`), so no test drives it - stated, not claimed as covered |
| reconfiguration | the second choice (Accessibility) replaces the first (Ableton Live) and the table reads the new key; every apply writes `shortcuts-backup-<timestamp>.json` first | same driven case (`F9` then `Ctrl+R`, `resultsText()` names the backup) and `ShortcutsCommandsTest::theShippedMapsApplyRoundTripAndLeaveABackup` (backup file exists, restores, round-trips) in the family run |
| exhaustion | the menu holds exactly the four shipped maps (`QCOMPARE(presets->menu()->actions().size(), 4)`); nothing bounds the number of maps beyond that list | driven case, exit 0 |
| audio thread | no engine, play-handle, mixer or period code in the change; the control runs on the GUI thread from a `QPushButton` menu | `git diff 3e7bd26d32^ 3e7bd26d32 --stat`: header + dialog + spec + test + ledger only |
| platforms | Qt 5-compatible API only (`QPushButton::setMenu`, `QMenu::addAction`, `QAction::triggered`); no Qt-6-only call, no POSIX-only path, no `windows.h` name | the same code compiles in this tree; I did not build Qt 5, MSVC or macOS here (see Self-check 6) |

## Why this session made no product change

The defect the finding describes (the Customise list's extras were `Bind a Plug-in...`, `Export...`, `Import...`,
`Reset All`) no longer exists in this tree, and I could not find a second surface in the finding's path that lacks
the control. Editing again would have meant re-implementing a fix that is present and tested - a change with no
defect behind it, and a risk to the canary. The regression test and its RED/GREEN proof above are the evidence that
the behaviour is pinned, not merely present.

## Self-check

1. **ASK: "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Reversed:
   `git apply -R --3way LOG/fix.patch` -> **exit 0** (`LOG/revert-1.log`); rebuild
   `cmake --build build --target ShortcutsPageTest -j 4` -> `EXIT=0` (`LOG/build-2-red.log`); run
   `ctest -R '^ShortcutsPageTest$'` -> **exit 8** (`LOG/test-2-red.log`), `'presets != nullptr' returned FALSE (the
   customizable Keyboard Shortcuts list has no Presets... control)` at `ShortcutsPageTest.cpp(222)`. Restored:
   `git apply --3way LOG/fix.patch` -> **exit 0** (`LOG/restore-1.log`), `git diff HEAD` and `git status --porcelain`
   both empty; rebuild -> `EXIT=0` (`LOG/build-3-green-restored.log`); run -> **exit 0**
   (`LOG/test-4-green-restored.log`). The baseline run on untouched HEAD is `LOG/test-1-green.log`, exit 0.
2. **ASK: "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."** The case itself contains no sleep, no timer, no clock and no random value: it
   triggers real `QAction`s and waits for the dialog with `QTRY_VERIFY_WITH_TIMEOUT(visibleCommandList() != nullptr,
   3000)` - a condition on `QApplication::topLevelWidgets()`, not a duration - then asserts on the dialog's own
   `row()`/`resultsText()` after each trigger. The only timestamp in play is the backup file name the product writes;
   the test asserts the `shortcuts-backup-` prefix, never the value. (`initTestCase` has a pre-existing
   `QTest::qWait(100)` after `qWaitForWindowExposed` of the main window; it is not in this case and gates nothing.)
3. **ASK: "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."** The cause was the spec's extras list having no preset control; the fix
   gives a list extra an optional menu (`ListExtra::menu`, empty by default through `extra()`/`readExtra()`) and fills
   it for `CommandLists::shortcuts()` from `shortcutPresets()`. Callers and siblings checked this session: the four
   callers of `CommandLists::shortcuts()` (`CommandFormTest`, `PanelShortcutsTest`, `PluginShortcutsTest`,
   `ShortcutsPageTest`) and `ControllerMappingEditorTest` (which pins `controllerMappings()`'s extras and must keep
   plain buttons) all pass - 8/8, exit 0. The other window's Presets menu
   (`src/gui/ShortcutsPage.cpp:100-122`) still runs the same `shortcuts.preset_apply` with the same four ids.
4. **ASK: "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."** No command id, argument schema, config key, project format or save journal is in the
   change; `commands_snapshot.json` and the reversibility table are untouched (the gates pass with `0 changed files`
   before my report commit). Saved shortcut sets still load: `ShortcutsCommandsTest` (import/export/backup round trip)
   passes. No limit or check was added that another caller could exceed; `runMenuEntry`'s `InvalidArgs` guard only
   rejects an index outside the spec, and the GUI cannot produce one.
5. **ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** `src/gui/CommandLists.cpp:222-230` (the `Presets...` extra and its four
   `shortcuts.preset_apply` entries) and `src/gui/CommandListDialog.cpp:161` + `:346-357` (the menu button and the
   entries it builds), in commit `3e7bd26d32`, an ancestor of HEAD; the contract is
   `docs/050-features/Q050-202.md:10`. The RED run above is the same tree with exactly that product change reversed.
6. **What I did not verify.** I did not build with Qt 5.15, MSVC or macOS (this box builds Qt 6 only); I did not run
   the whole `ctest` suite, only `ShortcutsPageTest` and the eight-test family; I did not drive the app by hand - the
   real widgets were driven through the offscreen GUI harness, whose screenshot is the record. Nothing on the audio
   thread was touched, so no audio-thread claim is made beyond "the change does not reach it".
7. **Undo and commands.** `shortcuts.preset_apply` is `true_inverse` (`docs/050-features/Q050-202.md:8`); the
   table-side apply is one invoke of that command, and the undo restores the previous overrides in one step. No new
   command id was added, so the `ControlCommandsSnapshot` canary does not move.

## Other findings

- Two different windows are titled "Keyboard Shortcuts": the read-only `ShortcutsPage` (Help) and the editable
  `CommandListDialog` (Customise). That ambiguity is what let the sweep report a missing control on a window that did
  not have it, while the fix for the same cluster id (`...-6df5d524a1d5`) was already on the train. A distinct title
  would prevent a repeat, but `CommandFormTest` pins the current title, so I left it alone.
- The list dialog's button row is nine controls wide now; it resizes, but the row is crowded and may want grouping in
  a later design pass.

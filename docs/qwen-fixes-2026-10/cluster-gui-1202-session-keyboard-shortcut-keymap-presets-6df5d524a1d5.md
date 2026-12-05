FIXED

# Cluster gui-1202-session-keyboard-shortcut-keymap-presets-6df5d524a1d5: Customise keyboard shortcuts omits the preset menu

**Verdict: FIXED (REAL).** Project tools > Customise > Keyboard Shortcuts opens the editable shortcut table
(`CommandListDialog` over `CommandLists::shortcuts()`), and that table had no way to choose a shipped keyboard map:
Accessibility, Ableton Live, FL Studio and Logic Pro were reachable only from the *other* window titled "Keyboard
Shortcuts" (`ShortcutsPage`, Help > Keyboard Shortcuts / `window.shortcuts`). The editable surface now carries the same
**Presets...** menu, running the same four `shortcuts.preset_apply` calls, and its own table re-reads the chosen map.
The regression test drives the real Customise menu, then the Presets... menu; it fails with the product change reverted
(exit 8) and passes with it (exit 0).

## Why this is real, at the code

- `src/gui/shell/ShellCommandMenusCustomise.cpp:44` - `list(menu, "Keyboard Shortcuts...", [] { return CommandLists::shortcuts(); });`
  and `menuparts::list` (`src/gui/shell/ShellMenuParts.cpp:56-67`) opens that spec's `CommandListDialog`, titled
  "Keyboard Shortcuts" (`src/gui/CommandLists.cpp:202-206`).
- Before the fix that spec's extras were `Bind a Plug-in...`, `Export...`, `Import...`, `Reset All`
  (`src/gui/CommandLists.cpp:228-231` in the old tree): no preset control at all, while its rows are exactly the ones a
  map overrides.
- The shipped maps existed and worked on the sibling surface: `src/gui/ShortcutsPage.cpp:100-122` builds a
  `QPushButton("Presets...")` with one `QAction` per `shortcutPresets()` entry, each running `shortcuts.preset_apply`.
  `docs/050-features/Q050-202.md:10` states the contract ("The Keyboard Shortcuts page has a **Presets...** menu") and
  the sweep's own inventory reaches it through the Customise path
  (`.../ux-sweep/session/catalog/part-c.jsonl`, id `c-shortcut-keymap-presets`, `gui` hint
  "Project tools (header button) > Customise > Keyboard Shortcuts... > Presets...", source
  `docs/050-features/Q050-202.md`). Two windows carry the same title; the one the inventory names had the control
  missing, so the observed "no Presets control was visible" is a product gap, not a wrong expectation.
- The command behind it is unchanged and registered:
  `src/gui/ControlCommandsShortcutsRegister.cpp:116-124` (`preset_list`, `preset_apply`), with the four maps in
  `src/gui/ShortcutPresets.cpp:42-66`.

## The fix (cause, not symptom)

1. `include/CommandListDialog.h:61-80` - `ListExtra` gains an optional `QList<ListMenuEntry> menu` (empty by default)
   and `ListMenuEntry {label, call, tip, name}`: a list extra can be **one control for a family of related calls**
   instead of one button per call. `include/CommandListDialog.h:132-133` declares `runMenuEntry(index, entry)`, the
   click-free seam beside `runExtra`.
2. `src/gui/CommandListDialog.cpp:153-163` - an extra with a non-empty `menu` gets `QPushButton::setMenu`, every other
   extra keeps `clicked -> runExtra(i)` exactly as before; `src/gui/CommandListDialog.cpp:338-362` builds that menu
   (label, objectName, tooltip, `controlCommand` property, `triggered -> runMenuEntry`) and validates the entry, so a
   call that is not there is a typed `InvalidArgs` instead of a neighbour's action.
3. `src/gui/CommandLists.cpp:219-232` - `CommandLists::shortcuts()` adds one `Presets...` extra whose menu is built
   from `shortcutPresets()`, each entry a `shortcuts.preset_apply` call with its `preset` fixed - the same ids, names,
   tooltips and action objectNames (`shortcutPreset_<id>`) the page's menu uses.

Callers and siblings checked:

- The page's own Presets menu (`src/gui/ShortcutsPage.cpp:100-122`) is untouched and still runs the same command; both
  surfaces now offer the same four maps under the same ids.
- `extra()` / `readExtra()` (`include/CommandListBuild.h:57-68`) leave `menu` empty, so every other list surface
  (revisions, files, groups, warp markers, rack zones, plug-ins, modules, takes, grooves, safe start, workflows, MIDI
  mappings, templates, markers, clips, sections, note events, snapshots, locks, device presets, render queue, tasks,
  subprojects, mastering, alternatives, theme colours, track manager, memory locations, selections, settings, output
  buses, MIDI parts, layer zones, modulators) builds the identical button row it built before; `ControllerMappingEditorTest`
  (which pins `controllerMappings()`'s extras) passes.
- The four callers of `CommandLists::shortcuts()` - the Customise entry, `PanelShortcutsTest`, `PluginShortcutsTest`,
  `CommandFormTest` - all pass (8/8 family run below).
- Nothing on the audio path, no new command id, no schema/save-config/project-format change: `commands_snapshot.json`
  is not touched, and the reversal table is unchanged.

## Test matrix (before editing)

| Path | What it is | Evidence |
| --- | --- | --- |
| normal | real Customise menu -> the list -> `Presets...` -> Ableton Live -> Accessibility; the dialog's own `transport.record` row reads `F9`, then `Ctrl+R` | `ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps`, exit 0 |
| failure (refused map) | a menu entry naming an unknown map is the command's own typed `not_found` (`src/gui/ControlCommandsShortcuts.cpp:476-487`), covered by `ShortcutsCommandsTest` | family run, exit 0 |
| exhaustion | the menu is only built for the four shipped maps; `runMenuEntry` answers `InvalidArgs` outside them (`src/gui/CommandListDialog.cpp:354-362`) - not exercised by a test (see Self-check 3) | code only |
| reconfiguration | the second choice (Accessibility) replaces the first (Ableton Live) and the table reads the new keys; each apply writes `shortcuts-backup-<timestamp>.json` first | same test (`Ctrl+R` after `F9`, `resultsText()` names the backup); the file itself is proven by `ShortcutsCommandsTest` |
| audio thread | no scheduler, engine or period code touched; the new code runs from a `QPushButton` on the GUI thread | `git diff --stat`: only GUI dialog/spec + header + test + ledger |
| platforms | Qt 5-compatible API only (`QPushButton::setMenu`, `QMenu::addAction`, `QAction::triggered`), no Qt-6-only call, no POSIX path, no Windows macro | the header/dialog build with the same code path the page uses |

## RED / GREEN (step 4 and 4b)

| Step | Command (cwd = worktree unless stated) | EXIT |
| --- | --- | --- |
| baseline build of the test target | `cmake --build build --target ShortcutsPageTest -j 4 > LOG/build-1-baseline.log 2>&1` | 0 |
| RED build, first attempt | `cmake --build build --target ShortcutsPageTest -j 4 > LOG/build-2-red.log 2>&1` | 2 (`QPixmap::save(path, QStringLiteral("PNG"))` - my test's call; fixed to `"PNG"`) |
| RED build | `cmake --build build --target ShortcutsPageTest -j 4 > LOG/build-2b-red.log 2>&1` | 0 |
| **RED run** (test only, no product change) | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-1-red.log 2>&1` | **8** - `FAIL! : ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps() 'presets != nullptr' returned FALSE. (the customizable Keyboard Shortcuts list has no Presets... control)` |
| GREEN build (all touched targets) | `cmake --build build --target zene ShortcutsPageTest CommandFormTest PanelShortcutsTest PluginShortcutsTest ShortcutsCommandsTest AccessibilityWalkTest WorkspaceAccessTest ControllerMappingEditorTest -j 4 > LOG/build-3-green.log 2>&1` | 0 (`Linking CXX executable ../zene`, `Built target zene`) |
| GUI harness run, first attempt | `cd build/tests && ZENE_SHORTCUTS_LIST_SHOT=LOG/shortcuts-list-presets.png ./ShortcutsPageTest theCustomiseListOffersTheShippedKeyboardMaps > LOG/test-2-green-case.log 2>&1` | 1 (`Presets... does not name the shipped maps` - the dialog did not name its entries yet; `ListMenuEntry::name` added) |
| GREEN build | `cmake --build build --target zene ShortcutsPageTest -j 4 > LOG/build-4-green2.log 2>&1` | 0 |
| **GUI harness run** (real menus driven, screenshot) | `cd build/tests && ZENE_SHORTCUTS_LIST_SHOT=LOG/shortcuts-list-presets.png ./ShortcutsPageTest theCustomiseListOffersTheShippedKeyboardMaps > LOG/test-2b-green-case.log 2>&1` | **0** (PNG 1040x640 written) |
| GREEN run, whole file | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-3-green.log 2>&1` | 0 |
| family | `cd build/tests && ctest -R '^(ShortcutsPageTest\|CommandFormTest\|PanelShortcutsTest\|PluginShortcutsTest\|ShortcutsCommandsTest\|AccessibilityWalkTest\|WorkspaceAccessTest\|ControllerMappingEditorTest)$' --output-on-failure > LOG/test-4-family.log 2>&1` | 0 (8/8 passed) |
| 4b: save the product patch | `git diff -- include/CommandListDialog.h src/gui/CommandListDialog.cpp src/gui/CommandLists.cpp > LOG/fix.patch` | 0 (134 lines) |
| 4b: revert the product change | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene ShortcutsPageTest -j 4 > LOG/build-5-proof-red.log 2>&1` | 0 (`BUILD_EXIT=0` in the log) |
| **4b: RED again** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-5-proof-red.log 2>&1` | **8** - the same `'presets != nullptr' returned FALSE` (line 222) |
| 4b: restore | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target zene ShortcutsPageTest -j 4 > LOG/build-6-proof-green.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| **4b: GREEN again** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-6-proof-green.log 2>&1` | **0** |
| Gates | `FEATURE_CHECK_LOG_DIR=LOG python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | 0 - `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") |

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-keyboard-shortcut-keymap-presets-6df5d524a1d5.r1/logs`.

### The driven interaction, as rendered

`LOG/shortcuts-list-presets.png` (sha256 `1c1d5e90c41c69500f40844159dc6b529757503f7b5c4e53712c63c8252b831f`) is the
dialog after the test drove the real widgets: the table (Scope/ID/Keys/Default/Overridden/Command/Conflict), the button
row ending `Set Keys... Unbind Reset | Bind a Plug-in... Export... Import... Presets... ▾ Reset All Refresh Close`, and
the Results log showing both applies - `Ableton Live: done ... Preset: ableton-live ... Backup:
.../shortcuts-backup-20261202-135813-302.json` followed by `Accessibility: done`. The capture is
`window.screenshot window=active` when the platform reports the dialog active, else the dialog's own `grab()` - the
same pair `TrackManagerCpuColumnCaptureTest` records. The offscreen platform does not support `raise()` (`QWARN ...
does not support raise()` in the run log), and the image is 1040x640, the dialog's own size rather than the main
window's, so what the PNG shows is the dialog either way.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R LOG/fix.patch` (exit 0), rebuild `build-5-proof-red.log` (`BUILD_EXIT=0`), run
   `test-5-proof-red.log` -> **exit 8**, `'presets != nullptr' returned FALSE (the customizable Keyboard Shortcuts list
   has no Presets... control)`. Restored: `git apply LOG/fix.patch` (exit 0), rebuild
   `build-6-proof-green.log` (`BUILD_EXIT=0`), run `test-6-proof-green.log` -> **exit 0**. The pre-fix RED run against
   untouched product code is `test-1-red.log`, exit 8, same assertion.
2. **The test is deterministic.** No sleep, no timer, no clock and no random value decides anything. It builds the real
   Customise menu, triggers the real `Keyboard Shortcuts...` action, and waits for the dialog object with
   `QTRY_VERIFY_WITH_TIMEOUT(..., 3000)` - a condition on `QApplication::topLevelWidgets()`, not a duration. It then
   triggers the real `QAction`s of the `Presets...` menu and reads the dialog's own rows (`dialog->row(i)`), so the
   assertion is on the product's refreshed reading. The only timestamp in play is the backup name the product itself
   writes; the test asserts the `shortcuts-backup-` prefix, never the value.
3. **The fix is at the cause and complete.** The cause is the shortcuts spec having no preset extra
   (`src/gui/CommandLists.cpp:228-231`, before), not the dialog being wrong for every list; so the dialog gained an
   opt-in menu extra (empty for every other spec) and the shortcuts spec fills it with the shipped maps. Siblings: the
   page's Presets menu is unchanged and still runs `shortcuts.preset_apply`; both surfaces name the same four maps with
   the same ids and `shortcutPreset_<id>` object names; every other list's button row is byte-for-byte the same code
   path (`extra()` leaves `menu` empty) and the family run (8/8) includes the tests that pin those specs. The one seam
   not exercised by a test is the `InvalidArgs` refusal of an out-of-range `runMenuEntry` entry
   (`src/gui/CommandListDialog.cpp:356-359`): the menu is built only from `shortcutPresets()`, so no GUI path can reach
   it, and I did not add a test for a path the GUI cannot take.
4. **No collateral damage.** No command id, argument schema, config key, project format or save journal changed
   (`git diff --stat`: `include/CommandListDialog.h`, `src/gui/CommandListDialog.cpp`, `src/gui/CommandLists.cpp`,
   the test, and the ledger line). Old projects and saved shortcut sets load exactly as before - `shortcuts.import` /
   `shortcuts.export` / `ui/shortcuts` are untouched, and `ShortcutsCommandsTest` (backup + import/export round trip)
   passes. No limit or check was added that another caller could exceed.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed: the verdict is FIXED, and the pre-fix RED run above shows
   the control missing on this branch.

## Other findings (not fixed here)

- Two different windows are both titled "Keyboard Shortcuts" (the read-only `ShortcutsPage` from Help, and the editable
  `CommandListDialog` from Customise). Giving them distinct titles would remove the ambiguity the sweep walked into, but
  a rename is outside this finding and `CommandFormTest::theCustomizableShortcutsListEndsFromItsOwnCloseControl` pins
  that title.
- The list dialog's button row is now nine controls wide (about 870 px at the default font); it resizes, but the row is
  getting crowded and may want grouping in a later design pass.

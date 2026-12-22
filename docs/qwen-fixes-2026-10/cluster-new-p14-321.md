FIXED

# Cluster new-p14-321 - Rebuilt lazy-menu actions may lose shortcut overrides

## Verdict: REAL

`ShortcutMap::apply()` only gave overrides to the actions that existed during its walk
(`src/gui/ShortcutMap.cpp`, `apply()`), and the repair inside `bindings()` ran only when bindings
were listed. Menus that rebuild their actions every time they are shown therefore lost an override
on the next rebuild:

- View: `src/gui/MainWindow.cpp:562-563` connects `aboutToShow()` to `updateViewMenu()`, which at
  `src/gui/MainWindow.cpp:1518-1520` clears the menu and creates new `QAction`s (e.g. Smooth
  scroll at `:1557`).
- Edit > Controller Templates submenu: `src/gui/MainWindow.cpp:486` connects `aboutToShow()` to
  `populateControllerTemplateMenu`, which at `src/gui/ControllerTemplateMenu.cpp:152-154` clears
  the menu and recreates its actions.
- Siblings with the same pattern, all under the menu bar: Layouts
  (`src/gui/LayoutMenu.cpp:167`, rebuild clears at `:144`), Record > Controller > Bind a Workflow
  (`src/gui/RecordLaunchMenus.cpp:223`, `fillWorkflowBinding` clears at `:153`), MIDI Clock source
  (`src/gui/MidiClockMenu.cpp:244`, `rebuildSourceItems`).

Reproduced before the fix: set an override on View > Smooth scroll, emit the View menu's
`aboutToShow()`, and the recreated action's shortcut was `""` (test-1.log / test-6.log below).

## Fix (at the cause, src/gui/ShortcutMap.cpp)

`apply()` (and `bindings()`, which already repaired live actions as it listed them) now arm every
menu under the bar (`armMenus`, `src/gui/ShortcutMap.cpp:211`, called at `:246` and `:260`):
a one-shot `aboutToShow` handler per menu (guarded by the `zeneShortcutMenuArmed` property, context
object = the menu, so at most one handler ever exists). When a menu shows, `reapplyMenu`
(`:187`) re-derives the menu's path under the bar, gives its whole subtree the stored overrides
(`applySubtree`, which never asks a menu to show itself, so no rebuild is re-entered), and arms any
submenus the rebuild just created. Direct connections run in connect order, and every lazy rebuild
in the bar connects its rebuild handler when its menu is created - before `apply()` first arms it,
or, for a submenu created by a rebuild, before the parent's handler arms it - so the rebuild has
finished when the handler reads the actions. No per-menu call sites needed changing; MacroMenu's
existing `ShortcutMap::apply()` calls after its refresh keep working (arming is idempotent), and no
control command, schema, undo step or save format changed. Header doc updated at
`include/ShortcutMap.h` (`apply()` declaration).

## Regression test

`tests/src/gui/ShortcutsCommandsTest.cpp`:

- `aRebuiltViewMenuKeepsItsShortcutOverride` (`:455`): sets `View ▸ Smooth scroll` to
  `Ctrl+Alt+F12` through `shortcuts.set`, emits the real View menu's `aboutToShow()` (the signal
  showing it emits, which rebuilds it), then reads the live recreated `QAction`'s shortcut
  directly - deliberately not via `shortcuts.list`, which would repair it and mask the bug.
  Optional proof grab (`ZENE_GUI_PROOF_DIR`, the RackMenuTest precedent) captures the rebuilt
  menu showing `Smooth scroll  Ctrl+Alt+F12`.
- `aRebuiltSubmenuKeepsItsShortcutOverride` (`:486`): the same for the lazily rebuilt
  Edit > Controller Templates submenu (`... ▸ Save current mappings as...` = `Ctrl+Alt+F11`).

Deterministic: no sleeps, wall clock or races - the rebuild is driven by emitting `aboutToShow()`
on the real menus. Test matrix: normal path (override survives rebuild, both cases above);
failure path (without the fix both recreated actions have an empty shortcut); reconfiguration
(all shortcut writes - set/reset/import/preset/undo - already funnel through
`storeShortcuts` -> `ShortcutMap::apply`, so reconfiguration re-arms and re-applies; the existing
ShortcutsCommandsTest cases cover set/reset/import/preset/undo/non-string-config and pass);
audio thread (no process/render code touched - menu/GUI thread only, nothing allocated, locked or
logged per audio period); platforms (plain Qt6 `QMenu`/`QSet`/`std::optional`, no Qt6-only API).

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-321.r1/logs/`.
Builds `-j4`; ctest run from `build/tests`; no command whose EXIT is reported was piped.

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (test only) | `cmake --build build --target ShortcutsCommandsTest -j4` | build-3.log | 0 |
| RED run | `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` | test-1.log | 8 (both new cases FAIL: Actual `""`, Expected the override; 13 passed) |
| GREEN build | `cmake --build build --target ShortcutsCommandsTest zene -j4` | build-4.log | 0 |
| GREEN run | `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` | test-2.log | 0 |
| Family build | `cmake --build build --target ShortcutsPageTest PanelShortcutsTest PluginShortcutsTest CommandPaletteTest CommandPaletteFocusTest ControllerTemplateMenuTest -j4` | build-5.log | 0 |
| Family run | `ctest -R '^(ShortcutsCommandsTest\|ShortcutsPageTest\|PanelShortcutsTest\|PluginShortcutsTest\|CommandPaletteTest\|CommandPaletteFocusTest\|ControllerTemplateMenuTest)$' --output-on-failure` | test-3.log | 0 (7/7) |
| 4b revert product | `git diff -- src/gui/ShortcutMap.cpp include/ShortcutMap.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | fix.patch | 0 |
| 4b RED build | `cmake --build build --target ShortcutsCommandsTest -j4` | build-9.log | 0 |
| 4b RED run | `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` | test-6.log | 8 (both new cases FAIL, 13 passed - as in test-1.log) |
| 4b restore product | `git apply .../logs/fix.patch` | - | 0 |
| 4b GREEN build | `cmake --build build --target ShortcutsCommandsTest zene -j4` | build-10.log | 0 |
| 4b GREEN run (family) | `ctest -R '^(ShortcutsCommandsTest\|ShortcutsPageTest\|PanelShortcutsTest\|PluginShortcutsTest\|CommandPaletteTest\|CommandPaletteFocusTest\|ControllerTemplateMenuTest)$' --output-on-failure` | test-7.log | 0 (7/7) |
| 4b GREEN run (single) | `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` | test-8.log | 0 |
| GUI proof | `ZENE_GUI_PROOF_DIR=<log folder> ./ShortcutsCommandsTest aRebuiltViewMenuKeepsItsShortcutOverride` (from build/tests) | gui-1.log | 0 (grab saved=true) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-321` | gates-1.log | 0 (all 8 rows PASS) |

The proof screenshot `view-menu-shortcut-override.png` (sha256
`6be0efa04f842bd64ff8bce0de65b99cd57f33314b84c6321645222c1ef8e700`) is the rebuilt View menu itself,
grabbed by the test after the rebuild: the Smooth scroll row reads `Ctrl+Alt+F12`. It was opened
by emitting the menu's own `aboutToShow()` in the test (the changed entry point), not by calling a
control command for a different widget.

Initial RED build attempts build-1.log/build-2.log exited 2 (missing `<QMenu>`/`<QMenuBar>`
includes in the new test code); fixed in the test itself, build-3.log is the RED build above.

## Self-check

Answers to the submit check's ASK items, with evidence:

1. *Test fails without the fix, passes with it:* with the product change reverted
   (`git apply -R .../logs/fix.patch`, build-9.log EXIT 0) `ctest -R '^ShortcutsCommandsTest$'`
   exits 8 (test-6.log: both new cases FAIL, recreated actions' shortcuts are `""`); restored
   (`git apply`, build-10.log EXIT 0) the same ctest exits 0 (test-8.log). The RED runs are also
   test-1.log (EXIT 8, before the fix existed) and test-2.log (EXIT 0, first GREEN).
2. *Deterministic:* the new cases drive the rebuild by emitting the menu's own `aboutToShow()`
   signal on the real View / Controller Templates menus and read the live `QAction` shortcut
   immediately. No sleeps, no wall-clock timing, no races; the seam is that signal (the same one
   `QMenu` emits when shown, and the one the existing tests in CommandPaletteTest/VideoClipsGuiTest
   emit to rebuild the View menu).
3. *At the cause, every caller and sibling checked:* callers of `ShortcutMap::apply` are the shell
   first-show pass (`src/gui/shell/Shell.cpp:161`), `MacroMenu::followProject`/`refreshIn`
   (`src/gui/MacroMenu.cpp:159,181`) and the `storeShortcuts` write/undo callback
   (`src/gui/ControlCommandsShortcuts.cpp:131-132`, used by set/reset/import/preset); all now arm as
   a side effect of applying, and `bindings()` (`src/gui/ShortcutMap.cpp:246`) arms too, matching
   its existing repair-on-list behaviour. Lazy-rebuild siblings checked and covered centrally: View
   (`MainWindow.cpp:562,1518`), Controller Templates (`MainWindow.cpp:486`,
   `ControllerTemplateMenu.cpp:152`), Layouts (`LayoutMenu.cpp:167`), Bind a Workflow
   (`RecordLaunchMenus.cpp:223`), MIDI Clock source (`MidiClockMenu.cpp:244`); Tools populates once
   (`MainWindow.cpp:1960` guard) and MacroMenu already re-applied after its refresh - both remain
   correct under the idempotent arming.
4. *No collateral damage:* the on-disk override format (`ui/shortcuts` -> `overrides` object) and
   the id scheme (palette-walk label cleaning, reproduced in `menuLabel`) are unchanged, so saved
   shortcuts and old configs load exactly as before; `applyTo`'s remembered-default logic is reused
   unchanged, so a recreated action's code default is still what a reset restores. No limit or
   check was added (arming is a no-op for an already-armed menu, and for a menu no longer under
   the bar). Nothing outside menu-show handling changed behaviour.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence:* not applicable - verdict is FIXED (see Verdict).

- Realtime/audio thread: no audio, process or render code changed (`git diff --stat`: only
  `include/ShortcutMap.h`, `src/gui/ShortcutMap.cpp`, the test, and this report). The new handler
  runs on the GUI thread when a menu is shown; it allocates only there, never per audio period.
- Undo/commands: no control command added or changed; `shortcuts.set/reset/import/preset_apply`
  still write through `storeShortcuts` as one undo step, and their undo callbacks call the same
  `ShortcutMap::apply` (now additionally arming menus, idempotent). Existing undo cases pass.
- Registration: no new product file; the changed files were already registered (feature gates
  `fork-sources` and `all-sources-reproduce` PASS).
- Collateral: stored override format unchanged (`ui/shortcuts` `overrides` object), ids unchanged
  (the subtree walk reproduces the palette walk's label cleaning exactly). A menu not under the
  bar, or a menu deleted before its handler runs, is a no-op (path search fails / QPointer null).
- Local TSan does not run on this box (per the brief); the change is GUI-thread only, with
  QObject-context connections, so no cross-thread state is introduced.

## Other findings

None noticed in scope. (Tools menu populates once only - `m_toolsMenuPopulated` guard,
`src/gui/MainWindow.cpp:1960` - so it had no rebuild-after-apply loss; it is covered by the same
arming anyway.)

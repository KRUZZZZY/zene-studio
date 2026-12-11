FIXED

Cluster: gui-1211-session-keyboard-shortcut-conflict-resol-3aa183147ae4
Title: Shortcut conflict message omits the destination command

## Verdict evidence

REAL (this branch). The finding points at `src/gui/ControlCommandsShortcuts.cpp:240`, the refusal built in `resolveSet()`:

- before: `"%1 is already %2's key in %3; pass force: true to move it here"` with args `.arg(out.keys, out.clash.join(", "), scope)` — key, existing holder(s) and scope only. The destination binding id is absent.
- This run's RED output (before the fix, log `test-1-red.log`) shows the live string: `Ctrl+Alt+F9 is already File ▸ New's key in the menu map; pass force: true to move it here` — the destination `File ▸ Open...` is not named. That is exactly Luna's observed behaviour.

Fix at the cause, one line (`src/gui/ControlCommandsShortcuts.cpp:239-242`): the refusal now reads `"%1 is already %2's key in %3; pass force: true to move it to %4"` and appends the destination `id` as the fourth `.arg()` value. `id` is `resolveSet`'s own parameter (the action the caller is binding), so the message now names both commands for every caller of the single refusal site: the Customise list's Set Keys... form, `shortcuts.set`, and `shortcuts.bind_plugin` (which forwards through `shortcuts.set`, `src/gui/ControlCommandsPluginActions.cpp:165`). No other refusal site for a shortcut clash exists: a grep for the old tail text finds only this one site (re-verified below). Behaviour outside the message is unchanged — the refusal is still typed `Refused`, `force: true` still moves the key and unbinds the other action of the same scope only (`setShortcut`, same file), and persistence through close/reopen already worked and still does (existing tests below).

## Regression tests (RED then GREEN)

`ShortcutsCommandsTest::aClashRefusalNamesBothCommands` (`tests/src/gui/ShortcutsCommandsTest.cpp`) binds `Ctrl+Alt+F9` to one real menu action, tries the same key on a second real menu action, and asserts the refusal names the existing holder, the destination and the key; then forces and asserts only the destination keeps the key. It selects its two actions from `shortcuts.list` (no hardcoded menu text), so it cannot rot with a menu rename.

`ShortcutsPageTest::aClashRefusalInTheFormNamesBothCommands` (`tests/src/gui/ShortcutsPageTest.cpp`) drives the actual Customise > Keyboard Shortcuts... surface: it selects a real row in the `CommandListDialog`, clicks the real `Set Keys...` button, fills the form's `keys` field with `F9` (already bound to a first real action), presses Run, and asserts the form stays open with an error naming both commands. When `ZENE_SHORTCUTS_CONFLICT_SHOT` is set it captures the driven form with the product's own `window.screenshot` (falling back to the form's `grab()` only when the offscreen platform never reports the form active, the same pattern as `ShortcutsPageTest::capture`). Unset, the case is hermetic. The captured image was opened and read this session: it shows `F9 is already File ▸ New's key in the menu map; pass force: true to move it to File ▸ Open...` under the Set Keys form whose ID field reads `File ▶ Open...` (log `shortcut-conflict.png`).

### Commands and EXIT codes (copied from this session's logs)

- Build the new test (RED): `cmake --build build --target ShortcutsCommandsTest -j4` → `build-1.log`, EXIT=0.
- RED run: `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` from `build/tests` → `test-1-red.log`, EXIT=8. `FAIL! : ShortcutsCommandsTest::aClashRefusalNamesBothCommands() 'refused.errorMessage.contains(two.second.id)' returned FALSE. (the refusal does not name the destination 'File ▸ Open...': Ctrl+Alt+F9 is already File ▸ New's key in the menu map; pass force: true to move it here)`. All other cases in the suite passed.
- GREEN build: `cmake --build build --target zene ShortcutsCommandsTest -j4` → `build-2-green.log`, EXIT=0.
- GREEN run: `ctest -R '^ShortcutsCommandsTest$' --output-on-failure` → `test-2-green.log`, EXIT=0 (13 passed).
- Procedure 4b (proves the test catches the bug): `git diff -- src/gui/ControlCommandsShortcuts.cpp > .../logs/fix.patch` (EXIT=0), `git apply -R .../logs/fix.patch` (EXIT=0), rebuild `ShortcutsCommandsTest` → `build-3-reverted.log`, EXIT=0, rerun → `test-3-reverted.log`, EXIT=8 (FAIL again, destination unnamed). Then `git apply .../logs/fix.patch` (EXIT=0), rebuild `zene`+`ShortcutsCommandsTest` → `build-4-restored.log`, EXIT=0, rerun → `test-4-restored.log`, EXIT=0. The same failure shown by the reverted run as in the first RED run.
- GUI form case: build `ShortcutsPageTest` → `build-6-page.log`, EXIT=0 (an earlier `build-5-page.log`, EXIT=2, was a missing `ListTable.h` include in the test, fixed in the test file only; and `test-5-page-shot.log`, EXIT=8, was a hardcoded row id `File ▸ Open...` that this build's menus do not carry — the case now picks its two actions from `shortcuts.list`, like the command test). With `ZENE_SHORTCUTS_CONFLICT_SHOT=.../logs/shortcut-conflict.png`: `ctest -R '^ShortcutsPageTest$'` → `test-6-page-shot.log`, EXIT=0, and the PNG was opened and read (text quoted above).
- Family: `ctest -R '^(ShortcutsCommandsTest|ShortcutsPageTest|PanelShortcutsTest|PluginShortcutsTest)$' --output-on-failure` → first `test-7-family.log`, EXIT=8 only because `PanelShortcutsTest`/`PluginShortcutsTest` executables had never been built in this worktree ("Could not find executable ... Not Run"); after `cmake --build build --target PanelShortcutsTest PluginShortcutsTest -j4` → `build-8-family.log`, EXIT=0, rerun → `test-8-family.log`, EXIT=0 (4/4 passed). `PanelShortcutsTest` covers the panel-scope sibling of the same refusal (the form path over `bindThroughThePage`) and `PluginShortcutsTest` covers `shortcuts.bind_plugin` — both still pass.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `gates-1.log`, EXIT=0. Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item). RESULT: PASS.

## Test matrix

- Normal path: bind an unused key to a menu action → succeeds (existing cases, still passing).
- Failure (the bug): same-scope clash without `force` → typed Refused naming key, existing holder, scope AND destination (new cases, RED/GREEN above).
- Resolution: `force: true` moves the key to the destination and unbinds the holder of the same scope only; the other scope is untouched (`aClashRefusalNamesBothCommands` asserts the forced landing; `PanelShortcutsTest::aScopedClashSurvivesARestart` and `tests/control-panel-shortcuts.py` cover persistence/reopen, already green on this branch and re-run in the family pass).
- Exhaustion / multiple holders: `out.clash` may hold several ids; they are joined with ", " as before, and the destination is appended once — unchanged join behaviour.
- Reconfiguration: preset apply / import / export paths are untouched (covered by `theShippedMapsApplyRoundTripAndLeaveABackup` and the control drivers on the train).
- Audio thread: `resolveSet` runs on the GUI/control thread only (`ControlRegistry` dispatch); the change adds no allocation pattern beyond one `QString::arg` value already formatted by the existing call, no locks, no logging. No control command added, so `ControlCommandsSnapshot` canary is unmoved.
- Platforms: plain `QString::arg` formatting already used in this file; no Qt-version-specific API. Both test files compile under the same CMake targets as before.

## Self-check

- "?"
1. Registration: no new product file, no new test file — both test files already listed in `tests/fork-sources.txt` and `tests/all-sources.txt`; the gates above confirm (fork-sources PASS, all-sources-reproduce PASS).
2. The product change is one message string plus its fourth arg at the single refusal site (`src/gui/ControlCommandsShortcuts.cpp:239-242`); `fix.patch` in the logs holds exactly that diff. No header changed, so no wider rebuild is needed beyond the targets built above (zene, both tests, both sibling tests).
3. Screenshot evidence: `shortcut-conflict.png` in the run logs, produced by `ShortcutsPageTest` driving the real `Set Keys...` button and form, captured via the product's `window.screenshot` (driver command: `ZENE_SHORTCUTS_CONFLICT_SHOT=.../logs/shortcut-conflict.png ctest -R '^ShortcutsPageTest$'`, EXIT=0, log `test-6-page-shot.log`). The image was opened this session and shows both `File ▸ New` and `File ▸ Open...` in the refusal. Its sha256 is recorded in `proof.json`.
4. No saved-data compatibility risk: no store format, schema or default changed; only an error-message string. Old configs load exactly as before (reset/import/export cases still pass).
5. No skips added (`QSKIP`/`QEXPECT_FAIL` absent from both new cases); new test functions are linear (CCN well under 10; the form case's loops are two short scans over the dialog's own rows).

## Self-check answers (submit_check ASK items)

1. REGRESSION FAILS REVERTED / PASSES FIXED: commands test — RED `test-1-red.log` EXIT=8 before the fix; 4b revert `test-3-reverted.log` EXIT=8, re-applied `test-4-restored.log` EXIT=0. Page-form test — same 4b cycle on `ShortcutsPageTest` only: `git apply -R` (EXIT=0), rebuild `build-9-page-reverted.log` EXIT=0, `ctest -R '^ShortcutsPageTest$'` → `test-9-page-reverted.log` EXIT=8 (the form's `errorText()` does not contain the destination, the only failing case; all 8 others pass); `git apply` (EXIT=0), rebuild `build-10-page-restored.log` EXIT=0, rerun with the screenshot env → `test-10-page-restored.log` EXIT=0. Both new cases therefore fail without the product change and pass with it.
2. DETERMINISTIC: no wall-clock, sleeps or races in either new case. The commands case picks two real bound actions from `shortcuts.list` and one fixed unused key (`Ctrl+Alt+F9`); the page case picks two real menu actions the same way, binds `F9` (a fixed string) to the first, drives the real form fields synchronously (`setField` + `accept()`), and reads `errorText()`. The only waits are the suite's existing `qWaitForWindowExposed` in `initTestCase` (pre-existing harness synchronisation, not in the new cases) and the dialog-exposure wait in the page case. No timestamps are read; the screenshot path comes from the `ZENE_SHORTCUTS_CONFLICT_SHOT` environment variable, unset by default so a normal run never touches the filesystem for it.
3. FIX AT THE CAUSE, COMPLETE: the single clash-refusal site `resolveSet()` (`src/gui/ControlCommandsShortcuts.cpp:239-242`) is the only place this message is built (a grep for the old `move it here` tail finds only this site, and after the fix no sibling builds a conflicting message). Every caller of that site benefits: `shortcuts.set` (menu + panel scopes, same code path), the Customise list's `Set Keys...` form (via `CommandForm::accept` → registry), and `shortcuts.bind_plugin` (`ControlCommandsPluginActions.cpp:165` forwards to `shortcuts.set`). The `shortcutcommands::set` inverse (`{id, scope, keys, force:true}`) is unaffected — it replays a successful set, not the refusal.
4. NO COLLATERAL DAMAGE: no store format, schema, default or limit changed — only the refusal message gains the destination id (one appended `QString::arg` value). Old configs and saved shortcut sets load exactly as before (`shortcuts.reset`/`import`/`export` cases in `ShortcutsCommandsTest` all pass; the family pass `test-8-family.log` EXIT=0, 4/4). No new check can reject a legitimate caller — the refusal condition (`!clash.isEmpty() && !force`) is byte-for-byte the same; only its wording grew. Multi-holder clashes still join with ", " as before; `force` behaviour is unchanged.
5. ALREADY-FIXED / FALSE-POSITIVE: not applicable — verdict is FIXED (REAL).
6. SIBLING COMMANDS (each in `src/gui/ControlCommandsShortcuts.cpp` / register, checked this session):
   - `shortcuts.set` — the fixed path itself (`setShortcut` → `resolveSet`); RED/GREEN above.
   - `shortcuts.bind_plugin` (`src/gui/ControlCommandsPluginActions.cpp:146-172`, registered in the same file) — forwards to `shortcuts.set` with `force` passed through when given, and returns its refusal verbatim, so it now also names the destination plug-in binding id; covered by `PluginShortcutsTest` (family PASS).
   - `shortcuts.reset` (`resetShortcuts`) — refuses only unknown ids (`NotFound` naming the id asked for); no clash message, unaffected. Covered by `resettingAnActionNoMenuHasIsRefused` / `aKnownActionAndEveryActionStillReset`.
   - `shortcuts.list` (`listShortcuts`/`bindingJson`) — already names each row's `conflict` ids; no refusal text, unaffected.
   - `shortcuts.import` (`importShortcuts`) — deliberately does NOT refuse clashes; it reports them under `conflicts` after applying (ids + keys + scope). Untouched and still passing (`anImportedValueThatIsNotKeyTextLeavesTheActionBound`, export/import round-trip, control-customisation driver on the train).
   - `shortcuts.export` (`exportShortcuts`) — writes the set; no clash text, unaffected.
   - `shortcuts.preset_list` / `shortcuts.preset_apply` (`listPresets`/`applyPreset`) — preset apply replaces the map after a backup and reports `conflicts` afterwards via `clashesUnder`; it never builds the refusal, unaffected (`theShippedMapsApplyRoundTripAndLeaveABackup`, `everyShippedMapFindsUndoAndRedo` pass).

## Other findings

None observed in this pass. (The sweep's "AcousticDrumset template" is a project template file; the binding surface it exercised is the same `shortcuts.set`/`Set Keys...` path fixed here. The intermediate `build-5-page.log` / `test-5-page-shot.log` failures were faults in this session's first test draft, corrected before the GREEN runs above.)

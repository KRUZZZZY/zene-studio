FIXED

# Cluster gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f: "Plugin Quarantine is a status submenu, not a dialog"

## Verdict: REAL and fixed. Edit > Plugin Quarantine... now opens a quarantine list dialog

Round 1 closed this as a contract question; the reviewer was right that the checklist asks for the
panel itself. The Edit entry no longer builds a submenu: it is one action that opens a `QDialog`
listing every quarantined file, and when the list is empty the dialog says so in words
("No plugins are quarantined."). The quarantine operations moved into the dialog unchanged:
**Quarantine a Plugin File...** (`plugin.scan_cache_quarantine_add`, the existing picker seam),
**Release** for the selected row (`plugin.scan_cache_quarantine_remove`) and **Rescan Plugins**
(`plugin.scan_start`). The counts line (`pluginQuarantineStatusText`) is kept as the dialog's status
line, so the sweep's "80 files in the scan cache, 0 quarantined" now appears **inside the dialog**
above the sentence that nothing is quarantined.

| What | Where |
| --- | --- |
| The dialog: one `QDialog` subclass with the status line, the list, the empty sentence and the three buttons | `src/gui/PluginQuarantineMenu.cpp:72-139` |
| `refresh()` re-reads `plugin.scan_cache_get_state` and rebuilds every control, including the empty state | `src/gui/PluginQuarantineMenu.cpp:141-159` |
| One row per quarantined file; a file that is gone says so; the tooltip is the reason | `src/gui/PluginQuarantineMenu.cpp:161-169` |
| Release the selected row / pick a file / rescan | `src/gui/PluginQuarantineMenu.cpp:171-195` |
| `Edit > Plugin Quarantine...` is an ACTION (`addAction`, not `addMenu`); it opens/re-shows the dialog parented to the menu bar | `src/gui/PluginQuarantineMenu.cpp:197-234` |
| The contract: `QAction* addPluginQuarantineMenu(QMenu*)` returns the action it adds; the dialog is created on trigger | `include/PluginQuarantineMenu.h:40-49` (declaration at `:49`) |
| The only product caller (unchanged call) | `src/gui/MainWindow.cpp:437` |

No control command, reversibility row, snapshot or project format was added or changed: the dialog
drives the four registrations that already existed. No audio-path code, no allocation on the audio
thread, no undo step (a quarantine edit is not project state, as before).

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| Normal | Edit's entry is one action without a submenu, and triggering it opens a visible dialog titled "Plugin Quarantine" with the counts line | `PluginQuarantineMenuTest::theEditEntryOpensTheQuarantineDialog` |
| Empty | zero entries: the list is hidden and the dialog shows "No plugins are quarantined." | `PluginQuarantineMenuTest::theDialogSaysNoPluginIsQuarantined` |
| Populated | the picked file becomes one row whose text is its path and whose tooltip is the reason | `PluginQuarantineMenuTest::aPickedFileIsQuarantinedFromTheDialog` |
| Failure | a second add of the same file is refused and the refusal is shown in the dialog, with the row unchanged | `PluginQuarantineMenuTest::aRefusedAddIsReportedByTheDialog` |
| Populated + missing file | a released file that is gone is labelled "(file gone)"; Release needs a selected row; releasing empties the list and the sentence returns | `PluginQuarantineMenuTest::theListedFileIsReleasedFromTheDialogEvenWhenItIsGone` |
| Reconfiguration | the dialog's Rescan Plugins runs `plugin.scan_start` (background), with no refusal | `PluginQuarantineMenuTest::rescanRunsFromTheDialog` |
| Crash offer (existing) | the crash-quarantined file appears in the dialog and is releasable from it | `PluginQuarantineMenuTest::aCrashQuarantinedPluginIsOfferedOnceAndReleasable` |
| Other caller | the background-scan test now drives the dialog's Rescan button instead of the submenu item | `BackgroundTasksGuiTest::rescanPluginsRunsInTheBackgroundAndTheTasksListStopsIt` |
| Audio thread | none: no process/render/play code touched, no command added | - |
| Save data | none: nothing here is saved with the project; `PluginScanCacheTest` still passes (family run) | `PluginScanCacheTest` |
| Platforms | Qt widgets only (`QDialog`, `QListWidget`, `QPushButton`, `QLabel`, `QHBoxLayout`/`QVBoxLayout`), no Qt-6-only call; the dialog has no `Q_OBJECT` (lambdas only), so no moc ordering issue | - |

Determinism: the tests use a `QTemporaryDir`, a throwaway `LMMS_PLUGIN_SCAN_CACHE`, and the existing
injected picker (`setPluginQuarantinePicker`) and crash-asker seams - no sleeps, no wall-clock reads.
The only wait is the pre-existing bounded `QTRY_VERIFY_WITH_TIMEOUT` for the background scan the test
starts itself.

## RED -> GREEN, proved with the reverse patch (procedure step 4b)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f.r2/logs`.
The product patch is `fix.patch` (src/gui/PluginQuarantineMenu.cpp + include/PluginQuarantineMenu.h).

| # | Command (from the worktree unless noted) | EXIT | Log |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target zene PluginQuarantineMenuTest BackgroundTasksGuiTest -j4` (with the fix) | 0 | `build-2-green.log` |
| 2 | `cd build/tests && ctest -R '^(PluginQuarantineMenuTest\|BackgroundTasksGuiTest)$' --output-on-failure` | 8 | `test-1-green.log` |
| 3 | `cmake --build build --target PluginQuarantineMenuTest -j4` after correcting one wrong expectation in the new crash test (the row shows the full path, so `QCOMPARE(..., plugin + " (file gone)")` instead of `startsWith("libcrashed.so")`) | 0 | `build-3-green-retest.log` |
| 4 | the same ctest | 0 (2/2) | `test-2-green.log` |
| 5 | `git diff -- src/gui/PluginQuarantineMenu.cpp include/PluginQuarantineMenu.h > <logs>/fix.patch` | 0 | - |
| 6 | `git apply -R <logs>/fix.patch` | 0 | - |
| 7 | `cmake --build build --target PluginQuarantineMenuTest BackgroundTasksGuiTest -j4` (product reverted) | 0 | `build-4-red-reverted.log` |
| 8 | `cd build/tests && ctest -R '^(PluginQuarantineMenuTest\|BackgroundTasksGuiTest)$' --output-on-failure` (RED) | **8** | `test-3-red.log` |
| 9 | `git apply <logs>/fix.patch` (fix restored) | 0 | - |
| 10 | `cmake --build build --target zene PluginQuarantineMenuTest BackgroundTasksGuiTest -j4` | 0 | `build-5-green-restored.log` |
| 11 | the same ctest (GREEN) | **0** (2/2) | `test-4-green-restored.log` |
| 12 | `cmake --build build --target PluginScanCacheTest -j4` then `ctest -R '^(PluginQuarantineMenuTest\|BackgroundTasksGuiTest\|PluginScanCacheTest)$'` | 0 (3/3) | `build-6-scan-cache-test.log`, `test-5-family.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8 gates) | `gates-1-feature-check.log` |
| 14 | `cd build/tests && ctest -R '^PluginFormatsDocsGate(SelfTest)?$'` (the docs I edited are gated) | 0 (2/2) | `test-6-docs-gate.log` |

The RED run fails exactly at the finding:

```
FAIL!  : PluginQuarantineMenuTest::theEditEntryOpensTheQuarantineDialog() 'entry->menu() == nullptr' returned FALSE. (Edit > Plugin Quarantine must not open a submenu)
FAIL!  : PluginQuarantineMenuTest::theDialogSaysNoPluginIsQuarantined() 'dialog != nullptr' returned FALSE. ()
FAIL!  : PluginQuarantineMenuTest::aPickedFileIsQuarantinedFromTheDialog() 'dialog != nullptr' returned FALSE. ()
FAIL!  : BackgroundTasksGuiTest::rescanPluginsRunsInTheBackgroundAndTheTasksListStopsIt() 'dialog != nullptr' returned FALSE. (Edit > Plugin Quarantine opens the quarantine dialog)
Totals: 6 passed, 1 failed  /  3 passed, 7 failed  /  0% tests passed, 2 tests failed out of 2
```

Run 1 is recorded for honesty: the first build in this session raced my own edit of the product file
and exited 2 (`build-1-red-tests.log`, an "ambiguating new declaration" error). It is not used as
evidence; runs 5-11 are the red/green pair.

## GUI harness: the driven interaction and its result

The real `build/zene` was started under the sweep's GUI harness (Xvfb/VNC, mouse + keyboard) and the
**Edit menu** was clicked; the entry shows as "Plugin Quarantine..." with no submenu arrow
(`gui/shot-6-edit-menu.png`; the same menu, reopened, is `gui/shot-10-state.png`). Clicking it opened the dialog, and each state was
captured with the control socket's `window.screenshot {"window": "active"}`:

| Screenshot | sha256 | What it shows |
| --- | --- | --- |
| `gui/pq-empty.png` | `de92aa4da9c05d1b50397b9b7c647d3a53c087a84e461b934b03bd3b771d0e42` | the dialog after Edit > Plugin Quarantine... on an empty quarantine: "0 files in the scan cache, 0 quarantined", **"No plugins are quarantined."**, Release (disabled), Quarantine a Plugin File..., Rescan Plugins, Close |
| `gui/pq-populated.png` | `e052f985bf5068cd3fb6e1d810a27d8943d1b9e48e7a8b42f8e6f6e1fd0dc26e` | the same dialog with a quarantined file: "0 files in the scan cache, 1 quarantined" and the row `/usr/lib/libc.so.6` |
| `gui/pq-released.png` | `de92aa4da9c05d1b50397b9b7c647d3a53c087a84e461b934b03bd3b771d0e42` | after selecting the row and clicking **Release**: "0 files in the scan cache, 0 quarantined" and "No plugins are quarantined." again - the operation ran from the dialog |

Commands and exit codes for the harness:

| Command | EXIT | Log |
| --- | ---: | --- |
| `TERRA_GUI_STATE=<logs>/gui/gui-state.json ZENE_HARNESS_DIR=<worktree>/tests .../ux-sweep/venv/bin/python .../ux-sweep/gui.py start <worktree>/build/zene --size 1600x1000` | 0 | `gui-start.log` |
| `... gui.py key alt-e` / `... gui.py click 132 514` (Edit menu, then the entry; the dialog window "Plugin Quarantine" 640x360 appears in `... gui.py windows`) | 0 | - |
| `python3 <logs>/gui/socket-tool.py <socket> screenshot <logs>/gui/pq-empty.png active` (and the populated/released pair; the tool also called `plugin.scan_cache_quarantine_add` and read `plugin.scan_cache_get_state` back as `quarantine: []` after Release) | 0 | - |
| `... gui.py stop` | 0 | `gui-stop.log` |

## Docs updated with the code (same commit)

- `include/PluginQuarantineMenu.h:40-49` - the contract now describes the action and the dialog (`QAction*`).
- `docs/KNOWN-LIMITATIONS.md:1471-1484` - the dated bullet is rewritten (2026-11-29) and records the
  correction: the entry used to be a submenu whose only report was a status line.
- `docs/KNOWN-LIMITATIONS.md:174`, `:634` - the two "adds and releases entries too" sentences now name
  the dialog; "Project tools ▸ Plug-in Modules..." stays the record list.
- `README.md:126-131`, `data/manual/index.html:487-490` - the same wording, so the manual and the
  README no longer describe a submenu.

## Commands after this report (recorded below once run)

| Command | EXIT | Log |
| --- | ---: | --- |
| `git add src/gui/PluginQuarantineMenu.cpp include/PluginQuarantineMenu.h tests/src/gui/PluginQuarantineMenuTest.cpp tests/src/gui/BackgroundTasksGuiTest.cpp README.md data/manual/index.html docs/KNOWN-LIMITATIONS.md docs/qwen-fixes-2026-10/cluster-gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f.md` then `git commit` (commit `d7b0ff985`) | 0 | - |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f` | **0** (`RESULT: PASS - submit`, 5 PASS) | `submit-1.log` |

Round-2 follow-up, all docs-only: `327260d6c` records this commit and the check result, and
`e82a59df4` corrects one screenshot citation (it names `gui/shot-10-state.png`, the reopened
Edit menu, instead of a frame the harness took after the menu had closed). The product code is
unchanged from `d7b0ff985`. Re-running the completion check after these docs-only commits
printed `RESULT: PASS - submit` with EXIT=0 (`submit-3-final.log` at `e82a59df4`, and the
newest run log beside it; the branch head is `4750c118a`).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Yes, proved above: `git apply -R fix.patch` -> rebuild -> `ctest` **EXIT=8**
   (`test-3-red.log`), restore -> rebuild -> `ctest` **EXIT=0** (`test-4-green-restored.log`).
2. **"The test is deterministic."** No sleeps or clock reads: a `QTemporaryDir` HOME, a throwaway
   `LMMS_PLUGIN_SCAN_CACHE` file, the injected picker (`setPluginQuarantinePicker`), the injected
   crash asker, and QTest's bounded `QTRY_VERIFY_WITH_TIMEOUT` for the scan the test starts itself.
3. **"The fix is at the cause and complete: every caller and sibling checked."** The only product
   caller is `src/gui/MainWindow.cpp:437` (it ignores the return, so it compiles unchanged); both
   tests that called `addPluginQuarantineMenu` were updated to the dialog
   (`PluginQuarantineMenuTest`, `BackgroundTasksGuiTest`). The sibling surfaces stay consistent:
   Project tools ▸ Plug-in Modules... (`src/gui/CommandLists.cpp:139-145`) is untouched and still the
   record list, and the crash offer (`offerCrashQuarantine`) still writes the same command.
4. **"No collateral damage."** No command, snapshot, reversibility row or project data changed;
   `PluginScanCacheTest` passes in the same family run, and the docs gate + self-test pass with the
   edited docs. Old projects are untouched (nothing here is project state).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: cite the code."** Not applicable - the
   verdict is FIXED, and the evidence is the RED/GREEN pair plus the harness screenshots.
6. **"Sibling commands consistent"** (asked when command files change): no command file changed.

## Other findings

- The dialog is non-modal and parented to the menu bar, so opening it twice re-uses one window.
  No other Edit-menu behaviour changed.

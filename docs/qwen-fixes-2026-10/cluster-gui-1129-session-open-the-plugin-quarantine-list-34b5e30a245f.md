FALSE-POSITIVE

# Cluster gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f: "Plugin Quarantine is a status submenu, not a dialog"

## Verdict: not a defect. The submenu is the documented, tested contract, and it *is* the list

The sweep clicked **Edit ▸ Plugin Quarantine** and saw the counts line
`80 files in the scan cache, 0 quarantined`; the checklist expected "a panel or dialog".
Three independent sources say the popup is the intended surface, and that with zero entries
it must show exactly what the sweep saw:

1. **The API contract** names it a submenu and lists its rows:
   `include/PluginQuarantineMenu.h:40-47` - "a \"Plugin Quarantine\" **submenu** of @a menu,
   rebuilt from `plugin.scan_cache_get_state` each time it opens - a line with the cache's file and
   quarantine counts, one Release item per quarantined file ..., Quarantine a Plugin File... and
   Rescan Plugins".
2. **The user-facing documentation** describes the observed behaviour word for word:
   `docs/KNOWN-LIMITATIONS.md:1469-1473` - "*(Updated 2026-09-30.)* **Edit ▸ Plugin Quarantine**
   is rebuilt from `plugin.scan_cache_get_state` each time it opens: a line with the cache's file and
   quarantine counts, one **Release** item per quarantined file ..., **Quarantine a Plugin File...**
   ... and **Rescan Plugins** ..., which applies an edit (`PluginQuarantineMenuTest`)."
   `README.md:126-129` and `data/manual/index.html:487-489` say the same: the list of records is
   **Project tools ▸ Plug-in Modules...**, and "**Edit ▸ Plugin Quarantine** adds and releases
   entries too".
3. **The registered regression test** pins that behaviour and is green on this branch
   (`tests/src/gui/PluginQuarantineMenuTest.cpp:96-100` pins the counts line; `:102-144` pins one
   Release row per entry, the cancelled pick, the release, the file-gone label and Rescan).

The checklist's *substance* - "read the list; it may be empty; state that none are quarantined" - is
met: one Release row per quarantined file (`PluginQuarantineMenu.cpp:91-94`), and with none the
counts line reports `0 quarantined` (`:121-123`). What the checklist adds is a *presentation*
preference ("panel or dialog") that no product document asks for. The app also already has the
dialog-style surface the checklist's phrasing suggests - **Project tools ▸ Plug-in Modules...**
opens a `CommandListDialog` (`QDialog`) over `plugin.scan_cache_list` with per-row
**Quarantine...** / **Release** (`src/gui/shell/ShellCommandMenus.cpp:522`,
`src/gui/CommandLists.cpp:139-145`) - but that dialog lists the *cache's records*, not the
quarantine array, so it is not a substitute for the submenu's Release rows.

Turning the submenu into a dialog would be a redesign of documented behaviour (three documents,
one header contract, one registered test, one docs gate that names Plug-in Modules as the GUI
location in `tests/plugin-formats-docs-gate.py`), i.e. a new feature, not a bug fix. No product
file is changed here.

## Code evidence (file:line, read this session)

| What | Where | Text |
| --- | --- | --- |
| The surface the finding points at is a submenu | `src/gui/PluginQuarantineMenu.cpp:128` | `QMenu* quarantine = menu->addMenu(QMenu::tr("Plugin Quarantine"));` |
| Rebuilt on open from the command the finding quotes | `src/gui/PluginQuarantineMenu.cpp:131` | `connect(quarantine, &QMenu::aboutToShow, ..., { rebuild(quarantine); })` |
| The disabled counts line the sweep read | `src/gui/PluginQuarantineMenu.cpp:86-89` | `status = menu->addAction(... pluginQuarantineStatusText(state.result) ...); status->setEnabled(false);` |
| One Release row per quarantine entry | `src/gui/PluginQuarantineMenu.cpp:91-94` | `for (const QJsonValue& entry : state.result.value("quarantine").toArray()) { addReleaseItem(menu, ...); }` |
| The counts text `"%1 files in the scan cache, %2 quarantined"` | `src/gui/PluginQuarantineMenu.cpp:121-123` | `.arg(entry_count).arg(quarantine_count)` |
| The contract: a submenu, not a dialog | `include/PluginQuarantineMenu.h:40-47` | see verdict, point 1 |
| Edit-menu wiring (the only product caller) | `src/gui/MainWindow.cpp:437` | `addPluginQuarantineMenu(edit_menu);` |
| Documented behaviour | `docs/KNOWN-LIMITATIONS.md:1469-1473` | see verdict, point 2 |
| Documented GUI location for the record list | `docs/KNOWN-LIMITATIONS.md:1473-1476`, `README.md:126-129`, `data/manual/index.html:487-489` | "Project tools ▸ Plug-in Modules..." |
| The record-list dialog itself | `src/gui/CommandLists.cpp:139-145`, `src/gui/shell/ShellCommandMenus.cpp:522` | `ListSpec pluginModules()` over `plugin.scan_cache_list`, row actions Quarantine.../Release |
| Pinned by test | `tests/src/gui/PluginQuarantineMenuTest.cpp:96-144` | counts line + Release rows + add/release flow |

## Measured evidence

### 1. The registered test that pins this surface passes

`ctest -R '^PluginQuarantineMenuTest$'` from `build/tests`: `1/1 Test #614: PluginQuarantineMenuTest ... Passed`,
`100% tests passed out of 1`, **EXIT=0** (`test-1-PluginQuarantineMenuTest.log`). It asserts the exact
submenu the sweep described: the counts line text, a `Release libcrashy.so` row with the path and reason
as its tooltip after adding, `(file gone)` after deleting the file, the row's removal on release, the
cancelled picker adding nothing, and `Rescan Plugins` running `plugin.scan_start`.

### 2. The real binary produces that line from `plugin.scan_cache_get_state`

Started `build/zene` with `--control-socket` in a throwaway HOME (scratch probe
`probe-scan-cache-state.py`, not part of the repo) and asked the command the submenu reads on open:

```
"entry_count": 0, "quarantine_count": 0, "quarantine": [], "persistent": true,
counts line the submenu shows: '0 files in the scan cache, 0 quarantined'
quarantine array length (Release rows): 0
RESULT: PASS
EXIT=0   (probe-2-scan-cache-state.log)
```

So `80 files in the scan cache, 0 quarantined` is that reply rendered by
`PluginQuarantineMenu.cpp:121-123`, and the empty `quarantine` array is why no Release row appeared -
exactly the "it may be empty ... stating none are quarantined" half of the checklist.

### 3. The sweep's own triage recorded the same conclusion

`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-55/triage-0.md` line 3
(copied to `sweep-triage-quarantine-panel.jsonl`):

```json
{"id":"session|a-plugin-quarantine-panel","real":false,...,"not_real_why":"The source specifies a submenu, not a panel or dialog. With zero entries it reports the counts and has no release rows, matching the observed “80 files in the scan cache, 0 quarantined” (src/gui/PluginQuarantineMenu.cpp:85-107, 119-132)."}
```

## Commands run and exit codes (copied from the logs)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f.r1/logs`.

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target PluginQuarantineMenuTest -j4` (from the worktree) | 0 | `build-1-QuarantineMenuTest.log` |
| 2 | `cd build/tests && ctest -R '^PluginQuarantineMenuTest$' --output-on-failure` | 0 (1/1 passed) | `test-1-PluginQuarantineMenuTest.log` |
| 3 | `QT_QPA_PLATFORM=offscreen python3 <logs>/probe-scan-cache-state.py` (first attempt) | 1 | `probe-1-scan-cache-state.log` |
| 4 | same probe after fixing its own malformed request id (scratch file, not the repo) | 0 | `probe-2-scan-cache-state.log` |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `gates-1-feature-check.log` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-open-the-plugin-quarantine-list-34b5e30a245f` (before this report was committed) | 1 (`FAIL - 2 item(s)`: "nothing committed since the base", "working tree clean") | `submit-1-precommit.log` |
| 7 | the same command after committing this report | 0 (`RESULT: PASS - submit`) | `submit-2-postcommit.log` |

Run 3 is a scratch-probe bug, reported rather than hidden: the harness requires an integer request id
(`request 'id' must be an integer`), the server closed the connection, and run 4 sends `id: 1`.

## What is not changed, and why that is complete

- No product file, no test file and no documentation file is changed: the verdict is FALSE-POSITIVE and
  the completion check's claim-only path applies.
- Every caller of the surface was checked: `addPluginQuarantineMenu` is called from
  `src/gui/MainWindow.cpp:437` (Edit menu) and from two tests
  (`tests/src/gui/PluginQuarantineMenuTest.cpp:111,189`, `tests/src/gui/BackgroundTasksGuiTest.cpp:188`);
  all four receive the same `QMenu*`.
- The sibling surface (`Project tools ▸ Plug-in Modules...`) already exists and is documented; it is
  named here only to show the checklist's "panel or dialog" is not missing from the product.

## Self-check

Answers to every ASK item from `submit_check.py`, with the evidence.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Not applicable: there is no product change to revert (verdict FALSE-POSITIVE; `git diff --stat` of the
   single commit contains this report only). The behaviour the finding describes is already pinned by
   `PluginQuarantineMenuTest`, which passes on this branch (`ctest`, **EXIT=0**,
   `test-1-PluginQuarantineMenuTest.log`), and would fail if the submenu stopped listing an entry or
   stopped reporting the counts (`tests/src/gui/PluginQuarantineMenuTest.cpp:96-144`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."**
   No test was added. The cited test uses a `QTemporaryDir`, a throwaway `LMMS_PLUGIN_SCAN_CACHE`, an
   injected picker (`setPluginQuarantinePicker`) and an injected asker, so nothing depends on the clock;
   its only wait is the bounded `QTRY_VERIFY_WITH_TIMEOUT(..., 30000)` for the background scan it starts
   itself (`tests/src/gui/PluginQuarantineMenuTest.cpp:142`). The scratch probe's waits are the shared
   harness's bounded ones (`tests/control_socket_harness.py`).
3. **"The fix is at the cause and complete: every caller and sibling was checked."**
   No fix was needed. Callers were enumerated with the fff tools (see "What is not changed"): the Edit
   menu and two tests, all of which take the same `QMenu*` from `addPluginQuarantineMenu`.
4. **"No collateral damage: old projects and saved data still load as before."**
   No product or data file changed; the scan cache format, the quarantine JSON and every command are
   untouched. The only added file is this report.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."**
   `include/PluginQuarantineMenu.h:40-47` (contract: submenu), `docs/KNOWN-LIMITATIONS.md:1469-1473`
   (documented behaviour, dated 2026-09-30 and re-dated 2026-10-15), `src/gui/PluginQuarantineMenu.cpp:128`
   (`addMenu`), `:121-123` (the counts text), `README.md:126-129`, `data/manual/index.html:487-489`, and the
   green `PluginQuarantineMenuTest`.

## Other findings

- Cosmetic, not measured: with zero quarantine entries the submenu adds two separators in a row
  (`src/gui/PluginQuarantineMenu.cpp:90` and `:95` enclose the empty release-row loop). Whether Qt draws
  both was not measured in this session, so it is recorded here rather than asserted; it is out of this
  finding's scope and would change documented behaviour (the counts line) only cosmetically.
- The sweep's checklist line "Open the Plugin Quarantine list" is not derived from any product document:
  the phrase does not occur in the tree (`fff grep`, 0 exact matches). The nearest documented wording is
  "**Edit ▸ Plugin Quarantine** adds and releases entries too", which is what the submenu does.

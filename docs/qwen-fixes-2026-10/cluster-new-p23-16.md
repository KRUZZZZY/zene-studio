FIXED — cluster new-p23-16: plugin.state_load restored a device state without marking the project modified

**Finding (Luna BUG 3, `new:needs_context`):** `plugin.state_load` restores a device's state successfully, but `Engine::getSong()->setModified()` is never called, so `project.get_state` can still report `modified: false` over a project whose content the load changed.

## Decision and evidence

REAL. The handler restored the device and never touched the modified flag:

- `src/core/ControlCommandsPluginState.cpp:198-205` (the state-load handler):
  `ControlResult restored = controlRestoreDeviceState(handle, bytes);` → `if (!restored.ok) { return restored; }` → `control::addUndoStep(...)`. Nothing between the successful restore and the undo step marked the project modified. (These are the line numbers WITH the fix; before it the same three statements sat at `:198-200` with nothing between them.)
- The restore helper does not mark it either, in either branch: `src/core/ControlDeviceState.cpp:160-193` (`controlRestoreDeviceState` → `controlRestoreEffectState` for an effect, `handle.track->loadPreset(dataFile.content())` for an instrument), and `src/core/Track.cpp:1066-1069` (`Track::loadPreset` → `loadTrack(element, true)`).
- `project.get_state` publishes exactly that flag: `src/core/ControlCommandsProjectFiles.cpp:489` — `result.insert(QStringLiteral("modified"), song->isModified());`.
- The same command family already marks it after a successful device restore:
  - `plugin.open_file`, same file: `src/core/ControlCommandsPluginState.cpp:287` — `Engine::getSong()->setModified();` after the instrument's file load and before its `addUndoStep`.
  - the A/B state recall: `src/core/ControlCommandsDeviceCopy.cpp:369` — `Engine::getSong()->setModified();` after `controlRestoreEffectState`.
- RED evidence (log `test-1-red-direct.log`, exit 1): the load restored the parameter (the `QCOMPARE` on the gain passed, 0.75 → 0.25) and then `FAIL! : theStateLoadMarksTheProjectModified() 'song->isModified()' returned FALSE`.

## The fix

`src/core/ControlCommandsPluginState.cpp:200-204`, after the successful restore and before the undo step of the same handler:

```cpp
		ControlResult restored = controlRestoreDeviceState(handle, bytes);
		if (!restored.ok) { return restored; }
		// The restored settings ARE project content (the device's XML is written into
		// the project file), so a successful load dirties the project the way the
		// instrument's file load below does. Without this, project.get_state kept
		// reporting modified:false after the content had changed (new-p23-16).
		Engine::getSong()->setModified();
		control::addUndoStep(
```

A refused document still returns at the `if (!restored.ok)` line, so nothing is marked and no undo step is taken (the second regression case below). One line of behaviour; the command's schema, description and undo step are unchanged.

## Regression test

`tests/src/core/UndoHonestyStateTest.cpp` (the existing home of the `plugin.state_load` tests; no new file, so no manifest or CMake change). Two cases:

- `theStateLoadMarksTheProjectModified` — writes a real device state to a `QTemporaryDir`, changes the device, marks the project clean (`Song::noteProjectSaved`, the state a save leaves), loads the state file, and asserts that the parameter was restored **and** that the project is now modified.
- `aRefusedStateLoadLeavesTheProjectClean` — a `<zenepluginstate plugin="anotherdevice">` document is refused; the device keeps its value and the project stays clean. This pins the fix AFTER the success check (a `setModified()` before it would fail this case).

The device is built in the test (`StateLoadDirtyControls` / `StateLoadDirtyEffect`, one `FloatModel` gain) and appended to the chain of the mixer channel after master, because this build exposes no loadable plugin modules (`UndoHonestyStateTest`'s three instrument-based cases SKIP for that reason). The state commands address it by its own `fx-<n>` id, so the case proves the real command path and cannot skip. No timers, sleeps, threads or injected clocks: every step is a synchronous command call plus a `QTemporaryDir`.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-16.r1/logs`.

| Step | Command (worktree; tests from `build/tests`) | Exit |
|---|---|---|
| RED build | `cmake --build build --target UndoHonestyStateTest -j4` (`build-1-red.log`) | 0 |
| RED run | `./UndoHonestyStateTest theStateLoadMarksTheProjectModified aRefusedStateLoadLeavesTheProjectClean -v2` (`test-1-red-direct.log`) | **1** — `FAIL! 'song->isModified()' returned FALSE` |
| GREEN build | `cmake --build build --target zene UndoHonestyStateTest -j4` (`build-2-green.log`) | 0 |
| GREEN run | same test command (`test-2-green-direct.log`) | **0** — 4 passed |
| GREEN build (test compacted for the 500-line ratchet) | `cmake --build build --target UndoHonestyStateTest -j4` (`build-3-green-compact.log`) | 0 |
| GREEN run (final test text) | same test command (`test-3-green-compact-direct.log`) | **0** |
| Whole binary | `./UndoHonestyStateTest` (`test-4-green-full-binary.log`) | **0** — 12 passed, 0 failed, 3 skipped (the three pre-existing instrument skips) |
| Family build | `cmake --build build --target ControlRegistryTest ControlRegistryDisplayTest ControlRegistryNestingTest ControlRegistryObserverTest ReversibilityUndoTest ReversibilityUndoDeviceTest UndoHonestyTest -j4` (`build-4-family.log`) | 0 |
| Family ctest | `ctest -R "UndoHonesty|ReversibilityUndo|ControlRegistry" --output-on-failure` (`test-6-green-family-built.log`) | 8 — 7/8 pass; `ReversibilityUndoDeviceTest` fails on `the LADSPA host plugin 'ladspaeffect' is not in this build` (see below) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1-feature-check.log`) | **0** — every gate PASS (`complexity`/`file-length`: "no new item in your files") |

The gate table, copied from `gates-1-feature-check.log` (the unpiped exit code is 0):

```
feature-check kads-new-p23-16 (base 34b5e30a2, 2 changed files; logs in .../kads-new-p23-16/build/feature-check)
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

### 4b: the test fails without the product change and passes with it

- `git diff -- src/core/ControlCommandsPluginState.cpp > <logs>/fix.patch` — exit 0 (the patch holds only the product hunk).
- `git apply -R <logs>/fix.patch` — **exit 0**; `git status --short` then listed only the test file.
- Rebuild `cmake --build build --target zene UndoHonestyStateTest ReversibilityUndoDeviceTest -j4` (`build-5-revert.log`) — exit 0.
- `./UndoHonestyStateTest theStateLoadMarksTheProjectModified aRefusedStateLoadLeavesTheProjectClean -v2` (`test-7-revert-direct.log`) — **exit 1**: `FAIL! 'song->isModified()' returned FALSE`; the refused-load case still passed.
- `ctest -R "UndoHonesty|ReversibilityUndo|ControlRegistry" --output-on-failure` (`test-8-revert-family.log`) — **exit 8**: `UndoHonestyStateTest` (my case) and `ReversibilityUndoDeviceTest` failed.
- `git apply <logs>/fix.patch` — **exit 0**; `git status --short` listed both files again.
- Rebuild the same targets (`build-6-reapply.log`) — exit 0.
- `./UndoHonestyStateTest theStateLoadMarksTheProjectModified aRefusedStateLoadLeavesTheProjectClean -v2` (`test-9-reapply-direct.log`) — **exit 0**, 4 passed.
- Final family run (`test-10-final-family.log`) — **exit 8**, and the only failing test is `ReversibilityUndoDeviceTest`, exactly as in the reverted baseline `test-8-revert-family.log`: two cases fail with `the LADSPA host plugin 'ladspaeffect' is not in this build` (`ReversibilityUndoDeviceTest.cpp:337`, `:428`, `:529`). Same failure with and without the change, in a device that does not exist in this build tree; not this fix.

## Caller and sibling audit

Every caller of `controlRestoreDeviceState` was checked:

| Caller | Marks the project modified? | Kept consistent |
|---|---|---|
| `plugin.state_load` (`ControlCommandsPluginState.cpp:198`) | **no → now yes** | fixed here |
| `plugin.open_file` (`ControlCommandsPluginState.cpp:287`) | already yes, before its undo step | unchanged |
| A/B recall (`ControlCommandsDeviceCopy.cpp:369`) | already yes, before `addUndoStep` | unchanged |
| `plugin.preset_load` (`ControlCommandsPluginPreset.cpp:322-324`) | **no** — the same gap, a different command | **not changed** (see Other findings) |
| chain preset apply (`chain.apply` → `ControlChainPresetSupport.cpp:498`) | **no** — the same gap, a different command | not changed (Other findings) |
| undo/redo replay (`controlRestoreCapturedState` → `controlRestoreDeviceState`) | not in the helper, but `ProjectJournal::undo`/`redo` mark the song modified themselves (`src/core/ProjectJournal.cpp:173`, `:225`) | unchanged |

The command surface is unchanged: no command added, no schema, description or reversibility record touched, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` and the `ControlCommandsSnapshot` canary keep their values.

## Other properties

- **Undo:** still one honest step. `control::addUndoStep` runs exactly where it ran before; the new call only sets a flag and emits `Song::modified()`. `control.undo_depth` is untouched by the fix (the refused-load case asserts nothing was recorded).
- **Realtime:** the change is in a control-thread command handler. Nothing was added to any process/render/play path, and `setModified` allocates nothing, takes no lock and does no I/O (it sets a bool and emits a signal).
- **Saved data / old projects:** no file format, schema or reader changed. `plugin.state_load` reads the same documents as before; a refused one still changes nothing.
- **Limits:** none added. The 64 MiB control-data read limit (`ControlDeviceState.cpp:44`) and the snapshot bound are untouched.
- **Portability:** Qt 5.15 / MSVC safe — `QDomDocument`, `QDomElement`, `QTemporaryDir`, `FloatModel`, `EffectControls` are already used by this test binary and its siblings; no Qt-6-only API, no `std::filesystem`, no POSIX path arithmetic.

## Self-check

1. *The regression test FAILS with the product change reverted and PASSES with it (exit codes).* Reverted (`git apply -R fix.patch`): `test-7-revert-direct.log`, **exit 1** — `FAIL! 'song->isModified()' returned FALSE`. Restored (`git apply fix.patch`): `test-9-reapply-direct.log`, **exit 0** — 4 passed. First RED before any fix: `test-1-red-direct.log`, exit 1.
2. *The test is deterministic (no wall-clock timing, sleeps or races).* No timer, sleep, thread or clock is read. The device is constructed in the test (no plugin discovery, no skip), the state file lives in a `QTemporaryDir` the test creates, the "clean" state is produced explicitly by `Song::noteProjectSaved(...)`, and every assertion follows a synchronous `ControlRegistry::invoke`.
3. *The fix is at the cause and complete: every caller and sibling of what I changed was checked and stays consistent.* The cause is the missing mark in the `plugin.state_load` handler, fixed at `ControlCommandsPluginState.cpp:204`, after the success check, before the undo step. Audit table above: the two other successful-restore commands in the family (`plugin.open_file`, the A/B recall) already mark the project; the replay path is covered by `ProjectJournal::undo`/`redo`. The one remaining same-class gap, `plugin.preset_load`, is a different command and is reported under Other findings rather than changed here.
4. *No collateral damage (old projects and saved data load as before; no limit or check added hits other callers).* No format, schema, limit or path rule changed; only a successful restore now dirties the project, and the refused-load case proves a refusal still changes nothing and records no step. `UndoHonestyStateTest`, `UndoHonestyTest`, `ControlRegistryTest`, `ControlRegistryDisplayTest`, `ControlRegistryNestingTest`, `ControlRegistryObserverTest` and `ReversibilityUndoTest` pass with the fix (`test-10-final-family.log`); the single family failure (`ReversibilityUndoDeviceTest`, missing `ladspaeffect` module) is identical in the reverted baseline (`test-8-revert-family.log`).
5. *If the verdict were ALREADY-FIXED or FALSE-POSITIVE...* Not applicable: the verdict is FIXED, and the RED run above plus `ControlCommandsProjectFiles.cpp:489` show the flag was stale before the change.
6. *Sibling commands in the changed command file.* The changed file only registers group `plugin` commands (57 of them, above the check's 30-command sibling cap, so the automated sibling list is empty). Checked by hand: `plugin.state_save`, `plugin.preset_save`, `plugin.preset_remove` and `plugin.preset_rename` write files OUTSIDE the project and say so in their own mechanism text ("the project is untouched") — no dirty flag is due, unchanged. `plugin.state_load` is fixed here. `plugin.open_file` already marks (`:287`). `plugin.preset_load` restores device state and does not mark — the same gap, listed under Other findings. `plugin.param_set` and the device-options writes do mark the project when a value actually changes (`ControlCommandsDeviceParams.cpp:107`, `:300`). `plugin.bypass`, `plugin.load` and `plugin.unload` do not mark it (`ControlCommandsPlugin.cpp` contains no `setModified` at all) — the same family inconsistency, also outside this finding and listed below.

## Other findings

- `plugin.preset_load` (`src/core/ControlCommandsPluginPreset.cpp:322-324`) restores the device state through the same `controlRestoreDeviceState` and does not call `Engine::getSong()->setModified()` either — the same defect class as this finding, one command over. Not changed here: it is outside this bug's scope (rule 4, "behaviour outside the bug does not change") and needs its own RED/GREEN evidence. It should be filed as its own finding.
- `plugin.bypass`, `plugin.load` and `plugin.unload` (`src/core/ControlCommandsPlugin.cpp`) change project content and never call `setModified` either (the file has no `setModified` at all). Same class again, wider than this finding; not touched here.
- `chain.apply` (`src/core/ControlCommandsChainEdit.cpp:117-153`, through `controlApplyChainPreset` at `src/core/ControlChainPresetSupport.cpp:450-538`) replaces a chain and restores every device state without marking the project modified. Same class, a different command; not touched here.
- `ReversibilityUndoDeviceTest` fails in this build tree for two cases that need the `ladspaeffect` module (`the LADSPA host plugin 'ladspaeffect' is not in this build`). It fails identically with and without this change (`test-8-revert-family.log` vs `test-10-final-family.log`), so it is an environment gap, not a regression.

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-16` (`submit-1.log`) — **EXIT 0**, every mechanical item PASS, no FAIL:

```
PRE-SUBMIT CHECK for new-p23-16
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-16.md
  PASS  tests added or changed - tests/src/core/UndoHonestyStateTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five ASK items of that run are answered above (1-5). Item 6 answers the sibling-command question the same check can print; this run printed no such list because the `plugin` group of the changed file has 57 commands (the check caps a sibling list at 30), so the audit is written out by hand instead.

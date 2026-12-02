FIXED

1247: FIXED

# Cluster 1247: "The setlist is written in memory but not saved to the config file"

## Verdict

REAL. `storeSetlist()` set the `session`/`setlist` attribute in `ConfigManager`'s
in-memory map and stopped there. Every other preference writer in the command layer
saves the file after its `setValue`; this one did not, so the setlist a user set, and
the index `session.setlist_go` advanced, were lost on restart (or replaced by whatever
an unrelated save happened to write). One line at the cause fixes the command, its undo
and its redo, because all three go through `storeSetlist()`.

## Evidence (file:line, read this session)

- The cause, before the fix: `src/core/ControlCommandsSessionPerform.cpp:223-228`.
  `storeSetlist` was `setValue("session", "setlist", ...)` and nothing else.
- Its three call sites: `src/core/ControlCommandsSessionPerform.cpp:248` (`session.setlist`),
  `:249` (the undo and redo lambdas, one step: `addUndoStep([before]... [state]...)`) and
  `:271` (`session.setlist_go`, after the project it opens has been loaded).
- The intended contract, stated by the product itself:
  `src/core/ControlReversibilityTableDevices.cpp:251-252` -
  `R("session.setlist", RC::TrueInverse, true, "it writes the setlist preference (config file)", ...)`.
  The command description says the same: `src/core/ControlCommandsSessionPerform.cpp:305-307`
  ("A preference, kept in the config file, not in any project").
- The precedent the fix follows - a preference write saves the file:
  `src/core/ControlCommandsSettings.cpp:101-107` (`writeSetting` -> `saveConfigFile()`),
  `src/core/ControlCommandsBrowserNavigation.cpp:146-153`
  (`saveConfigFile();  // as the other preferences are: a crash must not forget it`),
  `src/core/ControlCommandsSettingsPresets.cpp:143-150`.
- The file is the store a restart reads: `ConfigManager::loadConfigFile`
  (`src/core/ConfigManager.cpp:433-...`) parses the `<zene>` document, and
  `ConfigManager::saveConfigFile` (`src/core/ConfigManager.cpp:646-...`) writes it with
  the `session` element's attributes.

## The fix

`src/core/ControlCommandsSessionPerform.cpp:227`:

```cpp
	ConfigManager::inst()->saveConfigFile();  // as the other preferences are: a crash must not forget it
```

Nothing else changed: not `ConfigManager`, not `setlist_go`'s open-then-store order,
not a command description or schema (so the commands snapshot does not move).

## The regression test

`tests/src/core/SessionPerformTest.cpp`:

- `initTestCase` (`:126-139`) points `ConfigManager` at a file of its own in a
  `QTemporaryDir` with `ConfigManager::loadConfigFile(...)` (`:136`), the product's own
  `--config` override, as `ControlMidiReconnectSharedTest.cpp:76-84` does. Without that
  redirect a save would rewrite the shared `<build dir>/.zenestudio.xml`.
- `setlistInConfigFile` (`:77-90`) reads that file back and returns the
  `<session setlist="...">` object - the store a restart reads, not the in-memory map.
- `theSetlistReachesTheConfigFile` (`:369-400`), the last slot because `setlist_go`
  replaces the song: `session.setlist` once, twice, `control.undo`, `control.redo`, then
  `session.setlist` for a real project and `session.setlist_go`, asserting the file's
  `items` after each write and its `index` before and after the go.

Test matrix covered: normal path (two writes), undo/redo path, the
`session.setlist_go` reconfiguration path (index -1 -> 0), and the refusal path - an
invalid `items` returns at `src/core/ControlCommandsSessionPerform.cpp:236-243`, before
`storeSetlist`, so it cannot write (held by the existing
`aNonArraySetlistIsRefusedAndKeepsTheList`). No audio-thread path: nothing here runs per
period. Platform: the test uses QtCore only.

## Commands and exit codes (this session, logs in the run's log folder)

RED - the test first, no product change:

- `cmake --build build --target SessionPerformTest -j4` -> `logs/build-1-red.log`, EXIT=0
- `cd build/tests && ctest -R "^SessionPerformTest$" --output-on-failure` -> `logs/test-1-red.log`, EXIT=8
  (`FAIL! : SessionPerformTest::theSetlistReachesTheConfigFile() ... Loc: [../../tests/src/core/SessionPerformTest.cpp(379)]`:
  the file held the project path an earlier `project.open` saved, not the setlist just set.)

GREEN - with the one-line fix:

- `cmake --build build --target SessionPerformTest -j4` -> `logs/build-2-green.log`, EXIT=0
- `cd build/tests && ctest -R "^SessionPerformTest$" --output-on-failure` -> `logs/test-2-green.log`, EXIT=0

4b - prove the test catches the bug by reversing only the product one-liner:

- `git diff -- src/core/ControlCommandsSessionPerform.cpp > logs/fix.patch` -> EXIT=0 (the patch is one added line)
- `git apply -R logs/fix.patch` -> EXIT=0
- `cmake --build build --target SessionPerformTest -j4` -> `logs/build-3-reversed.log`, EXIT=0
- `cd build/tests && ctest -R "^SessionPerformTest$" --output-on-failure` -> `logs/test-3-reversed.log`, EXIT=8
  (same slot, same line 379, FAIL)
- `git apply logs/fix.patch` -> EXIT=0
- `cmake --build build --target SessionPerformTest zene -j4` -> `logs/build-4-restored.log` and `logs/build-6-final.log`, EXIT=0
- `cd build/tests && ctest -R "^SessionPerformTest$" -V` -> `logs/test-4-green-final.log` and `logs/test-8-final.log`, EXIT=0,
  `PASS : SessionPerformTest::theSetlistReachesTheConfigFile()`, `Totals: 14 passed, 0 failed`

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` ->
  `logs/gates-1.log`, EXIT=0, every gate PASS, `RESULT: PASS`.

Commits: `4c090c1036` (fix and test), the report commit follows it.

## Self-check

The submit check's five ASK items, answered directly:

1. **The test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuild): `logs/build-3-reversed.log` EXIT=0 and
   `logs/test-3-reversed.log` EXIT=8. With it (`git apply logs/fix.patch`, rebuild):
   `logs/build-6-final.log` EXIT=0 and `logs/test-8-final.log` EXIT=0
   (`PASS : SessionPerformTest::theSetlistReachesTheConfigFile()`).
2. **Deterministic, with a named seam.** The seam is `ConfigManager::loadConfigFile(path)`,
   the product's own `--config` override: `initTestCase`
   (`tests/src/core/SessionPerformTest.cpp:136`) points the manager at a
   `QTemporaryDir` file, so the test reads exactly the file the product wrote, in the same
   thread. The injected values are the deterministic paths the test passes as `items`
   (`/tmp/setlist-first.mmpz`, `/tmp/setlist-second.mmpz`) and the project it saves into
   its own `QTemporaryDir`. No sleeps, timers, threads or wall-clock reads in the new slot.
3. **At the cause and complete.** One writer (`storeSetlist`,
   `src/core/ControlCommandsSessionPerform.cpp:223-228`) with three call sites, all
   covered (`:248` the command, `:249` undo and redo, `:271` `setlist_go`). The siblings
   were checked: the three preference writers that already save are followed
   (`ControlCommandsSettings.cpp:101-107`, `ControlCommandsBrowserNavigation.cpp:146-153`,
   `ControlCommandsSettingsPresets.cpp:143-150`); one sibling still missing its save
   (`PluginOrganiser.cpp:125`) is listed under Other findings, not changed here.
4. **No collateral damage.** No limit or check was added (the diff is one call, and no
   early return); `ConfigManager` is unchanged, so an unreadable config file is still left
   alone and every other writer behaves as before; the setlist is a preference and no
   project file or `<zene>` attribute changed shape, so old projects and saved data load
   as before (`theSetlistOpensItsProjects`' save -> open round trip still passes).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and
   the evidence for the defect is `src/core/ControlCommandsSessionPerform.cpp:223-228`
   before the fix (no `saveConfigFile`) against
   `src/core/ControlReversibilityTableDevices.cpp:251-252` and the sibling writers above.

Details:

- **Red/green revert.** Done above: `git diff` -> `fix.patch` (only the product file),
  `git apply -R` EXIT=0, rebuild EXIT=0, test EXIT=8; `git apply` back EXIT=0, rebuild
  EXIT=0, test EXIT=0. The red run and the green run are the same ctest command.
- **The criterion, by test.** `theSetlistReachesTheConfigFile` fails without the fix
  (`logs/test-1-red.log`, `logs/test-3-reversed.log`, exit 8) and passes with it
  (`logs/test-8-final.log`, exit 0). The other 13 slots of the file pass in both states.
- **One honest undo step; reversibility class unchanged.** `session.setlist` records one
  step (`src/core/ControlCommandsSessionPerform.cpp:249`) and the file save is not a step:
  after one `control.undo` the file holds the first setlist, after one `control.redo` the
  second, asserted from the file. The class stays `RC::TrueInverse`
  (`src/core/ControlReversibilityTableDevices.cpp:251`); no table row was edited.
- **Audio thread.** `storeSetlist` runs only in the control handlers (`:248`, `:271`) and
  the undo/redo lambdas (`:249`); no render, process or play-handle code is touched, and
  the diff adds no allocation, lock, wait or log on the audio thread. Local TSan does not
  run on this box; the reasoning is structural (the file write is in the command layer,
  on the control thread).
- **Old projects and saved data.** The setlist is a preference, not project state
  (`ControlReversibilityTableDevices.cpp:251-252`), so no project file or `<zene>`
  element changed shape. `theSetlistOpensItsProjects` (save -> open round trip) and
  `aGroupLaunchesTogether` still pass in the same run.
- **Cause and every caller.** `storeSetlist` has exactly three call sites (`:248`, `:249`,
  `:271`) and every one goes through it, so the command, its undo, its redo and
  `setlist_go`'s index are all saved by the one line. The command descriptions and
  schemas are untouched.
- **No collateral damage.** `ConfigManager` is unchanged, including its guard for a
  malformed config file (`m_configUnreadable` returns before writing,
  `src/core/ConfigManager.cpp:646-...`), so an unreadable file is still left alone and
  the setlist then stays in memory as before. The test's redirect is test-local.
- **Same family, no canary.** The `session.*` commands in the changed file
  (`release_slot`, `jump_slot`, `capture_scene`, `set_playlist`, `launch_group`,
  `setlist`, `setlist_go`) keep their ids, descriptions and schemas, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- **Determinism.** No sleeps, timers or threads in the new slot: it reads the file the
  product wrote, in the same thread. (The pre-existing `aMarkerCrossedImmediately...`
  slot still uses `qWait`; it was not touched.)
- **Portability.** The product line uses `ConfigManager::setValue`/`saveConfigFile`
  (unchanged API); the test uses `QFile`, `QJsonDocument`, `QXmlStreamReader` and
  `QTemporaryDir`, all QtCore and all present in Qt 5.15 and Qt 6, and
  `xml.name().toString()` / `attributes().value(...).toString()`, which compile on both
  `QStringRef` (Qt 5) and `QStringView` (Qt 6). No Qt-6-only API.
- **GUI.** No `src/gui` file changed, so no GUI test or screenshot applies.
- **"?" on the regression-test kind.** This is a bug fix: the artifact is a
  `regression-test` (`tests/src/core/SessionPerformTest.cpp`), red exit 8, green exit 0,
  both recorded above.

## Other findings (not fixed here)

- `src/core/PluginOrganiser.cpp:125` sets `plugins`/`preferredformat` without
  `saveConfigFile()` - the same class of defect as this one, in another preference
  writer. Out of scope for 1247.
- `ControlSessionTransitions` fails on this worktree, but not because of this change:
  with the product one-liner reversed and `zene` rebuilt, the same two checks fail
  (`logs/test-7-transitions-baseline.log`, EXIT=8: "the launched MIDI cell sounds" and
  "the landed clip sounds in the arrangement" render silence). Pre-existing here.
- In `ctest -R "Session|Setlist|Config"` (`logs/test-5-family.log`, EXIT=8), 33 of the 41
  tests are "Not Run" because their binaries are not built in this tree (e.g.
  `build/tests/SessionModelTest` does not exist); only `ControlSessionTransitions` ran
  and failed, as above.

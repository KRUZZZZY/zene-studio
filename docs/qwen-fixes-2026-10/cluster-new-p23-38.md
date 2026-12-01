FIXED

# cluster new-p23-38: `track.preset_load` does not mark the project modified

Decision: REAL.

`presetLoad` (`src/core/ControlCommandsTrackPresets.cpp:87-127`) validates the preset, pushes the Track
checkpoint at `:98`, loads it at `:100`, puts the track's own name back at `:101`, and returns success - without
ever telling the project it changed. A load replaces the track's device, its effect chain and its settings.

Why no other step already set the flag (the check that rules out a false positive):

- `addUndoStep(QVector<JournallingObject*>)` (`src/core/ControlReversibility.cpp:153-158`) only forwards to
  `ProjectJournal::addJournalCheckPoint` (`src/core/ProjectJournal.cpp:283-310`), which captures each object's
  pre-change state, pushes the step and calls `notifyChange(Change::Step)`. It never calls `Song::setModified()`.
  The three `setModified()` calls in `ProjectJournal.cpp` (`:84`, `:173`, `:225`) are in `restoreState`/`undo`/`redo`,
  not in the checkpoint.
- `Track::setName` (`src/core/Track.cpp:1795-1806`) marks the project only when the name really changes, and
  `presetLoad` writes the preset's name and then the track's own name back. With equal names both calls are no-ops.
- The rest of the load path does not mark either: `Track::loadTrack` (`src/core/Track.cpp:834-899`),
  `Track::loadPreset` (`src/core/Track.cpp:1066-1069`), `Track::setColor` (`src/core/Track.cpp:1734-1738`), and the
  muted/solo models have no `Song::setModified()` (`src/core/AutomatableModel.cpp`, `src/core/Model.cpp`,
  `src/tracks/SampleTrack.cpp`: no occurrence). `ControlRegistry.cpp` has none either, so the registry does not mark
  for its handlers.
- The intended contract is already kept on the sibling paths: `plugin.replace` in the same file marks at
  `src/core/ControlCommandsTrackPresets.cpp:145` (cluster new-p23-37), and `InstrumentTrack::replaceInstrument` -
  the instrument window's own path into `loadPreset` - marks at `src/tracks/InstrumentTrack.cpp:1463`.

Measured without the fix, in `TrackPresetCommandsTest::loadMarksTheProjectModified`: after a successful
`track.preset_load` on an equal-named track, `Engine::getSong()->isModified()` was FALSE
(`test-13-red-proof.log`, `FAIL! ... 'song->isModified()' returned FALSE`, EXIT=1).

## Fix

`src/core/ControlCommandsTrackPresets.cpp:102-106`: `Engine::getSong()->setModified();` right after the load and
the name restore, before the reply is built. Four comment lines state why nothing else marks it. No new command,
no new parameter, no change to the undo step, the transaction payload or the saved document: the load itself is
byte-for-byte the same edit it was, and only the dirty flag it always implied is now set.

Consistency checks of the neighbours:

| Neighbour | Behaviour | Kept consistent |
|---|---|---|
| `track.preset_save` (`:166-169`) | writes a `.xpf`, changes nothing in the session | unchanged; its contract row stays `not_mutating`, so it must not mark |
| `plugin.replace` (`:145`) | already marks after the swap | unchanged |
| `InstrumentTrack::replaceInstrument` (`InstrumentTrack.cpp:1456-1463`) | window's path into `loadPreset`, marks | unchanged; now the command agrees with it |
| callers of `presetLoad` | only the registration at `:170-173` | single caller, no other path to update |

## Test matrix

| Path | Test | Result |
|---|---|---|
| normal: a load dirties the project | `TrackPresetCommandsTest::loadMarksTheProjectModified` (`tests/src/core/TrackPresetCommandsTest.cpp:102-121`) | fails without the fix, passes with it |
| failure: a refused load changes nothing | `refusedLoadLeavesTheProjectClean` (`:125-140`) | passes before and after (guards the early return at `:94-97`) |
| undo: still one honest step | `loadReturnsItsTrackCheckpointTransaction` (`:66-95`, pre-existing) plus the `control.undo` call in the new test | passes |
| exhaustion | not applicable: the path has no pool, capacity or cache, so there is nothing to exhaust | - |
| reconfiguration | not applicable: the handler reads no setting and holds no cached state | - |
| audio thread | the change is in a control-command handler (main/command thread). `Song::setModified()` stores a boolean and emits `modified()` (`src/core/Song.cpp:1029-1036`, `:3173-3176`). No process/render/play code is touched and nothing allocates, locks or waits in an audio path | - |
| platform | no platform API; `Engine::getSong()->setModified()` is used across the tree (`Track.cpp:1131`, `InstrumentTrack.cpp:1463`) and is Qt 5/6 and MSVC neutral | - |

The test is deterministic: no sleeps, no timers, no threads. It reaches the clean baseline through
`Song::noteProjectSaved` (`src/core/Song.cpp:2767-2771`, the public save-state idiom used by
`ControlModulatorCommandsTest.cpp:171` and `ControlNoOpUndoTest.cpp:117-121`) and asserts the flag synchronously.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-38.r1/logs`. Builds ran as
`cmake --build build --target zene TrackPresetCommandsTest -j4` with the output redirected to the named log.

| Step | Command | Log | Exit |
|---|---|---|---:|
| first compile of the new test | `cmake --build build --target zene TrackPresetCommandsTest -j4` | `build-6-red.log` | 2 (`Song::setModified(bool)` is private; the test now uses the public `noteProjectSaved`) |
| RED build | same | `build-7-red.log` | 0 |
| RED | `cd build/tests && ./TrackPresetCommandsTest loadMarksTheProjectModified` | `test-6-red-load-modified.log` | 1 |
| refusal guard | `cd build/tests && ./TrackPresetCommandsTest refusedLoadLeavesTheProjectClean` | `test-7-red-refused-clean.log` | 0 |
| GREEN build | `cmake --build build --target zene TrackPresetCommandsTest -j4` | `build-8-green.log` | 0 |
| GREEN, whole target | `cd build/tests && ./TrackPresetCommandsTest` | `test-8-green-full.log` | 0 (6 passed, 0 failed, 0 skipped) |
| CTest family | `cd build/tests && ctest -R '^TrackPresetCommandsTest$' --output-on-failure` | `test-9-ctest-family.log` | 0 (1/1) |
| neighbours build | `cmake --build build --target PresetBindingsTest LibraryProjectsTest -j4` | `build-9-neighbours.log` | 0 |
| neighbours | `cd build/tests && ctest -R '^(PresetBindingsTest\|LibraryProjectsTest)$' --output-on-failure` | `test-10-ctest-neighbours.log` | 0 (2/2) |
| 4b reverse | `git diff -- src/core/ControlCommandsTrackPresets.cpp > .../logs/fix.patch`; `git apply -R .../logs/fix.patch` | `patch-2.log` | `DIFF_EXIT=0`; `REVERT_EXIT=0` |
| rebuild reverted | `cmake --build build --target zene TrackPresetCommandsTest -j4` | `build-12-reverted.log` | 0 |
| 4b RED proof | `cd build/tests && ./TrackPresetCommandsTest loadMarksTheProjectModified` | `test-13-red-proof.log` | 1 |
| 4b restore | `git apply .../logs/fix.patch` | `patch-2.log` | `APPLY_EXIT=0` |
| rebuild restored | `cmake --build build --target zene TrackPresetCommandsTest -j4` | `build-13-reapplied.log` | 0 |
| 4b GREEN proof | `cd build/tests && ./TrackPresetCommandsTest loadMarksTheProjectModified` | `test-14-green-proof.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 (`RESULT: PASS`, every row PASS) |

An earlier pair of the same 4b cycle is also on record: `build-10-reverted.log` (EXIT=0), `test-11-red-proof.log`
(EXIT=1), `build-11-reapplied.log` (EXIT=0), `test-12-green-proof.log` (EXIT=0).

The gate table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS,
no-tautology PASS, doc-figures PASS, complexity PASS (no new item in your files), file-length PASS (no new item).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted and rebuilt:
  `test-13-red-proof.log` EXIT=1, `FAIL! : TrackPresetCommandsTest::loadMarksTheProjectModified()
  'song->isModified()' returned FALSE`. Restored and rebuilt: `test-14-green-proof.log` EXIT=0, the same slot PASS.
  The product patch is `logs/fix.patch` (16 lines, `src/core/ControlCommandsTrackPresets.cpp` only); the test file is
  untouched by the reversal, so the contrast is the product change and nothing else.
- **Deterministic: no wall-clock timing, sleeps or races.** The test asserts `Song::isModified()` synchronously after
  the command returns; the only setup is a temp file in the fixture's `QTemporaryDir` and the public
  `noteProjectSaved` baseline. No timers, no threads, no injected clock needed.
- **Fix at the cause and complete: every caller and sibling checked.** `presetLoad` has exactly one caller, the
  registry entry at `ControlCommandsTrackPresets.cpp:170-173`. Its only user-facing surface is the track context
  menu's "Track Preset -> Load Preset..." (`src/gui/shell/ShellCommandMenus.cpp:293`), which invokes that same
  command id, so it gets the mark too. (The `plugin.preset_load` rows in `src/gui/CommandLists.cpp:351` and
  `src/gui/PluginNativeEditor.cpp:169` are the device-preset command, a different id.) `track.preset_save` stays
  `not_mutating` (it only writes a file), and `plugin.replace` already marks at `:145`. The instrument window's own
  path into `loadPreset` marks at `InstrumentTrack.cpp:1463`; the command now agrees with it.
- **No collateral damage.** No limit, check or schema was added, so no other caller can be newly rejected. The saved
  preset document, the transaction payload and the undo step are unchanged; only the dirty flag changes. Project
  loading does not go through this command (`Song::loadProject` uses `loadSettings`), so old projects load exactly as
  before, and the flag is what the save prompt reads - a loaded preset is now offered for saving, which is the fix.
- **Verdict evidence for a non-fixed class:** not applicable, the verdict is FIXED.
- **Sibling commands in the changed command file.** `track.preset_load` and `track.preset_save` are the only commands
  registered here besides `plugin.replace`; all three are covered in the table above. The `plugin.*` preset family is a
  different command file and is not touched; see "Other findings" for the same shape I noticed there.

## Other findings

Not fixed here - they are outside this finding's scope and would need their own verdict and test.

- `plugin.preset_load` / `plugin.state_load` on an **instrument** track restore the device through
  `controlRestoreDeviceState` (`src/core/ControlDeviceState.cpp:160-192`), which calls `handle.track->loadPreset()` at
  `:186` and returns without marking the song. Neither handler calls `setModified` (no occurrence in
  `src/core/ControlCommandsPluginPreset.cpp`), and the preset it writes carries the track's own name, so the
  `Track::setName` round trip cannot mark it. Same shape as this bug, different command family; not verified by a test
  here.
- `src/gui/editors/TrackContainerView.cpp:601-603` imports an `.xpf` onto a freshly created track. Track creation is a
  separate mutation and this path is out of this command's scope; not investigated further.

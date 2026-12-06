FIXED

Cluster 2940: settings imports and presets changed the config with no undo step before an engine
journal existed.

## Verdict and evidence

REAL. The four mutators in `src/core/ControlCommandsSettingsPresets.cpp` are registered with
`requiresEngine: false` (`add()` at :328-329, used at :343-351), and every description promises
"One undo step." Their contract rows agree: `settings.import`, `settings.preset_apply`,
`settings.preset_save` and `settings.preset_remove` are `TrueInverse`, reversible=true
(`src/core/ControlReversibilityTableW3Custom.cpp:112-120`). The two write helpers behind them were
`applyValues` (used by `settings.import` and `settings.preset_apply`) and `storePresets` (used by
`settings.preset_save` and `settings.preset_remove`): both called `restore(...)` first and then
`addUndoStep(...)`. But `control::addUndoStep` returns silently when there is no journal
(`src/core/ControlReversibility.cpp:147-152`), and `ProjectJournal::addJournalAction` also returns
when the journal is not journalling (`src/core/ProjectJournal.cpp:314-318`). So before
`Engine::init()` created the journal - a state the control socket can be driven in, and this test
executable is permanently in - each command wrote the config file and recorded no step: the promised
undo did not exist, and the next `control.undo` after start-up could only take back an older edit.

## Fix

Refuse before writing, in the two helpers every one of the four mutators goes through
(`src/core/ControlCommandsSettingsPresets.cpp`):

- `undoJournalRecording()` (:174-178): `Engine::projectJournal() != nullptr && isJournalling()` -
  exactly the state in which the `addUndoStep` behind these helpers records a step.
- `noUndoJournal()` (:181-186): the typed refusal, `Busy`, naming the undo journal and saying
  nothing was changed and when to retry.
- `applyValues()` (:192-209) now returns whether it wrote: the empty case (nothing known to write)
  keeps its old success answer at :203, and a real write with no recording journal returns false at
  :204 before `restore(after)`. Callers `settings.import` (:259) and `settings.preset_apply` (:300)
  answer `noUndoJournal()`.
- `storePresets()` (:269-277) likewise returns false before `restore({after})` at :273; callers
  `settings.preset_save` (:289) and `settings.preset_remove` (:321) answer `noUndoJournal()`.

Nothing else about a successful call changes: the same `restore()` writes the same config keys, the
same single `addUndoStep` records the inverse, the descriptions and the reversibility rows are
untouched, and no command was added. Validation still precedes the journal question (a preset that
does not exist is still `NotFound`, a missing backup file still `InvalidArgs`), because the check
sits inside the write helpers after those answers. These handlers run on the UI/control thread via
the registry (`ControlRegistry::runOnUiThread`); nothing here is on the audio thread, allocates
there, or touches saved-project loading - the config file format and the with-engine behaviour are
exactly as before.

## Regression test

Extended the existing no-engine executable `tests/src/core/SettingsNoEngineTest.cpp` (it never calls
`Engine::init()`, and asserts that premise again at :292 via `Engine::projectJournal() == nullptr`).
No clock, sleep or thread: state is seeded through `ConfigManager` on the test's own temp config
file and read back through the commands. New slots:

- `presetSaveWithoutAJournalChangesNothing` (:290): preset_save is `Busy`, no preset is stored.
- `presetApplyAndRemoveWithoutAJournalChangeNothing` (:308): a seeded preset applies nothing and
  is not removed; an unknown preset is still `NotFound`.
- `settingsImportWithoutAJournalChangesNothing` (:326): a backup that would change a setting is
  refused whole; a missing file is still `InvalidArgs`.
- `settingsImportOfNothingKnownSucceedsWithoutAJournal` (:341): the no-op path owes no step and
  keeps its old success answer (`applied: 0`, the unknown key listed as ignored).

With an engine, the old path is covered by `CustomAccessTest::theSettingsAreFoundBackedUpAndKept`
(`tests/src/core/CustomAccessTestParts1.h:298-330`), which still passes: import and preset_apply
each undo in one `control.undo`.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/2940.r1/logs)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target SettingsNoEngineTest -j4` (RED build, test only) | 0 | build-1.log |
| 2 | `ctest -R SettingsNoEngineTest --output-on-failure` (from build/tests, RED) | 8 | test-1.log - 3 new slots fail at their assertions: preset_save stored a preset, preset_apply changed `ui/printnotelabels` 1->0, settings.import changed it too |
| 3 | `cmake --build build --target SettingsNoEngineTest -j4` (fix) | 0 | build-2.log |
| 4 | `ctest -R SettingsNoEngineTest --output-on-failure` | 0 | test-2.log |
| 5 | `cmake --build build --target CustomAccessTest zene -j4` | 0 | build-3.log |
| 6 | `ctest -R "CustomAccessTest\|SettingsNoEngineTest" --output-on-failure` | 0 | test-3.log (both pass) |
| 7 | `git diff -- src/core/ControlCommandsSettingsPresets.cpp > .../logs/fix.patch` | 0 | fix.patch |
| 8 | `git apply -R .../logs/fix.patch` | 0 | |
| 9 | `cmake --build build --target SettingsNoEngineTest -j4` (fix reversed) | 0 | build-4.log |
| 10 | `ctest -R SettingsNoEngineTest --output-on-failure` (fix reversed) | 8 | test-4.log - same assertion failures, not a build failure |
| 11 | `git apply .../logs/fix.patch` | 0 | |
| 12 | `cmake --build build --target SettingsNoEngineTest CustomAccessTest -j4` (fix restored) | 0 | build-5.log |
| 13 | `ctest -R "SettingsNoEngineTest\|CustomAccessTest" --output-on-failure` (fix restored) | 0 | test-5.log |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log - RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Test-1/test-4 detail (seen in the logs): `presetSaveWithoutAJournalChangesNothing` failed with
"settings.preset_save wrote config with no undo journal to record it" and `presetCount()` actual 1;
`presetApplyAndRemoveWithoutAJournalChangeNothing` failed with the applied value actually "0";
`settingsImportWithoutAJournalChangesNothing` failed the same way. The no-op import slot passed
both before and after, as intended.

## Self-check

- Determinism: the new slots use no wall clock, sleeps or threads; the no-journal premise is
  asserted (`Engine::projectJournal() == nullptr`, test :292) in an executable that never inits the
  engine, and all state goes through the test's own temp config file.
- Red/green: rows 2/10 above - the test reaches assertions about the reported behaviour with the
  fix reversed (EXIT 8) and passes with it restored (EXIT 0, rows 4/6/13).
- Cause and siblings: the check sits in the two helpers (`applyValues`, `storePresets`) so all
  four mutators - import, preset_apply, preset_save, preset_remove - refuse consistently, and no
  other caller of either helper exists (both are file-local; the call sites are :259, :289, :300,
  :321).
- No collateral: successful calls write and undo exactly as before (`CustomAccessTest` passes,
  including its one-step undo of import and preset_apply); validation answers
  (`NotFound`/`InvalidArgs`) and the write-nothing import keep their old answers; no file format,
  description or reversibility row changed, so saved data and old projects are unaffected.
- Realtime/undo: no audio-thread code is touched and nothing new there allocates, locks, waits or
  logs; a successful call still records exactly one `addUndoStep`, and a refused call records none
  and writes nothing.
- Registration/gates: no new product or test file (both files were already registered); no header
  changed; `feature_check.py` RESULT: PASS (row 14). No skip was added to any test.
- Verdict evidence item: not applicable - this verdict is FIXED, not ALREADY-FIXED or
  FALSE-POSITIVE. The REAL evidence is the dropped-step mechanism above
  (`ControlReversibility.cpp:147-152`, `ProjectJournal.cpp:314-318`) against the unconditional
  "One undo step." descriptions (`ControlCommandsSettingsPresets.cpp:343-351`).
- Exit codes for the red/green item: without the product change the test exited 8 (rows 2 and 10:
  build EXIT 0, then `ctest` EXIT 8 with assertion failures in the three new slots); with it the
  same ctest exited 0 (rows 4, 13, and row 6 together with `CustomAccessTest`).
- Sibling commands, one by one:
  - `settings.import` and `settings.preset_apply`: fixed, both go through `applyValues`
    (:192-209; callers :259, :300) - refused Busy before any write when no journal records.
  - `settings.preset_save` and `settings.preset_remove`: fixed, both go through `storePresets`
    (:269-277; callers :289, :321) - same refusal.
  - `settings.export`, `settings.search`, `settings.preset_list`: read-only / file-only commands
    that write no config and promise no undo step - unaffected, and `preset_list` is what the new
    slots read back to prove nothing was stored or removed.
  - `settings.get`: read-only config read in `ControlCommandsSettings.cpp` - unaffected.
  - `settings.set`: the one same-pattern sibling that is not changed by this fix. It is a
    different command in a different file (`ControlCommandsSettings.cpp:164-248`) whose
    registration comment (:170-176) declares pre-engine writability the point of the command, and
    this finding names only the presets file. It is recorded under Other findings above for an
    owner decision rather than silently changed here.

## Other findings

Not fixed here (outside this finding's file, same underlying pattern): `settings.set` and
`audio.device_set` in `src/core/ControlCommandsSettings.cpp` (:209-216 and :360-369) also call
`control::addUndoStep` and write pre-engine, but their registration comments (:170-176, :323-326)
declare pre-engine writability as the point of those two commands, so refusing there is an owner
decision, not this cluster. Other `requiresEngine: false` mutators that rely on the same silently
dropped step include the appearance command (`src/gui/ControlCommandsHelp.cpp:123`), the
UiConfigStore writes (`src/gui/UiConfigStore.cpp:56-61`) and view-memory saves
(`src/gui/ControlCommandsViewMemory.cpp:175`); each would need the same refuse-or-report decision
on its own contract.

FIXED

# Cluster new-p10-51: a project seed above `INT_MAX` could not be reissued as the returned inverse

## Verdict: REAL, and fixed at the cause

The finding is real on this branch (base `8e48d6bd35`).

- The project seed is an engine `uint32_t`: `include/Song.h:469-481` (`midiSeed()` / `setMidiSeed(uint32_t)`, field `include/Song.h:893`), and a saved project carries the whole range because `NoteRandom::readProjectSeed` reads the header with `toUInt()` (`src/core/NoteRandom.cpp:96-100`: `head.attribute("midiseed", "0").toUInt()`). A project file with `midiseed="3000000000"` therefore loads as `3000000000`.
- (base line numbers) `note.random_seed_get` reports it exactly: its result schema declares `seed` as `numberProperty()` and the handler inserts `static_cast<double>(song->midiSeed())` (`src/core/ControlCommandsNoteRandom.cpp:245-260` at base; the file's own comment says "A number, not an integer ... so a project carrying a seed above INT_MAX is reported exactly rather than wrapped").
- (base line numbers) The setter could not take it back: `readSeed` refused anything above `kMaxSchemaInteger` (`src/core/ControlCommandsNoteRandom.cpp:181`, `:185` at base) **and** the args schema declared `integerProperty(0, kMaxSchemaInteger)` (`:452` at base), which the registry checks before the handler runs (`src/core/ControlRegistry.cpp:255` → `src/core/ControlSchema.cpp:178`).
- The handler advertised `note.random_seed_set {seed: previous}` as its inverse (`src/core/ControlCommandsNoteRandom.cpp:315-321` at base, `transactionPayload(before, "note.random_seed_set", inverseArgs, ...)`). For a project seed above `INT_MAX` that inverse is refused by the setter's own schema, so the returned inverse cannot be reissued. Measured, not inferred: `test-1.log` and `test-4.log` below show `the advertised inverse 'note.random_seed_set' refused the seed the project held: seed: 3e+09 is above the maximum 2.14748e+09`.

The cause is the seed's declared domain, not the payload: the schema subset's `integerProperty(minimum, maximum)` takes two `int`s, so a schema bound cannot reach above `INT_MAX`. The tree already ships a `uint32_t` seed over the wire with an unbounded integer schema plus a handler check (`plugin.randomise`: `src/core/ControlCommandsDeviceParams.cpp:433` and `:322-331`), and that is the shape used here.

## The fix (`src/core/ControlCommandsNoteRandom.cpp`)

- `:100-110` — new `constexpr uint32_t kMaxSeed = std::numeric_limits<uint32_t>::max();` beside `kTimingSalt`, with the reason the bound lives in the handler: the schema subset's integer bounds are `int`s, so a schema that capped the argument would refuse the seed the setter's own inverse has to carry back. `<limits>` added (`:71`).
- `:179-206` — `readSeed` accepts the whole engine range and refuses outside `0..UINT32_MAX` with `InvalidArgs` (the double comparison happens before the cast, so a huge value never reaches an out-of-range conversion). Its comment and message now say 0..UINT32_MAX instead of 0..INT_MAX.
- `:469` (`note.random_seed_set`) and `:503` (`note.randomize`) — the `seed` argument is `integerProperty()` (a whole number, unbounded), the same declaration `plugin.randomise` uses for its `uint32_t` seed. The handler bound above is what enforces the type's range.
- `:461-465` — `note.random_seed_set`'s description states the range it now accepts (0..4294967295) instead of the old, now-false "cannot be spelled in this schema subset".

No control command was added, and the undo path is untouched: `randomSeedSet` still records exactly one `control::addUndoStep` action step (`src/core/ControlCommandsNoteRandom.cpp:309-322`), so undo stays one honest step.

## Regression test

`tests/src/core/ControlNoteScaleVerbsTest.cpp:313-370`, slot `aSeedAboveIntMaxComesBackThroughTheReturnedInverse` (existing test file, existing `ctest -R ControlNoteScaleVerbsTest` family):

1. `Song::setMidiSeed(3000000000u)` — the state a project file's `midiseed` loads as; `note.random_seed_get` reports it exactly (the premise).
2. `note.random_seed_set {seed: 424242}` succeeds and reports `previous: 3000000000`.
3. The transaction `stateOf("note.random_seed_set")` advertises `{op: note.random_seed_set, args: {seed: 3000000000}}`; reissuing it through the registry must succeed and the getter must report `3000000000` again. **This is the assertion that fails without the fix.**
4. `4294967295` is accepted (the whole engine range); `4294967296` is refused with `InvalidArgs` and the project's seed is left where it was (no truncation).
5. The sibling path into the same reader: `note.randomize {seed: 3000000000}` runs and reports that seed, so a take rolled from a large project seed can be named and reproduced.
6. The project's seed is put back, so the slot leaves the engine as it found it.

## Evidence — commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-51.r1/logs`. Builds/tests were run from the worktree root or `build/tests`; every command's exit code was appended to its log by `echo EXIT=$?`.

| # | Step | Command | EXIT |
|---|---|---|---|
| 1 | RED build (test only, product code still buggy) | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$? >> .../logs/build-1.log` (worktree) | 0 |
| 2 | **RED run** | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$? >> .../logs/test-1.log` (`build/tests`) | **8** — `FAIL! : ControlNoteScaleVerbsTest::aSeedAboveIntMaxComesBackThroughTheReturnedInverse() 'replayed.ok' returned FALSE. (the advertised inverse 'note.random_seed_set' refused the seed the project held: seed: 3e+09 is above the maximum 2.14748e+09)`, `Totals: 29 passed, 1 failed, 0 skipped` |
| 3 | GREEN build | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$? >> .../logs/build-2.log` (worktree) | 0 |
| 4 | GREEN run | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$? >> .../logs/test-2.log` (`build/tests`) | 0 — `100% tests passed out of 1` |
| 5 | GREEN run with per-slot names | `ctest -R ControlNoteScaleVerbsTest -V > .../logs/test-3.log 2>&1; echo EXIT=$? >> .../logs/test-3.log` (`build/tests`) | 0 — `PASS : ControlNoteScaleVerbsTest::aSeedAboveIntMaxComesBackThroughTheReturnedInverse()`, `Totals: 30 passed, 0 failed, 0 skipped` |
| 6 | Write the product patch | `git diff -- src/core/ControlCommandsNoteRandom.cpp > .../logs/fix.patch` (worktree) | 0 (89 lines) |
| 7 | **4b: revert the product change** | `git apply -R .../logs/fix.patch` (worktree) | 0 |
| 8 | Rebuild without the fix | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$? >> .../logs/build-3.log` | 0 |
| 9 | **4b: test must FAIL** | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$? >> .../logs/test-4.log` (`build/tests`) | **8** — the same `replayed.ok` failure at `tests/src/core/ControlNoteScaleVerbsTest.cpp(341)`, `29 passed, 1 failed` |
| 10 | Restore the fix | `git apply .../logs/fix.patch` (worktree) | 0 |
| 11 | Rebuild with the fix | `cmake --build build --target zene ControlNoteScaleVerbsTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$? >> .../logs/build-4.log` | 0 |
| 12 | **4b: test must PASS** | `ctest -R ControlNoteScaleVerbsTest -V > .../logs/test-5.log 2>&1; echo EXIT=$? >> .../logs/test-5.log` (`build/tests`) | 0 — new slot PASS, `30 passed, 0 failed, 0 skipped` |
| 13 | Family + seed-engine neighbours, with the fix | `cmake --build build --target NoteRandomTest NoteMelodyTest ControlNoteNoOpUndoTest ReversibilityContractTest ControlResultSchemaTest ControlSuccessPathsTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$? >> .../logs/build-5.log` | 0 |
| 14 | Those neighbours, run | `ctest -R 'NoteRandomTest\|NoteMelodyTest\|ControlNoteNoOpUndoTest\|ReversibilityContractTest\|ControlResultSchemaTest\|ControlSuccessPathsTest' --output-on-failure > .../logs/test-7.log 2>&1; echo EXIT=$? >> .../logs/test-7.log` (`build/tests`) | 8 — 5/6 pass; `ControlSuccessPathsTest` fails writing `presets/controller-templates` (see the baseline below) |
| 15 | Baseline: revert the product change, rebuild, run the four unrelated red tests | `git apply -R .../logs/fix.patch`; `cmake --build build --target zene ControlSuccessPathsTest -j4 > .../logs/build-6.log 2>&1`; `ctest -R 'ControlNoteEditor\|ControlSuccessPaths$\|ControlSuccessPathsTest\|ControlReversibilityTranscript' --output-on-failure > .../logs/test-8.log 2>&1; echo EXIT=$? >> .../logs/test-8.log` | revert 0, build 0, test **8** — the same four failures with the same reasons (below) |
| 16 | Reapply the fix and rebuild | `git apply .../logs/fix.patch`; `cmake --build build --target zene ControlNoteScaleVerbsTest NoteRandomTest NoteMelodyTest ControlNoteNoOpUndoTest -j4 > .../logs/build-7.log 2>&1; echo EXIT=$? >> .../logs/build-7.log` | 0, 0 |
| 17 | Final family run | `ctest -R 'ControlNoteScaleVerbsTest\|NoteRandomTest\|NoteMelodyTest\|ControlNoteNoOpUndoTest' -V > .../logs/test-9.log 2>&1; echo EXIT=$? >> .../logs/test-9.log` (`build/tests`) | **0** — `100% tests passed out of 4`; slots `30/10/8/21 passed, 0 failed, 0 skipped` |
| 18 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$? >> .../logs/gates-1.log` | **0** — every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") |
| 19 | Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-51 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | 1 before the commit (report/commit/clean-tree rows); the post-commit run is in `submit-2.log` |

**Gates and completion check, after the product commit `8f3a107fae`** and re-run after each report-only commit: `feature_check.py` printed every row PASS on the three changed files (`gates-2.log`, EXIT 0), and `submit_check.py <worktree> new-p10-51` printed `RESULT: PASS - submit` with no FAIL row (`submit-2.log` and `submit-3.log`, both EXIT 0). `ControlCommandsSnapshot` (test #1060) passed with the fix in place (`test-6.log:1222`).

The four failures in steps 15/17's wider sweep are environmental and identical with and without the product change (`test-6.log` with the fix, `test-8.log` without it): `ControlSuccessPathsTest` cannot create `presets/controller-templates` under the home directory, `ControlNoteEditor` reports "a real instrument is available for the conversion FAILED", `ControlSuccessPaths` fails `project.import` / `project.export_midi`, and `ControlReversibilityTranscript` fails because "the LADSPA host plugin 'ladspaeffect' is not in this build". The other "Not Run" entries in `test-6.log` are test binaries this build tree has not built.

## Test matrix (what each path was checked against)

- **Normal path**: a supported seed sets, reports `previous`, and the getter reads it back (existing `theSeedIsPersistedAndItsUndoRestoresIt`, still green).
- **Failure path**: `seed` absent is refused (existing test); `4294967296` is refused typed with the project's seed unchanged; a non-finite seed is refused by the handler (existing `nonfiniteSeedIsRefusedByRandomizeHandler` / `...BySeedSetHandler`, still green).
- **Exhaustion / reissue path**: the advertised inverse carries the previous seed and reissues; the top of the range (`UINT32_MAX`) is settable and readable; undo restores the previous seed as one step (existing slot).
- **Reconfiguration path**: a project seed above `INT_MAX` set directly on the Song (the state a loaded header produces) is handled end to end.
- **Audio thread**: no process/render/play-handle code is touched; the changed code is a control-command reader and two schemas that run in the handler on the UI thread (`ControlRegistry::runOnUiThread`). Nothing added allocates, frees, locks, waits or logs.
- **Platforms**: only `<limits>`, `uint32_t` and a `double` comparison are used; the conversion is exact for every `uint32_t` and the comparison happens in `double` before any cast, so no platform-specific or Qt-6-only API is involved.

## Self-check

Answers to every ASK item of `submit_check.py` (log: `submit-2.log`), with the evidence.

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`git apply -R .../logs/fix.patch` (EXIT 0) → rebuild (EXIT 0, `build-3.log`) → `ctest -R ControlNoteScaleVerbsTest --output-on-failure` → **EXIT 8**, `29 passed, 1 failed`, failing at `tests/src/core/ControlNoteScaleVerbsTest.cpp(341)` on `'replayed.ok' returned FALSE` (`test-4.log`). `git apply .../logs/fix.patch` (EXIT 0) → rebuild (EXIT 0, `build-4.log`) → `ctest -R ControlNoteScaleVerbsTest -V` → **EXIT 0**, `30 passed, 0 failed, 0 skipped`, with `PASS : ControlNoteScaleVerbsTest::aSeedAboveIntMaxComesBackThroughTheReturnedInverse()` (`test-5.log`). The same pair is also visible as `test-1.log` (EXIT 8, before the fix existed) and `test-2.log`/`test-3.log` (EXIT 0, after it).

**ASK: the test is deterministic (no wall-clock timing, sleeps or races).**
It injects every value it depends on: the project seed is placed with `Song::setMidiSeed(3000000000u)` (the state a loaded `midiseed` produces), the edits use the literals `424242`, `4294967295` and `4294967296`, and the inverse is read from the registry's own recorded transaction (`stateOf("note.random_seed_set")`, i.e. `control.transactions`) rather than from a clock or a race. There is no `QTest::qWait`, no sleep, no timer and no thread in the slot; the engine fixture is the shared one `initTestCase` builds, as the rest of the file uses (`tests/src/core/ControlNoteScaleVerbsTest.cpp:185-192`). Every run above reported `0 skipped`.

**ASK: the fix is at the cause and complete — every caller and sibling checked.**
- Callers of `readSeed` (`src/core/ControlCommandsNoteRandom.cpp:179`): `randomSeedSet` (`:286`, the setter) and `randomize` (`:346`). Both are declared with the same unbounded-and-handler-bounded seed now (`:469`, `:503`) and the test exercises both (`tests/src/core/ControlNoteScaleVerbsTest.cpp:313-370`).
- The getter `randomSeedGet` (`:260-273`) already reported the full range through `numberProperty()`; the setter is now symmetric with it, which is what the finding says was broken.
- The value's type: `Song::midiSeed()`/`setMidiSeed(uint32_t)` (`include/Song.h:469-481`), the header attribute read with `toUInt()` (`src/core/NoteRandom.cpp:96-100`), and the roll functions take `uint32_t` (`src/core/NoteRandom.cpp:67-93`). The handler refuses above `UINT32_MAX` before the cast, so nothing truncates.
- The undo path is unchanged: one `control::addUndoStep` (`:309-322`), one history step, no command added; `ReversibilityContractTest` passed in `test-7.log`.
- The tree's precedent for a `uint32_t` seed over the wire is `plugin.randomise` (`src/core/ControlCommandsDeviceParams.cpp:433` unbounded integer schema, `:322-331` handler refuses outside `0..UINT32_MAX`). This fix follows it instead of inventing a new bound form.

**ASK: no collateral damage — old projects and saved data load as before; no new check rejects a legitimate caller.**
- The save/load code is untouched: `NoteRandom::readProjectSeed` (`src/core/NoteRandom.cpp:96-100`) and `writeProjectSeed` (`:103-108`), `Song::loadProject`/`saveProject` (`src/core/Song.cpp:3249`, `:3646`). The project format is byte-identical; the list of changed files is two files, neither in the save path (`git diff --stat` in the evidence above).
- The new check is WIDER than the old one (`UINT32_MAX` instead of `INT_MAX`), so no caller that was accepted before is refused now. The seed-engine neighbours re-run green with the fix: `NoteRandomTest` (10 slots), `NoteMelodyTest` (8), `ControlNoteNoOpUndoTest` (21), `ControlNoteScaleVerbsTest` (30) — `test-9.log`, EXIT 0, `0 skipped`.
- The four unrelated red tests in the wider sweep (`ControlNoteEditor`, `ControlSuccessPaths`, `ControlSuccessPathsTest`, `ControlReversibilityTranscript`) fail identically with the product change reverted (`test-8.log`, EXIT 8) for environment reasons: no writable `presets/controller-templates`, no real instrument, no MIDI import/export, and no `ladspaeffect` LADSPA host in this build.

**ASK: if the verdict were ALREADY-FIXED or FALSE-POSITIVE, the code or contract that shows it.**
Not applicable: the verdict is FIXED. The base tree shows the defect (`src/core/ControlCommandsNoteRandom.cpp:181` and `:452` at base `8e48d6bd35`) and the unchanged getter (`:245-260` at base) is the contract it violated.

## Other findings

- The same shape of cap exists in three other commands, which this finding does not name and this fix does not touch: `note.step_fill` (`src/core/ControlCommandsNoteStepFill.cpp:129`), `note.melody` (`src/core/ControlCommandsNoteMelody.cpp:120`) and `groove.humanise` (`src/core/ControlCommandsGrooveEdit.cpp:151`, `:199`) still refuse a seed above `INT_MAX`, while `note.step_fill`/`note.melody` report the seed they used in their results. Listed for the queue; changing them here would be behaviour outside this finding.
- The offline command capture still carries the pre-fix wording of `note.random_seed_set`: `tools/mcp-zene-control/zene_control/commands_snapshot.json:18322` and `docs/CAPABILITIES-0.3.0.md:1026`. Both are timestamped captures, and `ControlCommandsSnapshot` compares the command ID SETS only (`tests/control-commands-snapshot.py:365-387`), so it passed unchanged; regenerate with `tools/mcp-zene-control/snapshot_commands.py --socket <sock>` if the bridge's offline copy should carry the new range.
- `ControlSuccessPathsTest` cannot create its preset directories under this box's home directory (`QDir::mkpath` returns false), and three script tests need build components this tree does not have (`ladspaeffect`, a real instrument, MIDI import/export). Unrelated to this finding.

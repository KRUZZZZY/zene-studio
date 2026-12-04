FIXED

Cluster `new-p15-29`: "Invalid recorded MIDI pattern ids land as empty clips"
(`src/core/ControlCommandsSessionRecordLand.cpp`, finding line 126, historical).

## Verdict: REAL

The finding's mechanism is in the code, on this branch, unchanged:

| Where | What it shows |
|---|---|
| `src/core/ControlCommandsSessionRecordLand.cpp:282-284` | `copyPatternNotes()` returns `0` when `Engine::patternStore()` is null or `pattern` is outside `[0, numOfPatterns())` — no notes are copied, and nothing tells the caller. |
| `src/core/ControlCommandsSessionRecordLand.cpp:311` | the caller, `copySlotContent()`, returns `midi_pattern_copied` anyway, so the landed entry claims the notes were copied. |
| `src/core/ControlCommandsSessionRecordLand.cpp:153` (before the fix) | `validateMidiDestination()` checked only the DESTINATION track (`canLandMidiOn`), never that the pattern id exists in the store. |
| `src/core/ControlCommandsSessionRecordLand.cpp:459` vs `:464` | the pass consumes the recorder ring at `:464` only after `validateLandRequest()` at `:459` — so the missing check let an unlandable pair through and the ring was consumed, losing the performance. |

Two reachable paths feed the same function, and both were unguarded:

- a recorded pair (`pair.contentKind == ContentKind::Midi`, `validateMidiDestination(pair.patternId, …)` at `:224`): the launch is taped with the pattern it played (`SessionArrangementRecorder::recordStart(..., int patternId, ...)`, `include/SessionArrangementRecorder.h:139-146`), and `PatternTrack::~PatternTrack` (`src/tracks/PatternTrack.cpp:94-105`) removes that column and empties the session CELL but cannot rewrite events already in the ring;
- a restored session cell (`validateMidiDestination(slot.patternId(), …)` at `:242`): only `session.set_slot` checks pattern ids (`checkSlotPatternExists`, `src/core/ControlCommandsSession.cpp:168-175`); `SessionModel` is deliberately permissive on load (`SessionTransitions.cpp:160` restores through `ClipSlot::setPatternReference` unchecked).

Observed, not argued: with the product change reverted, both new tests report `'!refused.ok' returned FALSE` — the pass landed a clip and said `ok` (`test-8-red-final.log`, EXIT=8). With the fix, both refuse (`test-9-green-final.log`, EXIT=0).

## The fix (cause, not symptom)

`src/core/ControlCommandsSessionRecordLand.cpp:153-172`: `validateMidiDestination()` now also checks the pattern id against the store, after the destination check, and refuses with an `InvalidArgs` message that names the pattern and the store's count:

```
PatternStore* store = Engine::patternStore();
const int stored = store != nullptr ? store->numOfPatterns() : 0;
if (pattern >= 0 && pattern < stored) { return ControlResult::success(); }
return ControlResult::failure(ControlErrorKind::InvalidArgs,
    QStringLiteral("cannot land MIDI pattern %1 from (track %2, scene %3): it is not in the "
        "PatternStore (which holds %4), so there are no notes to copy; nothing was consumed")
        .arg(pattern).arg(pair.track).arg(pair.scene).arg(stored));
```

Because it is the preflight (`:459`), a refusal returns BEFORE `consumeLandEvents()` (`:464`) and before `checkpointLandTracks()` (`:469`): the ring keeps the whole performance and the journal gets no checkpoint, so undo is untouched. The comment above the function and the file header (`:41-43`) state the check.

`copyPatternNotes()`'s own range guard stays: it is the copy's own defence, and two callers cannot diverge when both ask the same question (`PatternStore::numOfPatterns()` is `Song::countTracks(Track::Type::Pattern)`, `src/core/PatternStore.cpp:106-109`).

## Regression test

New file `tests/src/core/ControlSessionRecordLandPatternTest.cpp` (target `ControlSessionRecordLandPatternTest`, ctest #671), two cases:

- `aRecordedLaunchWhosePatternWasRemovedIsRefusedWithoutConsuming` — the reported case end to end: slot (0,0) names pattern 1, the launch is performed through the real scheduler (`publishSessionSlotContent` / `requestLaunch` / `processAudio` / `requestStop`), then the pattern track is deleted (the "later pattern edit"), so the taped pair names a column the store no longer holds. Asserts the pass is refused with `pattern 1` in the message, the ring still holds both events, no clip appeared, and — after the column is re-created with one note — the SAME performance lands and the landed clip carries that note.
- `aCellNamingAPatternTheStoreLacksIsRefusedWithoutConsuming` — the restored-project half: the cell is written through `ClipSlot::setPatternReference(9)` (the permissive path load uses), two events are taped, and the pass must refuse, keep the ring, create no clip, and leave the cell naming 9.

Determinism: no sleeps, no wall clock, no threads. `Engine::audioEngine()->audioDev()->stopProcessing()` in `initTestCase` makes the test the only producer on the ring; the launch/stop ticks are injected through `SessionClockContext`; ring depth and clip counts are read directly.

It lives in its own binary because the first attempt put both cases in `tests/src/core/ControlSessionRecordLandTest.cpp` and took that file to 526 code lines against the file-length ratchet's 500 (`gate-file-length.log`, EXIT=1, the run that caused the move). `tests/src/core/ControlSessionRecordLandTest.cpp` is back at its committed content (it does not appear in `git status`), and its existing cases — including `everyPairBecomesOneClipAtItsRecordedTicks`, where a STORED pattern with no notes still lands as `midi_pattern_copied` — pass unchanged, which is what keeps this fix from over-refusing.

RED/GREEN, run in this session (logs in `~/.config/kads/zene/state/runs/new-p15-29.r1/logs/`):

| Step | Command | Log | Exit |
|---|---|---|---|
| build (tests, pre-fix) | `cmake --build build --target ControlSessionRecordLandTest -j4` | `build-1.log` | 0 |
| RED (first version of the tests, no fix) | `cd build/tests && ctest -R ControlSessionRecordLandTest --output-on-failure` | `test-1-red.log` | 8 |
| build (fix + tests) | `cmake --build build --target zene ControlSessionRecordLandTest -j4` | `build-2.log` | 0 |
| family ran before the sibling target existed | `ctest -R ControlSessionRecordLand --output-on-failure` | `test-2-green.log` | 8 (UndoTest not built: "Not Run") |
| build sibling | `cmake --build build --target ControlSessionRecordLandUndoTest -j4` | `build-3.log` | 0 |
| GREEN family | `ctest -R ControlSessionRecordLand --output-on-failure` | `test-3-green.log` | 0 (2/2) |
| 4b: cut the patch | `git diff -- src/core/ControlCommandsSessionRecordLand.cpp > …/logs/fix.patch` | — | 0 |
| 4b: revert the product change | `git apply -R …/logs/fix.patch` | — | 0 |
| 4b: rebuild | `cmake --build build --target ControlSessionRecordLandTest -j4` | `build-4-reverted.log` | 0 |
| 4b: RED again | `ctest -R ControlSessionRecordLandTest --output-on-failure` | `test-4-red-after-revert.log` | 8 |
| 4b: restore | `git apply …/logs/fix.patch` | — | 0 |
| 4b: rebuild | `cmake --build build --target zene ControlSessionRecordLandTest -j4` | `build-5-reapplied.log` | 0 |
| 4b: GREEN again | `ctest -R ControlSessionRecordLand --output-on-failure` | `test-5-green-after-reapply.log` | 0 (2/2) |

After the test file was split out (see above), the whole cycle was repeated against the FINAL test file, because that is the file the manifest names:

| Step | Command | Log | Exit |
|---|---|---|---|
| reconfigure (new target) | `cmake --build build --target rebuild_cache` | `build-7-reconfigure.log` | 0 |
| build (fix + three family targets) | `cmake --build build --target ControlSessionRecordLandPatternTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest -j4` | `build-8-tests.log` | 0 |
| GREEN family | `ctest -R ControlSessionRecordLand --output-on-failure` | `test-7-family-green.log` | 0 (3/3, PatternTest #671) |
| 4b: revert the product change | `git diff -- src/core/ControlCommandsSessionRecordLand.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` | — | 0, 0 |
| 4b: rebuild | `cmake --build build --target ControlSessionRecordLandPatternTest -j4` | `build-9-red.log` | 0 |
| 4b: RED — both new tests fail | `ctest -R ControlSessionRecordLandPatternTest --output-on-failure` | `test-8-red-final.log` | 8 |
| 4b: restore | `git apply …/logs/fix.patch` | — | 0 |
| 4b: rebuild | `cmake --build build --target zene ControlSessionRecordLandPatternTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest -j4` | `build-10-green.log` | 0 |
| 4b: GREEN | `ctest -R ControlSessionRecordLand --output-on-failure` | `test-9-green-final.log` | 0 (3/3) |

`test-8-red-final.log:7-10` (reverted):

```
FAIL!  : ControlSessionRecordLandPatternTest::aRecordedLaunchWhosePatternWasRemovedIsRefusedWithoutConsuming() '!refused.ok' returned FALSE. (an empty clip was landed from a pattern the store does not hold)
   Loc: [../../tests/src/core/ControlSessionRecordLandPatternTest.cpp(173)]
FAIL!  : ControlSessionRecordLandPatternTest::aCellNamingAPatternTheStoreLacksIsRefusedWithoutConsuming() '!refused.ok' returned FALSE. (an empty clip was landed from a pattern the store does not hold)
   Loc: [../../tests/src/core/ControlSessionRecordLandPatternTest.cpp(211)]
```

`test-9-green-final.log` (fix applied): `1/3 ControlSessionRecordLandTest Passed`, `2/3 ControlSessionRecordLandUndoTest Passed`, `3/3 ControlSessionRecordLandPatternTest Passed`, `100% tests passed out of 3`.

## Test matrix

| Path | Case | Where | Result |
|---|---|---|---|
| normal | a recorded MIDI launch whose pattern EXISTS copies every note | `ControlSessionRecordLandTest::aLandedMidiClipCarriesTheSlotPatternsNotes`, `::aLandedMidiClipUsesThePatternThatWasLaunched` | pass (`test-9-green-final.log`, EXIT=0) |
| normal | a STORED pattern that merely has no notes still lands as `midi_pattern_copied` (not over-refused) | `ControlSessionRecordLandTest::everyPairBecomesOneClipAtItsRecordedTicks` | pass |
| normal | the same performance lands once the column is back | `ControlSessionRecordLandPatternTest::aRecordedLaunchWhosePatternWasRemovedIsRefusedWithoutConsuming` (tail) | pass with the fix, fails without it |
| failure | recorded pair names a column the store no longer holds | `ControlSessionRecordLandPatternTest::aRecordedLaunchWhosePatternWasRemovedIsRefusedWithoutConsuming` | refused, `InvalidArgs`, message names `pattern 1` |
| failure | restored cell names a column the store never held | `ControlSessionRecordLandPatternTest::aCellNamingAPatternTheStoreLacksIsRefusedWithoutConsuming` | refused, `InvalidArgs`, message names `pattern 9`; the cell is left as it was |
| exhaustion | a refusal consumes nothing: `pending()` unchanged, no clip, no journal checkpoint | both new tests (`QCOMPARE(pending(), before)`, `QCOMPARE(m_first->getClips().size(), size_t{0})`) | pass with the fix |
| reconfiguration | pattern track deleted after the tap (`numOfPatterns()` 2 -> 1), then a new pattern track restores the column | first new test | pass with the fix |
| reconfiguration | a full ring still lands wholly (64 pairs) | `ControlSessionRecordLandTest::aWorstCasePerformanceLandsWholly` | pass |
| audio thread | the fix is preflight on the command thread; no allocation, lock, wait or log is added anywhere on the render path; the ring is read by the existing `snapshot()` before the refusal and written only by the existing `consumeLandEvents()` | `src/core/ControlCommandsSessionRecordLand.cpp:459` vs `:464` | unchanged |
| platform | Qt 5.15 / MSVC build requirements: no Qt-6-only API, no `std::filesystem`, no POSIX-only calls; the test uses `QTEST_MAIN`, `QtTest` macros and headers already used by the neighbouring test | new file | compiled here with Qt 6.12/GCC 16 (`build-8-tests.log`, EXIT=0) |

## Callers and siblings checked

- `validateMidiDestination()` has exactly two call sites, `:224` (recorded pair) and `:242` (session cell); both now get the check, so neither path can land an uncopyable clip.
- `sessionrecord::landPairState()` (`:374`, exported in `ControlCommandsSessionRecordInternal.h:208-209`) has exactly ONE caller: the land handler's per-pair loop after `validateLandRequest()` (`:459`), so no other route reaches `copySlotContent()` without the preflight.
- `canLandMidiOn()` still gates the destination first; a PatternTrack destination requires `patternIndex() == pattern`, and that implies the column exists, so no legitimate PatternTrack landing is newly refused.
- `copyPatternNotes()` (`:282`) keeps its own guard — unchanged behaviour for its single caller.
- Unchanged message and behaviour for the existing destination refusal (`:155-161`), so callers and tests that match on it keep working.
- No command was added, no schema changed, no control-command snapshot change: this is a refusal in an existing command, and `session.arrangement_record_land` keeps its reversibility class (`src/core/ControlReversibilityTableSessionView.cpp:117-119`).

## Gates

Run individually, each with its exit code appended to its own log (the sandbox's `feature_check.py` cannot run here; see below):

| Gate | Command | Log | Exit |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | 0 — "PASS: every tracked source in scope is registered (2820 fork-NEW, 1214 inherited, 49 tooling)", 0 stale |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | `gate-all-sources-reproduce.log` | 0 — "REPRODUCES" |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream-regression.log` | 0 |
| check-namespace | `tests/scripted/check-namespace` | `gate-check-namespace.log` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | 0 |
| file-length | `bash tests/file-length-gate.sh --check` | `gate-file-length.log` | 0 — "PASS (check mode: no regressions; baseline not written)" |
| complexity | `bash tests/complexity-gate.sh --check` | `gate-complexity.log` | 2 — "complexity-gate: lizard is not installed — run: pip install lizard". The one function I changed, `validateMidiDestination`, is 1 + 2 `if` + 2 `?:` = CCN 5 by hand, under the gate's target of 10; no function or file is new apart from the test file (222 lines) |

`python3 …/feature_check.py <worktree>` **cannot run in this lane** — exit 1, and not because of my patch:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
…
subprocess.CalledProcessError: Command '['git', '-C', '…/gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9a36b46186ada831ed4f536e29749f2']' returned non-zero exit status 97.
```

(`gates-1.log`, `gates-2-final.log`, both EXIT=1.) The script computes its ratchet baseline lazily by checking the base commit out into `~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree`, which the lane's read-only sandbox and git guard forbid; its own warmer (`warm_feature_baselines.py`) documents exactly this ("Inside a lane jail that directory is read-only and the bunny git guard refuses the checkout … got 'feature_check.py exited 1'"). This base (`23cd3568d9`, the branch's cut point) has no cached listing (`gate-baselines/` holds no `23cd3568*.json`), and no user systemd is reachable from this session to run the timer that would fill it. I did not bypass the guard. Every row it would run was run by hand above, and they pass.

Coordination note: to satisfy the all-sources derivation the new test file had to be tracked, so it was staged (`git add` explicit paths) and `tests/all-sources.txt` was re-derived with the manifest's OWN published recipe (see `## Self-check`), not hand-edited.

## Commands run (exact, as typed)

```
cmake --build build --target ControlSessionRecordLandTest -j4                      # EXIT=0
ctest -R ControlSessionRecordLandTest --output-on-failure                          # EXIT=8  (RED)
cmake --build build --target zene ControlSessionRecordLandTest -j4                 # EXIT=0
ctest -R ControlSessionRecordLand --output-on-failure                              # EXIT=8  (UndoTest not built)
cmake --build build --target ControlSessionRecordLandUndoTest -j4                  # EXIT=0
ctest -R ControlSessionRecordLand --output-on-failure                              # EXIT=0
git diff -- src/core/ControlCommandsSessionRecordLand.cpp > …/logs/fix.patch       # EXIT=0
git apply -R …/logs/fix.patch                                                      # EXIT=0
cmake --build build --target ControlSessionRecordLandTest -j4                      # EXIT=0
ctest -R ControlSessionRecordLandTest --output-on-failure                          # EXIT=8  (RED after revert)
git apply …/logs/fix.patch                                                         # EXIT=0
cmake --build build --target zene ControlSessionRecordLandTest -j4                 # EXIT=0
ctest -R ControlSessionRecordLand --output-on-failure                              # EXIT=0
ctest -R '^(ControlSuccessPaths|ControlSessionTransitions)$' --output-on-failure   # EXIT=8  (see Other findings)
cmake --build build --target rebuild_cache                                         # EXIT=0
cmake --build build --target ControlSessionRecordLandPatternTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest -j4   # EXIT=0
ctest -R ControlSessionRecordLand --output-on-failure                              # EXIT=0  (3/3)
git apply -R …/logs/fix.patch                                                      # EXIT=0
cmake --build build --target ControlSessionRecordLandPatternTest -j4               # EXIT=0
ctest -R ControlSessionRecordLandPatternTest --output-on-failure                   # EXIT=8  (RED, final file)
git apply …/logs/fix.patch                                                         # EXIT=0
cmake --build build --target zene ControlSessionRecordLandPatternTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest -j4  # EXIT=0
ctest -R ControlSessionRecordLand --output-on-failure                              # EXIT=0  (3/3, final)
bash tests/fork-sources-gate.sh                                                    # EXIT=0
bash tests/all-sources-reproduce.sh                                                # EXIT=0
bash tests/no-upstream-regression-gate.sh                                          # EXIT=0
tests/scripted/check-namespace                                                     # EXIT=0
bash tests/no-tautology-gate.sh                                                    # EXIT=0
python3 tests/doc-figures-gate.py                                                  # EXIT=0
bash tests/file-length-gate.sh --check                                             # EXIT=0
bash tests/complexity-gate.sh --check                                              # EXIT=2  (lizard missing)
python3 …/feature_check.py <worktree>                                              # EXIT=1  (no baseline cache in the lane; guard refuses the checkout)
```

Every one of them ran from the worktree, `ctest` from `build/tests`; every log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-29.r1/logs/`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted (`git apply -R …/logs/fix.patch`, EXIT=0; rebuild EXIT=0): `ctest -R ControlSessionRecordLandPatternTest` EXIT=8, both cases `FAIL! … '!refused.ok' returned FALSE` (`test-8-red-final.log:7-10`). Restored (`git apply …/logs/fix.patch`, EXIT=0; rebuild EXIT=0): `ctest -R ControlSessionRecordLand` EXIT=0, 3/3 passed (`test-9-green-final.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** The dummy render thread is stopped in `initTestCase` so the test is the ring's only producer; ticks come from the injected `SessionClockContext` (`positionTicks` 0 then 96); cell and track indexes are fixed. Counts asserted are drained from the ring itself (`pending()`), not timed.
- **Fix at the cause and complete: every caller and sibling checked.** `validateMidiDestination` (`:153`) is the single preflight for both entrances (`:224` recorded pair, `:242` session cell); `landPairState` (`:374`) has one caller, after the preflight (`:459`); `copyPatternNotes` (`:282`) keeps its own guard; the PatternTrack destination case cannot be affected (it requires `patternIndex() == pattern`); the destination-refusal message and behaviour are unchanged. `session.arrangement_record_land`'s siblings in the `session` group are `session.set_slot`/`set_scene`/`set_grid`/`set_*`, `stop_all`, `back_to_arrangement`, `capture_to_slot`, `pattern_*`, `arrangement_record_arm/status` — none of them copies pattern notes; the ones that name a pattern (`set_slot`) already refuse a missing id via `checkSlotPatternExists` (`src/core/ControlCommandsSession.cpp:168-175`), which is the same rule and the same wording this fix adds to landing. `midi.retro_capture_to_clip` / `session.capture_to_slot` create the pattern they write, so their id is in the store by construction.
- **No collateral damage.** Nothing is refused unless the pattern id is outside the store: a stored pattern with no notes still lands as an empty clip exactly as before (`ControlSessionRecordLandTest::everyPairBecomesOneClipAtItsRecordedTicks`, still `midi_pattern_copied`, passing in `test-9-green-final.log`). Old projects and saved data are untouched: the change reads `PatternStore::numOfPatterns()` only, adds no schema field, no migration and no load-path check (`SessionModel` stays permissive on load — the refusal happens at landing with an actionable message, and the cell keeps its stored value, asserted in the second test). No ring event is dropped on refusal, so the user can restore the pattern and land the same performance (asserted in the first test). Undo is unchanged: the refusal returns before `checkpointLandTracks()` (`:469`), so a refused pass adds no undo step, and a landed pass is still one composite checkpoint (`ControlSessionRecordLandUndoTest`, passing). Nothing on the audio thread changed.
- **`feature_check.py` row.** Cannot pass in this lane for a reason outside the patch: the script's ratchet baseline for base `23cd3568d9` is not cached, the cache directory is read-only in the sandbox and the git guard refuses the checkout the script uses to compute it (`gates-2-final.log`, EXIT=1, exact output above). All seven gates that can run were run individually and pass; the eighth (complexity) cannot run because `lizard` is not installed, and its only measured new item is a CCN-5 edit to an existing function. `submit_check.py <worktree> new-p15-29` therefore reports 5 PASS (commits, clean tree, report, tests added, test registered) and this one FAIL (`submit-2-final.log`, EXIT=1) — nothing else is outstanding, and the row flips to PASS unchanged once the base listing is warmed outside the lane.
- **ALREADY-FIXED / FALSE-POSITIVE code reference: not applicable.** The verdict is FIXED, proved by the before/after runs above, not by pointing at code that already had the behaviour.
- **The `all-sources.txt` derivation.** The gate refused my hand-added entry ("'-' is an entry the recipe does not derive", `gate-all-sources-reproduce.log`) because the recipe is `git ls-files`, which cannot see an untracked file. The new test file was staged, and the manifest was re-derived with the recipe published in its own header (extracted and run by `tests/all-sources-reproduce.sh`'s own rule):
  `sed -n '/^# Regenerate with/,/^# Verify it/p' tests/all-sources.txt | sed -e '1d' -e '$d' -e 's/^# \{0,1\}//' > recipe.sh; bash recipe.sh > derived.txt` (RECIPE_EXIT=0, 3605 entries, includes `tests/src/core/ControlSessionRecordLandPatternTest.cpp`), then the manifest was rewritten as its 159 header lines plus that output. `bash tests/all-sources-reproduce.sh` → EXIT=0, "REPRODUCES". No entry was deleted and the header was not edited.
- **File-length.** My first attempt put the tests in `tests/src/core/ControlSessionRecordLandTest.cpp` and produced a real new regression (`gate-file-length.log` first run: "REGRESSION: new file over 500 lines: tests/src/core/ControlSessionRecordLandTest.cpp (526)", EXIT=1). I did not raise the limit or touch the baseline: the cases moved to their own file, the shared file is back at HEAD, and the gate now exits 0.
- **Registration.** The new test source is in `tests/fork-sources.txt` (in its sorted place with the other session-record tests) and `tests/all-sources.txt` (derived, see above), and its target is in `tests/CMakeLists.txt` with an entry in `tests/upstream-modifications.txt` saying why. This report is listed at the end of `tests/fork-sources.txt` like the other cluster reports. `tests/CMakeLists.txt` is an inherited file, hence the ledger entry; the two manifest files are the ledgers themselves and are not listed.

## Other findings

- `ControlSessionTransitions` and `ControlSuccessPaths` fail in this build tree for reasons independent of this cluster: `build/plugins/TripleOscillator` contains no plugin module, so the project reports `missing_devices: [{identity: "tripleoscillator", reason: "the instrument plug-in module was not found or could not be created"}]` and the two audible checks fail ("the launched MIDI cell sounds", "the landed clip sounds in the arrangement"); and the MIDI file filters are absent, so `project.import` / `project.export_midi` refuse with "no import filter in this build takes …" / "the midiexport filter is not loadable in this process" (`test-6-e2e.log`). The landing checks inside both scripts pass ("the MIDI performance lands one clip ok", "the landed clip carries the pattern's notes ok"). I did not re-run these two against a reverted build: the failures name absent build artifacts, not the landing decision.
- `bash tests/complexity-gate.sh --check` exits 2 in this environment because `lizard` is not installed, so the complexity ratchet is unmeasured here (the gate reports nothing rather than failing, which is why `feature_check.py` would have shown it as PASS).

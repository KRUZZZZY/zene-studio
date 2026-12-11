FIXED

# Cluster new-p9-369-port: loading markers bypasses action argument validation

## Verdict

REAL, FIXED. `marker.set` validates a marker's action pair before storing it
(`readMarkerAction` → `actionArgsAreRunnable`, `src/core/ControlCommandsMarkers.cpp:139`),
but `ProjectMarkers::load` stored the file's `action`/`args` attributes verbatim
(`src/core/ProjectMarkers.cpp` load loop, pre-fix lines 235-237). A hand-edited
(or older-build) project file could therefore load a marker whose pair could
never run — unknown command, a `marker.*` command, invalid/non-object args
JSON, or args its schema refuses — and every playback crossing of it would
warn/refuse in `MarkerActions::runMarkerAction` (`src/core/MarkerActions.cpp:196`)
instead of the mistake being caught at load.

## Fix (one definition, both entry points)

- `markeractions::actionProblem(action, args)` (`include/MarkerActions.h:59`,
  `src/core/MarkerActions.cpp:206`): empty when the pair can run; otherwise
  why not — `marker.*` guard, unregistered command, invalid/non-object JSON,
  or `ControlRegistry::validateArgs` (the check `invoke()` runs,
  `src/core/ControlRegistry.cpp:255`) refusal.
- `actionArgsAreRunnable` (`src/core/ControlCommandsMarkers.cpp:139`) now
  delegates to it, so `marker.set` and the loader share one definition. The
  earlier private copy also silently treated unparseable args as `{}` (via
  `.object()` on an invalid/empty document), which could store a pair the
  crossing then refuses as malformed JSON; the shared check rejects those too.
- `ProjectMarkers::load` (`src/core/ProjectMarkers.cpp:262`): a non-runnable
  pair is dropped with its arguments and reported via `reportActionDropped`
  (`src/core/ProjectMarkers.cpp:108`) — `qWarning` plus
  `Song::collectError` (the load-errors dialog channel), the warp-marker
  precedent (`src/core/Clip.cpp:824-827`, `src/core/ProjectMarkers.cpp:99-114`).
  The marker itself loads (position/name are the user's); loading refuses
  nothing, so a project only a newer build can run still opens. Valid pairs
  load byte-identical: `save()` is untouched, and a project written by the
  pre-fix build that passes `marker.set` validation loads exactly as before.

Siblings checked: `restore()`/`replace()` only carry already-validated lists
(marker undo) or test seams (SessionPerformTest) — the loader is the only
file entry point; `AafImportBuild` never sets actions; `marker.add` has no
action field. No audio-thread code touched (validation runs at load and in a
UI-thread command); no new control commands; undo unchanged (one
`restore(before/after)` step per `marker.set`).

## Regression tests

`tests/src/core/ProjectMarkersTest.cpp:459`
`aLoadedMarkerActionThatWouldNotValidateIsDroppedAndReported` (plain +
valid tempo markers load whole; missing-bpm, out-of-range, unknown-command,
`marker.*`, extra-arg and bad-JSON markers load with the pair dropped; the
report names each dropped action) and the boundary case
`aLoadedMarkerElementWithOnlyValidActionsReportsNothing`. The RED runs first
failed on the new case only after `jumpGoesToTheNextMarker` was made
self-contained (it previously relied on a marker an earlier case left behind,
which the new clearing cases removed — same assertions, own setup).

## Evidence (logs in .../runs/new-p9-369-port.r2/logs)

| Check | Command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target ProjectMarkersTest -j4` (`build-1-red.log`, `build-2-red.log`, `build-3-red.log`) | 0 |
| RED test | `ctest -R '^ProjectMarkersTest$' --output-on-failure` cwd `build/tests` (`test-1-red.log`, `test-2-red.log`, `test-3-red.log`) | 8 (final: 15 passed, 1 failed — `marker 3 kept action 'transport.set_tempo' args '{}'`) |
| GREEN build | `cmake --build build --target ProjectMarkersTest SessionPerformTest zene -j4` (`build-5-green.log`; `build-4-green.log` exit 2: missing `<QString>` in the new header decl, fixed) | 0 |
| GREEN test (family) | `ctest -R '^(ProjectMarkersTest\|SessionPerformTest)$' --output-on-failure` (`test-4-green.log`) | 0 |
| Patch capture + revert | `git diff -- include/MarkerActions.h src/core/MarkerActions.cpp src/core/ControlCommandsMarkers.cpp src/core/ProjectMarkers.cpp > logs/fix.patch` (154 lines) then `git apply -R logs/fix.patch` | 0 |
| Reverted build | `cmake --build build --target ProjectMarkersTest -j4` (`build-6-reverted.log`) | 0 |
| Reverted test | `ctest -R '^ProjectMarkersTest$' --output-on-failure` (`test-5-reverted.log`) | 8 (same single failure) |
| Re-apply | `git apply logs/fix.patch` | 0 |
| Re-applied build | `cmake --build build --target ProjectMarkersTest SessionPerformTest zene -j4` (`build-7-reapplied.log`) | 0 |
| Re-applied test | `ctest -R '^(ProjectMarkersTest\|SessionPerformTest)$' --output-on-failure` (`test-6-reapplied.log`) | 0 |
| Siblings build/test | `cmake --build build --target WarpMarkersTest ClipWarpPersistenceTest AafImportTest -j4` (`build-8-siblings.log`) → `ctest -R '^(WarpMarkersTest\|ClipWarpPersistenceTest\|AafImportTest)$' --output-on-failure` (`test-7-siblings.log`, 3/3) | 0 |
| Gates | `python3 .../feature_check.py <worktree>` (`gates-1.log`, RESULT: PASS, 8/8) | 0 |
| Complexity / file-length | `bash tests/complexity-gate.sh --check` (`gate-complexity.log`), `bash tests/file-length-gate.sh --check` (`gate-filelen.log`) | 0 |
| Whitespace | `git diff --check` | 0 |

## Files in the fix commit

- `include/MarkerActions.h`
- `src/core/MarkerActions.cpp`
- `src/core/ControlCommandsMarkers.cpp`
- `src/core/ProjectMarkers.cpp`
- `tests/src/core/ProjectMarkersTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p9-369-port.md`

Registration: all five product/test files were already listed in
`tests/fork-sources.txt` (ProjectMarkers.cpp:2242, MarkerActions.h/cpp,
ControlCommandsMarkers.cpp:1847, ProjectMarkersTest.cpp:3038) and are
fork-NEW, so no list-file change was needed; the gates above confirm it.

## Other findings

- `SessionPerformTest::invalidMarkerActionArgumentsAreReported` deliberately
  stores invalid pairs via `replace()` to exercise the crossing's own
  warnings. That stays reachable by design (the crossing must stay safe for
  any in-memory state); not changed here.
- `MarkerActions::runMarkerAction` still validates JSON shape at crossing
  time (needed for in-memory states the loader never sees). No change.

## Self-check

- [x] Verdict backed by evidence seen this session: loader stored pairs
    verbatim (`ProjectMarkers.cpp` pre-fix 235-237); RED test failed with
    `marker 3 kept action 'transport.set_tempo' args '{}'` (test-3-red.log).
- [x] Deterministic regression test, no sleeps/timing: synchronous
    `load()`/`find()`/`hasErrors()` assertions; fails without the fix
    (test-5-reverted.log, exit 8), passes with it (test-6-reapplied.log,
    exit 0).
- [x] Fix at the cause, siblings checked: shared `actionProblem` used by
    `marker.set` and `load`; `restore`/`replace`/`add`/AAF checked (above).
- [x] No collateral damage: valid projects load/save byte-identical
    (boundary test + `markersRoundTripThroughTheProjectFile` green);
    a non-runnable pair drops only that pair, never the marker or project.
- [x] Realtime/undo/commands: no audio-thread change, no new commands,
    undo path untouched.
- [x] Sibling commands named by the submit check: in
    `src/core/ControlCommandsMarkers.cpp` the diff touches only
    `actionArgsAreRunnable` (now delegating to `actionProblem`); `marker.add`
    (no action field), `marker.list`, `marker.jump` and `marker.remove` are
    unchanged and unaffected — `marker.set` keeps its refusal (same
    `InvalidArgs` path, broader JSON-shape rejection noted above).
    `transport.*` (audition/get_state/play/panic/...) are not defined in any
    changed file; they appear only as possible marker-action targets invoked
    by the unchanged crossing path, so their registration and behaviour are
    untouched.
- [x] Gates pass: feature_check RESULT: PASS (`gates-1.log`, exit 0);
    complexity and file-length gates exit 0; `git diff --check` exit 0.
- [x] No skips added (`QSKIP`/`QEXPECT_FAIL` absent from the diff); test
    functions stay within CCN 10 (complexity gate PASS).

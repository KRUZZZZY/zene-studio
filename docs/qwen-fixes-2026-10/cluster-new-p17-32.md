FIXED

# cluster new-p17-32 — a folder outside the session grid reported a successful empty launch

Finding: `session.launch_group` checked the song's tracks for the folder but never checked that the folder's
column is inside the session grid, so a folder past the grid's tracks returned `ok` with `launched: []`.

## Verdict: REAL, fixed at the cause

1. **The grid is its own model and can be smaller than the song.** `include/SessionModel.h:310` is
   `int trackCount() const { return m_trackCount; }`; `session.set_grid` writes it independently of the song's
   track list (`src/core/ControlCommandsSession.cpp:338` → `SessionModel::setTrackCount`,
   `src/core/SessionModel.cpp:208`). Nothing grows the grid when a track is added: `setTrackCount` is called only
   by that command and by the model's own tests.
2. **The handler had no grid check on the folder's column.** Before the fix,
   `src/core/ControlCommandsSessionPerform.cpp:201` resolved the folder from the *song's* tracks alone
   (`folderColumn` = `dynamic_cast<const TrackFolder*>(tracks[index])`), and the launch loop that followed was
   bounded by `std::min(model->trackCount(), tracks.size())` (line 207). A folder at a column ≥ `trackCount()`
   therefore passed both guards and no iteration of the loop could reach its descendants, so the handler fell
   through to `ControlResult::success(...)` with an empty `launched` array.
3. **The family's contract is to refuse an out-of-grid address.** `src/core/ControlCommandsSessionShared.h:215`
   (`gridContains`) refuses a cell address outside the grid with `InvalidArgs` and the `session.set_grid resizes
   it` hint; the same file's `cellOf` (`ControlCommandsSessionPerform.cpp:63`) applies it to `session.release_slot`
   and `session.jump_slot`. `session.launch_group`'s `track` is the same kind of live address — a track column the
   grid must hold — so the same refusal applies. The contrast is `session.subscene_launch`
   (`src/core/ControlCommandsSessionSubScenes.cpp:140-172`), whose columns are *stored* data and are reported in
   `skipped`, not refused; that path is untouched.

## The fix (product code)

`src/core/ControlCommandsSessionPerform.cpp:200-208` — the folder's column is read once and bounds-checked against
the grid right after the folder itself is validated:

```cpp
const int index = args.value(QStringLiteral("track")).toInt(-1);
const TrackFolder* folder = folderColumn(index);
if (folder == nullptr) { return ControlResult::failure(... "'track' is the column of a folder track" ...); }
// The grid is its own model, so the folder's column is bounds-checked before it is used: a folder past the
// grid's tracks reaches none of its cells, and that is a bad address - not a launch that found nothing.
if (index >= model->trackCount())
{
    return ControlResult::failure(ControlErrorKind::InvalidArgs,
        QStringLiteral("track %1 is outside the grid's %2 tracks; session.set_grid resizes it").arg(index).arg(model->trackCount()));
}
```

Why this shape:

- **At the cause, once.** The address is validated before any work; no second check in the loop is needed, and the
  loop's `min(trackCount, tracks.size())` bound stays as it is.
- **Nothing else moved.** The "not a folder" refusal and the scene refusal keep their wording and order; the
  message mirrors `session.set_scene`'s existing `scene %1 is outside the grid's %2 scenes; session.set_grid
  resizes it` (`src/core/ControlCommandsSession.cpp:455`).
- **No registration change**, so the command catalogue and `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  do not move (`ControlCommandsSnapshot` passes, below). No new command.
- **No undo change.** The refusal returns before `recordSessionEdit`/`addUndoStep`; the command stays
  `NotMutating` in `src/core/ControlReversibilityTableDevices.cpp:243`.
- **No audio-thread work.** `launchGroup` is a registry handler on the model thread; the added code allocates only
  the failure `QString` on the refusal path, exactly like every sibling refusal, and the success path is unchanged.

## Regression test

`tests/src/core/SessionPerformTest.cpp:290-311`, `SessionPerformTest::aGroupOutsideTheGridIsRefused`:

- appends a folder plus one child track, then `session.set_grid {tracks: <folder column>}` so the grid stops at the
  folder's own column (its children cannot be reached from it);
- asserts `session.launch_group {track: <folder column>, scene: 0}` answers `InvalidArgs` — this is the assertion
  that fails without the fix (`errorKind` 0 instead of 3);
- then grows the grid to hold the folder, sets one audio cell in the child column and asserts the same call now
  launches exactly that column. This is the reconfiguration path and the no-over-reach proof: the refusal is
  about the address, and an in-grid folder still launches.

Determinism: no sleeps, no wall clock, no threads. The grid size is injected through `session.set_grid`, the scene
and columns come from `song->tracks().size()`, and the launch reply is read synchronously; the scheduler is reset at
the end, as `aGroupLaunchesTogether` already does.

## Test matrix

| path | case | where |
| --- | --- | --- |
| normal | folder inside the grid, one in-grid child cell → `launched: [column+1]` | `aGroupLaunchesTogether` (existing) + the second half of the new test |
| failure | folder column outside the grid → `InvalidArgs` | new test, first assertion |
| exhaustion | no quota or counter exists in this handler (no budget, no `MaxCount`), so there is no exhaustion path; the loop is bounded by `min(trackCount, tracks.size())` and a folder in the grid with no in-grid children still answers `ok` with an empty `launched` — the empty-folder reply, unchanged |
| reconfiguration | grid shrunk below the folder, then grown again → refused, then launched | new test |
| audio thread | not on the audio path: a registry handler; the launched cells go through `session.launch_slot` as before | reasoning + `RealtimeSnapshotTest` not touched |
| platforms | plain C++20/Qt core API, no platform, no filesystem, no Qt-6-only call added | build below |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-32.r1/logs`)

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene SessionPerformTest -j4` (test added, no fix yet) | 0 (notification; log ends `Built target SessionPerformTest`) | `build-1.log` |
| 2 | `ctest -R '^SessionPerformTest$' --output-on-failure` from `build/tests`, first RED sighting | 1 test failed out of 1 (the wrapper's `echo EXIT=` went to the terminal, superseded by #3) | `test-1-red.log` |
| 3 | same ctest, exit captured in the log | **8** | `test-2-red.log` — `FAIL! … aGroupOutsideTheGridIsRefused() … Actual …errorKind): 0 / Expected (ControlErrorKind::InvalidArgs): 3` |
| 4 | `cmake --build build --target zene SessionPerformTest -j4` (fix applied) | 0 | `build-2.log` |
| 5 | `ctest -R '^SessionPerformTest$' --output-on-failure` (fix applied) | **0** (`1/1 Passed`) | `test-3-green.log` |
| 6 | `cmake --build build --target SessionSubSceneTest SessionModelTest SessionTransitionsTest SessionCommandArgsTest SessionMalformedAttributeTest ReversibilityContractTest -j4` (family binaries) | 0 | `build-3.log` |
| 7 | `ctest -R '^(SessionPerformTest\|SessionSubSceneTest\|SessionModelTest\|SessionCommandArgsTest\|SessionTransitionsTest\|SessionMalformedAttributeTest\|ControlCommandsSnapshot\|ReversibilityContractTest)$' --output-on-failure` before the family binaries existed | 8 — 6 tests `Not Run` (missing executables), 2 passed | `test-4-family.log` (superseded by #8) |
| 8 | same family ctest after #6 | **0** — 8/8 passed | `test-5-family.log` |
| 9 | `git diff -- src/core/ControlCommandsSessionPerform.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 10 | `git apply -R logs/fix.patch` (product change reverted, test kept) | 0 | — (`git status` showed only the test modified) |
| 11 | `cmake --build build --target zene SessionPerformTest -j4` | 0 | `build-4-reverted.log` |
| 12 | `ctest -R '^SessionPerformTest$' --output-on-failure` (reverted) | **8** | `test-6-red-proof.log` — `FAIL! … SessionPerformTest.cpp(299)` |
| 13 | `git apply logs/fix.patch` (fix restored) | 0 | — |
| 14 | `cmake --build build --target zene SessionPerformTest -j4` | 0 | `build-5-reapplied.log` |
| 15 | `ctest -R '^SessionPerformTest$' --output-on-failure` (restored) | **0** | `test-7-green-proof.log` |
| 16 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `gates-1.log` |

So: reverted → the new test fails (exit 8); restored → it passes (exit 0), and the 8-test family passes.

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`git apply -R logs/fix.patch` (exit 0) → `build-4-reverted.log` (exit 0) → `test-6-red-proof.log` (ctest exit 8,
`FAIL! : SessionPerformTest::aGroupOutsideTheGridIsRefused() … Actual …errorKind): 0; Expected
(ControlErrorKind::InvalidArgs): 3; Loc: SessionPerformTest.cpp(299)`). `git apply logs/fix.patch` (exit 0) →
`build-5-reapplied.log` (exit 0) → `test-7-green-proof.log` (ctest exit 0, `100% tests passed out of 1`). Steps 9-15
above.

**2. The test is deterministic.** No `qWait`, no sleep, no timer, no thread. Injected values: the grid size through
`session.set_grid` (`tracks = song->tracks().size()`, `scenes = 3`), the cell through `session.set_slot`, and the
launch reply read synchronously from `ControlRegistry::invoke`. `sessionScheduler().reset()` at the end mirrors the
neighbouring test.

**3. The fix is at the cause and complete.**
Callers of `session.launch_group`: the session grid's scene menu
(`src/gui/SessionGridMenus.cpp:270`, a `CommandCall` with `ask = true`, so the command's refusal reaches the user as
the standard error) and `SessionPerformTest`. Siblings checked: every cell command in the same family
(`session.launch_slot`, `release_slot`, `jump_slot`, `set_slot`, `clear_slot`, `follow_set`, `set_follow_actions`)
bounds-checks its address through `gridContains`/`cellOf` (`ControlCommandsSessionShared.h:215`,
`ControlCommandsSessionPerform.cpp:63`), so this handler now matches them. `session.launch_scene` takes only a scene
and already checks `sceneCount()`. `session.subscene_launch` (stored columns) deliberately reports `skipped` instead
(`ControlCommandsSessionSubScenes.cpp:140-172`) and is not affected. `folderColumn` has exactly one caller, this
handler. The registration entry, its schema and its reversibility class are unchanged, and
`ControlCommandsSnapshot` (the canary) passes.

**4. No collateral damage.** The only behaviour that changes is the refusal of a folder column the grid does not
hold. The scene refusal's wording and order, the "not a folder" refusal, the loop bound, the reply shape
(`launched`/`refused`/`scene`) and persistence are untouched — no save/load code was edited, so old projects load
and render exactly as before, and `session.set_grid`'s undo checkpoint is not involved. Callers that legitimately
hold columns inside the grid are not hit: an in-grid folder with cells launches as before
(`aGroupLaunchesTogether` passes), and the new test's second half proves the same folder launches once the grid
holds it. There is no case where a legitimately reachable folder column equals `trackCount()` — grid columns are
`[0, trackCount)`.

**5. ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed: the verdict is FIXED. The pre-fix code is on record in
`logs/fix.patch` (a `-U3` diff whose `-` line is the old `folderColumn(args.value(...))` call) and the pre-fix
failure in `logs/test-2-red.log` and `logs/test-6-red-proof.log`.

**Sibling commands in the changed command file.** The file registers `session.release_slot`, `session.jump_slot`,
`session.capture_scene`, `session.set_playlist`, `session.launch_group`, `session.setlist`, `session.setlist_go`.
`release_slot`/`jump_slot` address one cell and already refuse an out-of-grid one via `cellOf`
(`ControlCommandsSessionPerform.cpp:63-71`); `capture_scene` reads the playing cells, writes a new row and has no
caller-supplied column; `set_playlist`/`set_scene` name scenes and check `sceneCount()`
(`ControlCommandsSessionPerform.cpp:158-171`); `setlist`/`setlist_go` are a config preference, not grid addresses.
None of them takes a folder column, so none needs the same check.

## Other findings

- `src/gui/SessionGridMenus.cpp:270` offers "Launch a Folder's Cells Here..." from the **scene** context menu with
  `fixed = {scene}` only, so the command form has to ask the user for `track` in a menu that knows no folder. Not
  changed here (outside this finding's scope, and it would alter a GUI entry point): the command it calls is the
  one fixed above.
- `session.launch_group` still answers `ok` with `launched: []` for a folder that is inside the grid but whose
  children are all outside it (or whose cells are empty). That is the empty-folder reply, left as it is on purpose;
  the finding is about the folder's own column, and rejecting the empty case too would refuse a legitimate
  "nothing to launch" answer.

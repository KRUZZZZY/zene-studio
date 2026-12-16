ALREADY-FIXED

# Cluster 3412 — Recording recovery creates an unjournaled track and clip

Verdict: **ALREADY-FIXED** on this branch. The defect the finding describes was real, and it was fixed
by `e4a483cbf0` ("feat(recording): offer undoable recovery at startup via `record.recovery_place`"),
which is an ancestor of HEAD (`8e48d6bd35`). No product code was changed in this session; the
regression test that covers the defect already exists in the tree and was proven to fail when the old
handler is restored (RED, exit 8) and to pass with the current code (GREEN, exit 0).

## What the finding described (historical, pre-`e4a483cbf0`)

`src/gui/RecordingRecoveryMenu.cpp` ran `record.recovery_restore` (which only resolves the take's
journal and records its own undo step) and then created the track and clip itself in a local
`placeOnNewTrack()` with `Track::create(Track::Type::Sample, ...)` and `track->createClip(...)`.
One `control.undo` therefore reverted only the journal write and left the imported audio on a new
track. `git show e4a483cbf0 -- src/gui/RecordingRecoveryMenu.cpp` shows exactly that function being
deleted.

## Evidence on this branch

- `src/gui/RecordingRecoveryMenu.cpp:65-72` — `placeTake()` now invokes the single command
  `record.recovery_place`; it creates nothing itself. The file no longer includes `Engine.h`,
  `SampleTrack.h` or `SampleClip.h`, and has no `Track::create` / `createClip` call at all.
- `src/gui/RecordingRecoveryMenu.cpp:115-117` — the File > Recover Recordings action runs that one
  function; `src/gui/RecordingRecoveryMenu.cpp:164-167` — the startup offer runs the same function
  for each take. Both entry points therefore share the command, not a second code path.
- `src/core/ControlCommandsRecordingPlace.cpp:62-72` — `landRecoveredTake()` creates the sample track
  and its clip **inside the command** (`Track::create` at line 65, `createClip(TimePos(0))` at
  line 68), and removes the track again if the clip does not hold the file.
- `src/core/ControlCommandsRecordingPlace.cpp:122-142` — one `addUndoStep()` covering both halves:
  the undo lambda resolves the placed track by its stable id, calls `control::removeTrack(track)` and
  rewrites the journal as `in_progress` (line 123-128); the redo lambda places the file again and
  marks the journal `restored` (line 129-142). The step is recorded only after the take has landed
  (comment at line 120-121), so a failed placement leaves no undo step.
- `src/core/ControlRegistryRegistrations.cpp:77` and `include/ControlRegistry.h:454` — the command is
  registered; `tools/mcp-zene-control/zene_control/commands_snapshot.json:26914` documents the agent
  surface. `record.recovery_restore` remains the resolve-only verb, as its description states.
- `tests/src/gui/RecordingRecoveryMenuTest.cpp:203-212` — the regression test drives the real menu
  action and asserts the reported symptom directly: after `control.undo`, `Engine::getSong()->tracks().size()`
  is back to `tracksBefore` (line 208), the journal is `in_progress` (line 209), and redo places the
  track again (line 211-212).
- Related coverage in the same file: `aPlaceUndoRedoIsOneStep()` (line 470; undo depth +1/-1),
  `aRedoThatCannotPlaceKeepsTheOffer()` (line 423; undo depth unchanged after a declined redo),
  `aTakeWithNoAudioCannotBePlaced()` (line 266), `aTakeThatDoesNotDecodeIsNotPlaced()` (line 514),
  `aPlaceThatCannotLandRecordsNoUndoStep()` (line 544).

History check (this session):

    git merge-base --is-ancestor e4a483cbf0 HEAD   -> EXIT=0
    git log --oneline -3 -- src/core/ControlCommandsRecordingPlace.cpp
      1794ab5d15 fix(recovery): place a recovered take only when its clip holds the file (cluster new-p23-22)
      cbc959e1f0 fix(recovery): integrate redo failure fix for cluster new-p14-48-port-port
      e4a483cbf0 feat(recording): offer undoable recovery at startup via record.recovery_place (Q050-046)

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal: menu places a take, journal `restored`, track + clip carry the file | `RecordingRecoveryMenuTest::anInterruptedTakeIsPlacedOrDismissed` |
| Undo: one `control.undo` removes track and clip, journal `in_progress` | same test, line 207-209 (the RED failure below is this assertion) |
| Redo: one `control.redo` places the take again; undo depth +1 | `aPlaceUndoRedoIsOneStep` |
| Failure: take holds no recoverable audio | `aTakeWithNoAudioCannotBePlaced` |
| Failure: file does not decode | `aTakeThatDoesNotDecodeIsNotPlaced` |
| Failure: `Track::create`/clip load fails (seam `setRecoveredTakeFailsForTest`) | `aPlaceThatCannotLandRecordsNoUndoStep` |
| Exhaustion/decline: redo cannot land the take | `aRedoThatCannotPlaceKeepsTheOffer` (redo stays on the stack, no undo step) |
| Reconfiguration: startup offer, and the offer disappears after the journal is resolved | `startupAsksOnlyWhenATakeWasInterrupted` |
| Audio thread: no code here runs per period; the change is a command handler on the control thread | by inspection of the unchanged code |
| Platform: unchanged code; no platform-specific API involved | repository-wide gates (below) |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/3412.r1/logs`.

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RecordingRecoveryMenuTest -j4` (worktree root) | 0 | `build-1.log` (`BUILD_EXIT=0`) |
| 2 | `ctest -R RecordingRecoveryMenuTest --output-on-failure` (from `build/tests`) | 0 | `test-2.log` (1/1 passed) |
| 3 | RED: old handler restored in `src/gui/RecordingRecoveryMenu.cpp` (pre-`e4a483cbf0` `placeOnNewTrack`), then `cmake --build build --target RecordingRecoveryMenuTest -j4` | 0 | `build-2.log` (`BUILD_EXIT=0`) |
| 4 | RED: `ctest -R RecordingRecoveryMenuTest --output-on-failure` | 8 | `test-3-red.log` |
| 5 | Restore: `cp logs/RecordingRecoveryMenu.cpp.at-head src/gui/RecordingRecoveryMenu.cpp`; `sha256sum` = `30151b65…` (HEAD's file); `git status --short` empty, `git diff --stat` empty | 0 | — |
| 6 | `cmake --build build --target RecordingRecoveryMenuTest -j4` | 0 | `build-3.log` (`BUILD_EXIT=0`) |
| 7 | GREEN: `ctest -R RecordingRecoveryMenuTest --output-on-failure` | 0 | `test-4-green.log` (`CTEST_EXIT=0`) |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (`GATES_EXIT=0`) |

The RED run failed at exactly the reported symptom:

    FAIL!  : RecordingRecoveryMenuTest::anInterruptedTakeIsPlacedOrDismissed() Compared values are not the same
       Actual   (Engine::getSong()->tracks().size()): 1
       Expected (tracksBefore)                      : 0
       Loc: [../../tests/src/gui/RecordingRecoveryMenuTest.cpp(208)]

(`test-3-red.log`). A cascade failure follows in `startupAsksOnlyWhenATakeWasInterrupted()` because
the previous slot left a resolved take with an unjournaled track; every other slot passes.

Note on the reverse-apply step: the procedure's `git apply -R fix.patch` reverses a whole patch. Here
the fix is already committed in an ancestor, and reversing the whole `e4a483cbf0` version of the GUI
file would delete `offerRecordingRecovery()`/`StartupRecoveryChoice`, which the current header and
test use, so it would not link. The RED run therefore restored only the defected handler body
(the compilable part of the old code) and the file was then restored byte-for-byte
(`sha256sum` `30151b65…`, `git status` clean).

## Gates

    feature-check kads-3412 (base 8e48d6bd3, 0 changed files; logs in .../build/feature-check)
      PASS  fork-sources            exit 0
      PASS  all-sources-reproduce   exit 0
      PASS  no-upstream-regression  exit 0
      PASS  check-namespace         exit 0
      PASS  no-tautology            exit 0
      PASS  doc-figures             exit 0
      PASS  complexity              no new item in your files
      PASS  file-length             no new item in your files
    RESULT: PASS
    GATES_EXIT=0

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  RED: `ctest -R RecordingRecoveryMenuTest` with the pre-`e4a483cbf0` handler put back — `EXIT=8`,
  `test-3-red.log`, failing at `RecordingRecoveryMenuTest.cpp:208` (1 track left, 0 expected).
  GREEN: the same test with the branch code — `EXIT=0`, `test-4-green.log`. Builds: `build-2.log`
  `BUILD_EXIT=0`, `build-3.log` `BUILD_EXIT=0`.
- **The test is deterministic.** No wall-clock timing, sleeps or races. The take is created by the
  test itself in a per-test temp dir, its journal is written through `record.journal_begin` /
  `record.journal_update`, the failure paths use the existing seam
  `control::setRecoveredTakeFailsForTest(bool)` (`ControlCommandsRecordingPlace.cpp:58`, set and reset
  around the call at `RecordingRecoveryMenuTest.cpp:451-453` and `560-562`), and every assertion reads
  the project state or the journal after a synchronous command call.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** This session changed no product code; HEAD's tree is byte-identical to the
  commit under test (`git status` and `git diff` empty, `sha256sum` of the touched file matches). The
  two callers of `placeTake()` (menu action `src/gui/RecordingRecoveryMenu.cpp:117`, startup offer
  `:166`) both go through `record.recovery_place`, and the agent surface runs the same command
  (`commands_snapshot.json:26914`). The sibling verb `record.recovery_restore` stays resolve-only by
  design; `record.recovery_discard` deletes only the journal file, which is not project state and is
  guarded by its own test.
- **No collateral damage.** No code, schema or data format was changed in this session, so old
  projects load exactly as before and no new limit exists to reject other callers. The only committed
  file is this report.
- **If your verdict is ALREADY-FIXED: the code or intended contract that shows it.** Cited above:
  `src/gui/RecordingRecoveryMenu.cpp:65-72` (the GUI delegates, creates nothing),
  `src/core/ControlCommandsRecordingPlace.cpp:62-72` (track + clip created inside the command),
  `src/core/ControlCommandsRecordingPlace.cpp:122-142` (one `addUndoStep`: undo removes the track and
  restores the offer; redo re-places it), and the existing regression test
  `tests/src/gui/RecordingRecoveryMenuTest.cpp:203-212`, proven red without that handler.

## Other findings

- The finding's confidence was "high" and the defect was real; the earlier SKIPPED-SCOPE note said
  the fix needed a command that did not exist. That command (`record.recovery_place`) now exists and
  is registered, so this cluster is closed by `e4a483cbf0`, not by new work.
- No new defect was found in the sibling recovery verbs while checking them. `record.recovery_restore`
  intentionally leaves the project untouched, and its undo behaviour is covered by
  `tests/src/core/JournalBeginGuardTest.cpp`.

ALREADY-FIXED

# Cluster 5392: the punch button can disagree with the active punch region

## Verdict evidence

The finding describes the pre-L03 behaviour: the Punch in/out action was never
synchronised with the timeline, and it seeded its range from the loop markers
only when toggled on. On this branch both halves are already fixed by
commit `8922c25604` ("feat(L03): give punch recording its own ruler range
(Q050-147)"); `git merge-base --is-ancestor 8922c25604 HEAD` gave EXIT=0.

- Synchronised with punch state: `src/gui/editors/SongEditor.cpp:948-950`
  connects the Song timeline's `Timeline::punchChanged` to
  `SongEditorWindow::syncPunchUi()` and calls it once at construction;
  `syncPunchUi()` (`src/gui/editors/SongEditor.cpp:1202-1213`) sets the action
  checked from `timeline.punchEnabled()` (with signals blocked) and enables
  the clear action from `timeline.shouldPersistPunch()`.
- Project load: `src/gui/editors/SongEditor.cpp:1097` connects
  `Song::projectLoaded()` to `adjustUiAfterProjectLoad()`, which calls
  `syncPunchUi()` (`:1216-1222`). Loading also goes through the emitting
  setters: `Timeline::loadSettings` (`src/core/Timeline.cpp:144-150`) calls
  `clearPunch()`, `setPunchRange()` and `setPunchEnabled()`.
- Every punch mutation emits: `Timeline::setPunchRange`,
  `setPunchEnabled` and `clearPunch` all emit `punchChanged`
  (`src/core/Timeline.cpp:81-104`, signal at `include/Timeline.h:133`), so
  agent edits (`transport.punch_set`/`punch_clear`,
  `src/core/ControlCommandsPunch.cpp:202-204,224-225`), `transport.punch_here`
  (through `punch_set`, `src/core/ControlCommandsRecordTools.cpp:27-28`),
  ruler handle drags, undo checkpoints (restored through `loadSettings`),
  and the button itself all re-sync the button. `Song` subscribes to the
  same signal to publish the punch window to the audio engine
  (`src/core/Song.cpp:250-256`), so the button and the gate cannot drift
  apart through different paths.
- Never seeded from the loop: the toggle handler
  (`src/gui/editors/SongEditor.cpp:908-917`) reads the current
  `punchBegin()`/`punchEnd()` and, when there is no range yet, seeds one bar
  at the play position. The comment at `:899-902` and
  `src/core/ControlCommandsPunch.cpp:19-24` record the contract: the punch
  range is the transport's OWN range and the loop markers are never read or
  written. So "move loop markers while punch is enabled" leaving the punch
  region where it is is the intended Q050-147 behaviour, not a stale range.

No product code was changed (final diff is the test file only), so the
GUI-screenshot requirement for a `src/gui` change does not arise.

## Regression test

New slot `punchButtonFollowsLoadUndoAndLoopMovesLeavePunchAlone` in
`tests/src/gui/ArrangerTakePunchTest.cpp` (deterministic: fixed tick values
in multiples of one bar, synchronous `trigger()`/command invokes and
`loadProject()`, `QCoreApplication::processEvents()` only - no sleeps,
timers or races). It covers:

- normal paths: agent `transport.punch_set` checks the button;
  `control.undo` of it unchecks it; the button's own trigger seeds the
  range at the play position (bar 1) while the loop sits at bars 6-8;
- failure/empty path: loading a saved project with no punch region
  unchecks the button;
- reconfiguration: moving the loop markers (bars 10-12) while punch is
  armed leaves `punchBegin`/`punchEnd` at bars 1-2 and the button checked;
- exhaustion/persistence: saving an armed project, clearing punch in
  memory, and loading the file back restores the armed range, the checked
  button and the enabled clear action.

Existing coverage is consistent: `thePunchRangeHasItsOwnHandlesAndArmControl`
asserts agent-edit sync, play-position seeding with the loop untouched, and
clear sync; `punchInHereFromTheRecordMenuShowsTheBand` asserts the button is
checked after the Record menu item arms punch.

Red/green proof for the new test: there is no product change to revert (the
fix predates this branch point), so I removed the
`punchChanged -> syncPunchUi` connection at
`src/gui/editors/SongEditor.cpp:948-949` as a mutation - the exact mechanism
whose absence is the reported bug - rebuilt, and ran the new test: it
FAILED (EXIT=1, `test-3.log`). Restoring the connection (final product diff
empty) made it pass again (EXIT=0). The loop-seeding half is proven by code
inspection (`:910-917` never reads loop markers) plus the assertions above,
which the pre-L03 button (seeded from the loop) would fail.

## Commands (run this session, logs in the run log folder)

- `cmake --build build --target ArrangerTakePunchTest -j4 > .../logs/build-1.log 2>&1` EXIT=0
- `ctest -R ArrangerTakePunch --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) EXIT=0
- `./ArrangerTakePunchTest punchButtonFollowsLoadUndoAndLoopMovesLeavePunchAlone > .../logs/test-2.log 2>&1` EXIT=0 (3 passed, 0 failed)
- mutation (connection removed): `cmake --build build --target ArrangerTakePunchTest -j4 > .../logs/build-2.log 2>&1` EXIT=0; `./ArrangerTakePunchTest punchButtonFollowsLoadUndoAndLoopMovesLeavePunchAlone > .../logs/test-3.log 2>&1` EXIT=1
- mutation restored: `cmake --build build --target ArrangerTakePunchTest -j4 > .../logs/build-3.log 2>&1` EXIT=0; `ctest -R ArrangerTakePunch --output-on-failure > .../logs/test-4.log 2>&1` EXIT=0
- `cmake --build build --target zene -j4 > .../logs/build-4.log 2>&1` EXIT=0
- `cmake --build build --target TimelineTest -j4 > .../logs/build-5.log 2>&1` EXIT=0; `ctest -R '^TimelineTest$' --output-on-failure > .../logs/test-5.log 2>&1` EXIT=0
- `git merge-base --is-ancestor 8922c25604 HEAD` EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` EXIT=0 (all 8 gates PASS)

## Self-check

- Regression test FAILS with the fix mechanism removed and PASSES with it:
  mutation run `./ArrangerTakePunchTest punchButtonFollowsLoadUndoAndLoopMovesLeavePunchAlone` gave EXIT=1 (`test-3.log`, "Compared values are not the same" on the button checked state after an agent edit) with the `punchChanged` connection at `SongEditor.cpp:948-949` removed, and EXIT=0 restored (`test-2.log`, `test-4.log`). No product change ships, so there is no patch to revert; the mutation is the revert of the synchronisation the finding says is missing.
- Deterministic: the new test uses fixed tick multiples of `Bar` (192), synchronous QAction `trigger()` and command invokes, and `saveProjectFile`/`loadProject` on `QTemporaryDir` paths; no wall-clock, sleeps, timers or threads.
- Complete and consistent: every punch-state writer was checked - Timeline setters (`src/core/Timeline.cpp:81-104`), `loadSettings` (`:144-150`), `transport.punch_set`/`punch_clear` (`src/core/ControlCommandsPunch.cpp:202-225`), `transport.punch_here` (through `punch_set`), the ruler drags and the button (both through `punch_set`), and undo (through the Timeline checkpoint/`loadSettings`). All emit `punchChanged`, which both `syncPunchUi` and `Song`'s audio-window publisher consume.
- No collateral damage: no product files changed (`git diff` is the test file only). Old projects without punch attributes load with the button unchecked and no punch element written, exactly as before (asserted by the plain-project half of the new test); armed projects round-trip through save/load (asserted by the armed half).
- ALREADY-FIXED evidence: `src/gui/editors/SongEditor.cpp:948-950` (connection), `:1202-1213` (`syncPunchUi`), `:1097` + `:1216-1222` (project-load sync), `:899-917` (no loop reading, play-position seeding), commit `8922c25604` (ancestor of HEAD, merge-base EXIT=0).
- Gates: `feature_check.py` EXIT=0, all 8 PASS (`gates-1.log`), run after the test change and before commit.

## Other findings

None.

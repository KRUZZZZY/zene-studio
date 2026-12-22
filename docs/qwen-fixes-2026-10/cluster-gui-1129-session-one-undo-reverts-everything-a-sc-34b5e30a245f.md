FALSE-POSITIVE

# cluster-gui-1129-session-one-undo-reverts-everything-a-sc-34b5e30a245f

Finding: "The script adds Pattern Editor rows, not arrangement tracks", filed at
`src/core/ScriptBindings.cpp:920` (`LuaPatternStore::addInstrumentTrack()`). The sweep ran
`fixtures/lua/add-two-tracks.lua`, saw the Song Editor track list stay at five tracks, and read that as
"one undo reverts everything a script run changed" failing.

Verdict: the product does what its own contract says, and the control the sweep was testing holds for the
container the fixture writes. The failing step measured the wrong track container: the fixture writes the
Pattern Editor's `PatternStore`, the sweep watched the Song Editor's `Song`. No product change, so no
regression test to add: the record below is a live transcript of the real binary plus the code that fixes
the reading.

## Why this is not a product defect (code evidence)

- `src/core/ScriptBindings.cpp:920` — `LuaPatternStore::addInstrumentTrack()` enqueues
  `ScriptCommand::Type::AddInstrumentTrack` and returns the wrapper for the newest **pattern-store** row
  (`engine->trackAt(engine->patternTrackCount() - 1)`).
- `src/core/ScriptEngine.cpp:526-528` — that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`: the row is created in the
  `PatternStore`, never in the `Song`.
- `include/PatternStore.h:60-62` — the class's own contract: "Do not confuse tracks and clips in the
  PatternStore with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."
  `class LMMS_EXPORT PatternStore : public TrackContainer` is at `include/PatternStore.h:64`.
- `docs/LUA-API-SURFACE.md:130` lists the binding as `class PatternStore: addInstrumentTrack` (the
  `zene: patternStore` object at `docs/LUA-API-SURFACE.md:178`), not on `Song`; `docs/specs/SPEC-lua-api-v0.md:48`
  defines that wrapper as `PatternStore | include/PatternStore.h:64`.
- The Song Editor path exists separately and is what the sweep's expectation needs:
  `src/core/ScriptBindings.cpp:431` binds `Song.addPattern` (`LuaSong::addPattern`,
  `src/core/ScriptBindings.cpp:980`), and `zene.command('track.add', ...)` creates a Song track and records
  ONE action step for it (`src/core/ControlCommandsArrangement.cpp:222-236`).
- Existing tests already pin the current meaning: `tests/src/core/ScriptBindingsTest.cpp:327` adds with
  `store.addInstrumentTrack()` and then reads `engine->trackAt(0)` (pattern-store track 0);
  `tests/src/core/ScriptBindingsTest.cpp:408-428` checks `store.track(0)` / `store.track(99)`.

The "one undo reverts everything a script run changed" half is product-specified and implemented:

- `src/core/ControlCommandsScript.cpp:452-454` (`script.run` description): "the project is captured whole
  before the script runs ... and everything the script changed is ONE undo step: control.undo restores the
  exact pre-script project and control.redo reapplies the run's result."
- `src/core/SessionCheckpoint.cpp:212` (`takeSessionCheckpoint`) captures the project before the run;
  `src/core/SessionCheckpoint.cpp:269` (`finishScriptCheckpoint`) drops the run's finer steps and pushes one
  restore step (`src/core/SessionCheckpoint.cpp:306`).
- `src/core/SongUndoSnapshot.cpp:66-83` builds that snapshot from the **whole save document**
  (`buildProjectDocument`), and the pattern store is part of that document:
  `src/tracks/PatternTrack.cpp:193` (`Engine::patternStore()->saveState(doc, _this)`), so a pattern-store row
  is inside the checkpoint too.
- `tests/src/core/SessionCheckpointTest.cpp:245` (`aScriptRunIsOneUndoStepAndRedoReappliesIt`) already locks
  "one run, one step, exact restore, redo reapplies" at the project level.

## Live evidence (real `build/zene`, control socket, this session)

Driver scripts (outside the worktree, in the log folder):
`logs/repro-patternstore-undo.py` and `logs/repro-trackadd-undo.py`. Both use the repo's shared harness
`tests/control_socket_harness.py` and the sweep's own fixture
`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-56/fixtures/lua/add-two-tracks.lua`.

### 1. The fixture writes Pattern Editor rows; the arrangement is untouched

`logs/repro-8.log` (EXIT=0):

```
script.run -> {"ok": true, "result": {..., "changed_project": true, ...
              "log": ["add-two-tracks.lua added 2 tracks"], ...}}
script.run -> {"ok": true, "result": {..., "log": ["patternStore.trackCount=3 | row[0]=Kicker | row[1]=Script Track A | row[2]=Script Track B"], ...}}
ARRANGEMENT BEFORE:  ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER THE RUN: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
```

The rows land (`trackCount` 1 -> 3, both names), the Song Editor list does not move - exactly what
`ScriptEngine.cpp:527` and `PatternStore.h:60-62` say must happen, and exactly what the sweep read as a
failure.

### 2. One undo takes both rows off; one redo puts them back as one step

`logs/repro-6.log` (EXIT=0) - undo, then the project is saved and the file itself is read, so no second
`script.run` sits between the undo and the observation:

```
control.undo -> {"ok": true, "result": {"can_redo": true, "can_undo": false, "mechanism": "lmms::ProjectJournal",
                "undone": true, "undone_command": "script.run", "undone_commands": 1}}
SAVED FILE AFTER ONE UNDO holds 'Script Track A': False
control.redo -> {"ok": true, "result": {"can_redo": false, "can_undo": true, "redone": true}}
SAVED FILE AFTER REDO holds 'Script Track A': True
ARRANGEMENT BEFORE:  ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER THE RUN: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
=== PASS ===
```

`logs/repro-8.log` (EXIT=0) shows the same one step with the read *after* undo+redo:
`ROWS AFTER UNDO+REDO: ['patternStore.trackCount=3 | row[0]=Kicker | row[1]=Script Track A | row[2]=Script Track B']`
after `control.undo`/`control.redo` both returned `ok`.

### 3. The arrangement path the sweep expected also works, in one undo step

`logs/repro-9.log` (EXIT=0) runs `zene.command('track.add', {type='instrument', name='Script Track A'})`
twice instead:

```
ARRANGEMENT BEFORE:  ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER THE RUN: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'Script Track A', 'Script Track B']
control.undo -> {"ok": true, "result": {..., "undone": true, "undone_command": "script.run", "undone_commands": 1}}
ARRANGEMENT AFTER ONE UNDO: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
control.redo -> {"ok": true, "result": {..., "redone": true}}
ARRANGEMENT AFTER REDO: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'Script Track A', 'Script Track B']
=== PASS ===
```

So the sweep's expected outcome is reachable - through the arrangement command, not through
`patternStore:addInstrumentTrack`.

## Commands and exit codes

```
cd <worktree>/tests && PYTHONPATH=<worktree>/tests timeout 280 python3 <logs>/repro-patternstore-undo.py \
  <worktree>/build/zene <sweep>/fixtures/lua/add-two-tracks.lua save \
  > <logs>/repro-6.log 2>&1; echo EXIT=$?      # EXIT=0
cd <worktree>/tests && PYTHONPATH=<worktree>/tests timeout 280 python3 <logs>/repro-patternstore-undo.py \
  <worktree>/build/zene <sweep>/fixtures/lua/add-two-tracks.lua straight \
  > <logs>/repro-8.log 2>&1; echo EXIT=$?      # EXIT=0
cd <worktree>/tests && PYTHONPATH=<worktree>/tests timeout 280 python3 <logs>/repro-trackadd-undo.py \
  <worktree>/build/zene > <logs>/repro-9.log 2>&1; echo EXIT=$?   # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
  > <logs>/feature-check-1.log 2>&1; echo EXIT=$? # EXIT=0 (RESULT: PASS, 0 changed files)
```

`<worktree>` =
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1129-session-one-undo-reverts-everything-a-sc-34b5e30a245f`,
`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-one-undo-reverts-everything-a-sc-34b5e30a245f.r1/logs`,
`<sweep>` = `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-56`.

Not run: unit tests and a product build. Nothing under `src/`, `include/` or `plugins/` changed, so there
was no build to make and no regression test to add (the only "fix" is in the sweep's own fixture and
expectation, which live outside this repository).

## What the sweep fixture should do (not a product change)

- To test the arrangement track list: `zene.command('track.add', {type = 'instrument', name = 'Script Track A'})`
  (proven in `logs/repro-9.log`), or keep the fixture and assert on the Pattern Editor rows
  (`patternStore:trackCount()` / `patternStore:track(i):name()`, proven in `logs/repro-6.log`).
- Either way the observation after Ctrl+Z / Ctrl+Shift+Z must use the same container the fixture wrote.

## Other findings

- `control.undo` refuses to undo anything older than the newest recorded command: a read-only `script.run`
  after a real change makes the next `control.undo` fail with the typed `irreversible` error
  (`logs/repro-3.log`, EXIT=1). That is the documented contract, not a defect
  (`src/core/ControlCommandsControl.cpp:519-527`), but the sweep's step should not insert a script run
  between the change and the Ctrl+Z, and a GUI user pressing Ctrl+Z is unaffected because the keyboard path
  unwinds `ProjectJournal` directly.
- `docs/specs/AGENT-SURFACE-INVENTORY.md:127` describes this binding as "Add an instrument track
  (headless)". It is accurate only in the Pattern Editor sense; the row could say "add a Pattern Editor
  instrument row", which is likely where the sweep's expectation came from. Left unchanged (documentation
  outside this finding's scope).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   No product change and no regression test: the verdict is FALSE-POSITIVE, and the check accepts a
   claim-only closure for exactly that case. The proof here is executable but not a unit test: the real
   `build/zene` binary driven over `--control-socket` by `logs/repro-patternstore-undo.py` (EXIT=0,
   `logs/repro-6.log` and `logs/repro-8.log`) and `logs/repro-trackadd-undo.py` (EXIT=0,
   `logs/repro-9.log`). Those scripts fail (exit 1) if the fixture's rows do not land, if one undo leaves
   them in the saved project, or if one redo does not bring them back.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."**
   The drivers take no timestamps and inject no delays. Ordering comes from the harness's bounded
   readiness ping (`control_socket_harness.wait_ready`) and from request/response ordering on one socket;
   every assertion is on text returned by the engine (track names, `undone_commands`, a saved project file).
   The repo's separate unit-level lock on the same contract,
   `tests/src/core/SessionCheckpointTest.cpp:245`, drives the registry directly and uses no timing either.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   Nothing was changed, so there is no caller to keep consistent. The two entries into the same behaviour
   were both exercised: the PatternStore binding (`ScriptBindings.cpp:920` ->
   `ScriptEngine.cpp:526-528`) and the arrangement command `track.add`
   (`ControlCommandsArrangement.cpp:222-236`, `logs/repro-9.log`), plus the script-side convenience
   `song:addPattern()` (`ScriptBindings.cpp:431`, `ScriptBindings.cpp:980`,
   `ScriptCommand::Type::AddPatternTrack` -> `Song::addPatternTrack`, `ScriptEngine.cpp:522-524`), which the
   existing `tests/src/core/ScriptBindingsTest.cpp` cases cover.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers."**
   No product file changed (`feature_check.py`: "0 changed files", RESULT: PASS, EXIT=0), so no project
   loading, save format, limit or command surface moved. The saved projects in `logs/repro-6.log` show the
   pre/post states round-trip through `project.save` unchanged apart from the fixture's own two rows.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."**
   `include/PatternStore.h:60-62` (PatternStore rows are not Song Editor tracks) and
   `src/core/ScriptEngine.cpp:526-528` (the binding's command creates the row in
   `Engine::patternStore()`), with `docs/LUA-API-SURFACE.md:130` and
   `docs/specs/SPEC-lua-api-v0.md:48` naming the wrapper after `include/PatternStore.h:64`; the one-undo
   contract is `src/core/ControlCommandsScript.cpp:452-454` implemented at
   `src/core/SessionCheckpoint.cpp:269-306` over `src/core/SongUndoSnapshot.cpp:66-83`, and proven live in
   `logs/repro-6.log` / `logs/repro-8.log` (both EXIT=0).

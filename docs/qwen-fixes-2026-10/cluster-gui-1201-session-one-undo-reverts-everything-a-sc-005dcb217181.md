FALSE-POSITIVE

# Cluster gui-1201-session-one-undo-reverts-everything-a-sc: "The fixture adds Pattern Editor rows, not Arrangement tracks"

Finding: `src/core/ScriptBindings.cpp:920`, the control *One undo reverts everything a script run changed*
(`docs/050-features/Q050-044.md`). The sweep ran `{FIXTURES}/lua/add-two-tracks.lua`, watched the Song
Editor's track list, and recorded "neither expected track appeared; the original four tracks remained".

## Verdict

Not a product defect, and the control's own assertion holds for the container the fixture writes.
`add-two-tracks.lua` calls `zene.song():patternStore():addInstrumentTrack()` twice. That binding is
specified to add a row to the Pattern Editor's `PatternStore`, which is not the Song Editor's track list;
the sweep measured the other container. On this branch the real binary shows the rows landing, one undo
taking both off as one step and one redo bringing them back, while the arrangement list stays at four
tracks. The track count the step wanted to see move is not the count that fixture can move.

This is the third arrival of the same reading (previous verdicts on this branch:
`docs/qwen-fixes-2026-10/cluster-gui-1129-session-one-undo-reverts-everything-a-sc-34b5e30a245f.md`
and `docs/qwen-fixes-2026-10/cluster-gui-1129-session-b-undo-after-run-script-b24-34b5e30a245f.md`). The
evidence below is this session's, on this worktree's build.

## Code evidence (file:line, read this session)

- Fixture (outside the repository):
  `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-57/fixtures/lua/add-two-tracks.lua`
  is `local patterns = zene.song():patternStore()` then `:addInstrumentTrack()`, `a:setName("Script Track A")`,
  a second `:addInstrumentTrack()`, `b:setName("Script Track B")`. Its own header calls them instrument
  tracks; it never asks for a Song track.
- `src/core/ScriptBindings.cpp:920-928` — `LuaPatternStore::addInstrumentTrack()` queues
  `ScriptCommand::Type::AddInstrumentTrack` and returns the wrapper for the newest **pattern-store** row
  (`engine->trackAt(engine->patternTrackCount() - 1)`).
- `src/core/ScriptEngine.cpp:526-528` — that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`; the row is created in the
  `PatternStore`, never in the `Song`. Readback is the same container:
  `ScriptEngine.cpp:850-858` (`patternTrackCount()` / `trackAt()` index `Engine::patternStore()->tracks()`).
- `include/PatternStore.h:60-62` — the class's own contract: "Do not confuse tracks and clips in the
  PatternStore with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."
  (`class PatternStore : public TrackContainer` at `include/PatternStore.h:64`.)
- `docs/LUA-API-SURFACE.md:130` lists the binding as `class PatternStore: addInstrumentTrack` (the
  `zene: patternStore` object at `docs/LUA-API-SURFACE.md:178`), not on `Song`. The command's own
  declaration says the same: `include/ScriptEngine.h:162` — `AddInstrumentTrack, //!< create an instrument
  row in the pattern store`.
- `tests/src/core/ScriptBindingsTest.cpp:322-331` already pins that meaning: `store.addInstrumentTrack()`
  then `engine->trackAt(0)`, i.e. pattern-store row 0.

The "one undo reverts everything" half the control names is product-specified, implemented, and does
cover the pattern store:

- `src/core/ControlCommandsScript.cpp:451-454` — `script.run` description: "the project is captured whole
  before the script runs ... and everything the script changed is ONE undo step: control.undo restores the
  exact pre-script project and control.redo reapplies the run's result."
- `src/core/SessionCheckpoint.cpp:301` (`finishScriptCheckpoint`) drops the run's finer steps and pushes
  the one restore step; the snapshot is the whole save document (`src/core/SongUndoSnapshot.cpp:66`), and
  the pattern store is inside that document: `src/tracks/PatternTrack.cpp:193`
  (`Engine::patternStore()->saveState(doc, _this)`).
- Ctrl+Z is that same journal call, so the sweep's key press and the socket path unwind the same step:
  `src/gui/MainWindow.cpp:1682-1685` (`void MainWindow::undo() { Engine::projectJournal()->undo(); }`),
  and the action is built at `src/gui/MainWindow.cpp:398-405`.

## Live evidence (this session, real `build/zene`, control socket)

Drivers are in the log folder (`repro-patternstore-undo.py`, sha256
`fae159918e4b6d89f82551c930d71cb21385c8f58ae54f0c43f180c1842403d3`; `repro-trackadd-undo.py`, sha256
`1a040bc052dd3521789135b7870c113e15611aa1aeaf366481da02076e88d6c9`); both use the repository's shared
harness `tests/control_socket_harness.py`, which starts the real binary with `--control-socket` under
`QT_QPA_PLATFORM=offscreen`.

### 1. The fixture's two rows land in the PatternStore; the arrangement does not move (`logs/repro-2.log`, EXIT=0)

```
PATTERNSTORE ROWS BEFORE: ['patternStore.trackCount=1 | row[0]=Kicker']
ARRANGEMENT BEFORE:       ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
script.run -> {"ok": true, "result": {..., "changed_project": true, ...,
              "log": ["add-two-tracks.lua added 2 tracks"], ...}}
ARRANGEMENT AFTER:        ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
```

`track.list` reported `count: 4` before and after the run, with the same four names.

### 2. One undo takes both rows off, one redo puts them back, as ONE step (`logs/repro-2.log`, EXIT=0)

```
control.undo -> {"ok": true, "result": {"can_redo": true, "can_undo": false,
                "mechanism": "lmms::ProjectJournal", "undone": true,
                "undone_command": "script.run", "undone_commands": 1}}
SAVED PROJECT AFTER ONE UNDO holds 'Script Track A': False 'Script Track B': False
control.redo -> {"ok": true, "result": {"can_redo": false, "can_undo": true, "redone": true}}
SAVED PROJECT AFTER REDO holds 'Script Track A': True 'Script Track B': True
PATTERNSTORE ROWS AFTER UNDO+REDO: ['patternStore.trackCount=3 | row[0]=Kicker | row[1]=Script Track A | row[2]=Script Track B']
```

The after-undo state is read from the project file `project.save` wrote (16139 bytes) and the after-redo
state from the next save (22682 bytes), not from a probe script, because a read-only `script.run` between
the change and the undo itself becomes the newest command and the surface then refuses to undo it.

### 3. The arrangement outcome the step expected is reachable, in one undo step (`logs/repro-3.log`, EXIT=0)

Same intent through the registered command the arrangement uses, in ONE `script.run`:
`zene.command('track.add', {type = 'instrument', name = 'Script Track A'})` twice.

```
ARRANGEMENT BEFORE:            ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER THE RUN:     [..., 'Script Track A', 'Script Track B']
control.undo -> {"ok": true, "result": {..., "undone_command": "script.run", "undone_commands": 1}}
ARRANGEMENT AFTER ONE UNDO:    ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
control.redo -> {"ok": true, "result": {..., "redone": true}}
ARRANGEMENT AFTER REDO:        [..., 'Script Track A', 'Script Track B']
```

So the control's expected text ("after one undo the added tracks are gone, redo brings them back as one
step") is satisfied - through `track.add`, not through `patternStore:addInstrumentTrack`, which is a
Pattern Editor row by contract.

### First attempt, kept for the record (`logs/repro-1.log`, EXIT=1)

The first version of driver 1 probed the rows with a read-only `script.run` *between* the fixture run and
`control.undo`. That probe is a command of its own and left the project unchanged, so the undo answered
`{"error": {"kind": "irreversible", ... "cannot undo 'script.run' ... [none: the script left the project
exactly as it was, so there is nothing to undo]"}}`. That is the documented contract for a command with
no recorded change, not a defect; the driver was reordered (probe first, then the run, then the undo with
nothing in between, probe last) and then passed. It is the same trap the previous cluster logged under
"Other findings".

## Commands and EXIT codes

```
W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-one-undo-reverts-everything-a-sc-005dcb217181
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-one-undo-reverts-everything-a-sc-005dcb217181.r1/logs
S=/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-57

cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-patternstore-undo.py $W/build/zene \
  $S/fixtures/lua/add-two-tracks.lua > $L/repro-1.log 2>&1; echo EXIT=$?     # EXIT=1 (first attempt, see above)
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-patternstore-undo.py $W/build/zene \
  $S/fixtures/lua/add-two-tracks.lua > $L/repro-2.log 2>&1; echo EXIT=$?     # EXIT=0
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-trackadd-undo.py $W/build/zene \
  > $L/repro-3.log 2>&1; echo EXIT=$?                                        # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-1.log 2>&1; echo EXIT=$?                                # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W \
  gui-1201-session-one-undo-reverts-everything-a-sc-005dcb217181 > $L/submit-check-1.log 2>&1; echo EXIT=$?
                                                                              # EXIT=1: two FAILs, nothing committed yet
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W \
  gui-1201-session-one-undo-reverts-everything-a-sc-005dcb217181 > $L/submit-check-3.log 2>&1; echo EXIT=$?
                                                                              # EXIT=0: every item PASS, "RESULT: PASS - submit"
```

`feature-check-2.log` is the same gate re-run on the committed tree (EXIT=0, `RESULT: PASS`); the
`feature-check-1.log` numbers below are from the run before the report existed.

`feature-check-1.log` (EXIT=0): `0 changed files`, and PASS on fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your
files"), file-length ("no new item in your files"); `RESULT: PASS`.

No product file changed, so no build was needed for this verdict; the binary used is the worktree's
already-built `build/zene` at the branch's own commit.

## What the sweep fixture should do (outside this repository)

- To move what the step watched, write the two tracks the arrangement way:
  `zene.command('track.add', {type = 'instrument', name = 'Script Track A'})` (proven in
  `logs/repro-3.log`).
- Or keep the fixture and assert on the Pattern Editor rows: `patternStore:trackCount()` and
  `patternStore:track(i):name()` (proven in `logs/repro-2.log`). Either way, the observation after
  Ctrl+Z / Ctrl+Shift+Z must use the container the fixture wrote.

`docs/specs/AGENT-SURFACE-INVENTORY.md:127` calls this binding "Add an instrument track (headless)", which
reads as an arrangement track and is probably where the expectation came from. It is documentation
outside this finding's scope and was left unchanged.

## Self-check

Verdict: FALSE-POSITIVE, no product change. Each ASK item from `submit_check.py`, answered with this
session's evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** No
   product change and no regression test: this is a claim-only closure, which the check accepts for
   FALSE-POSITIVE. The executable evidence is the pair of drivers in the log folder; each exits 1 when its
   observation does not hold (rows not landing, one undo leaving them in the saved project, one redo not
   restoring them, the arrangement path not adding or not unwinding in one step). Both passed:
   `logs/repro-2.log` EXIT=0, `logs/repro-3.log` EXIT=0. `logs/repro-1.log` EXIT=1 on the first attempt
   and shows the drivers do fail on a wrong observation.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
   it uses)."** The drivers take no timestamps and inject no delays. Ordering comes from the harness's
   bounded readiness poll (`wait_ready` polls `control.ping` until `engine_ready`) and from
   request/response ordering on one socket; every assertion is on text the engine returned (track names,
   `undone_commands`, the undo reply) or on the saved project file the engine wrote.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** Nothing was changed, so there is no caller to keep consistent. The two entries
   into the same behaviour were both exercised: the PatternStore binding (`src/core/ScriptBindings.cpp:920`
   -> `src/core/ScriptEngine.cpp:526-528`, `logs/repro-2.log`) and the arrangement command `track.add`
   (`logs/repro-3.log`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers."** No product file changed (`feature-check-1.log`: `0 changed files`),
   so no save format, load path, limit or command surface moved. The two saved projects in
   `logs/repro-2.log` (16139 and 22682 bytes) are the same session saved before and after the redo.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** `include/PatternStore.h:60-62` (PatternStore rows are not Song Editor tracks),
   `src/core/ScriptEngine.cpp:526-528` (the binding's command creates the row in
   `Engine::patternStore()`), `docs/LUA-API-SURFACE.md:130` (the binding is on `PatternStore`), and
   `src/core/ControlCommandsScript.cpp:451-454` (everything a script changed is ONE undo step, proven in
   `logs/repro-2.log`). The Artifact manifest also names `src/core/ScriptBindings.cpp:920`.

Also checked (not asked, but part of the brief): no command was added, so the ControlCommandsSnapshot
canary is untouched; nothing runs on the audio thread; `feature_check.py` EXIT=0 with the table quoted
above; the only changed file is this report, which needs no source registration.

**Not verified.** The Pattern Editor's on-screen rows were not photographed (no `src/gui` change, so no
GUI harness run was required); the sweep's own driver was not re-run because its fixtures and expectations
live outside this repository. The pattern-store rows are shown through the Lua API and the saved project,
not through a screenshot.

## Other findings

- A read-only `script.run` inserted between a change and Ctrl+Z makes the *command* path refuse to undo
  (`logs/repro-1.log`, `kind: "irreversible"`, "the script left the project exactly as it was"). That is
  the documented contract, but it means any sweep step that probes with a script before pressing Ctrl+Z
  measures nothing. A GUI user pressing Ctrl+Z is not affected: `MainWindow::undo()`
  (`src/gui/MainWindow.cpp:1682-1685`) calls the journal directly.
- Both live runs print `JO-ID 8411042 already in use by automatablemodel:Env pre-delay!` (and `Env
  decay!`) while loading the start-up project. Not investigated; it did not affect any observation here.

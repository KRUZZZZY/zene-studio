FALSE-POSITIVE

# Cluster gui-1202-session-one-undo-reverts-everything-a-sc: "The script added PatternStore rows, not Arranger tracks"

Finding: `src/core/ScriptEngine.cpp:527` (`Track::create(Track::Type::Instrument, Engine::patternStore())`),
control *One undo reverts everything a script run changed* in view session. The sweep ran
`{FIXTURES}/lua/add-two-tracks.lua`, saw neither "Script Track A" nor "Script Track B" in the Arranger,
and recorded "the read-only track list reported four tracks after the run".

## Verdict

Not a product defect. The fixture the step runs asks the **Pattern Editor** for its rows, so the rows land
in the `PatternStore` and the Arrangement - by contract - never gains them. On the surface the fixture
itself writes, one undo does revert everything the run changed and one redo reapplies it as ONE step
(live evidence below). The step watched a container its fixture cannot move.

The two halves have to be kept apart:

- **"The script added PatternStore rows, not Arranger tracks"** - true, and intended: the fixture's own
  source is `zene.song():patternStore():addInstrumentTrack()`. `include/PatternStore.h:60-62` says the
  PatternStore's rows are not Song Editor tracks, and `docs/LUA-API-SURFACE.md:130` publishes this binding
  on `PatternStore`, not on `Song`.
- **"One undo reverts everything a script run changed"** - holds, and holds for those rows: the run is a
  whole-project checkpoint, and one `control.undo` took both rows off the saved project
  (`undone: true, undone_command: "script.run", undone_commands: 1`), one `control.redo` put both back.

So the recorded failure is a measurement of the wrong container, not an undo defect. The outcome the
step's own words ask for is reachable without a product change: `zene.command('track.add', ...)` in the
same one-run/one-undo shape was driven live and produced exactly the expected track list
(`logs/repro-7.log`, scenario `arrangement`).

Previous closures of the same reading on this branch, whose conclusions this session re-derived from the
running binary rather than trusting: `docs/qwen-fixes-2026-10/cluster-gui-1129-session-one-undo-reverts-everything-a-sc-34b5e30a245f.md`,
`docs/qwen-fixes-2026-10/cluster-gui-1129-session-b-undo-after-run-script-b24-34b5e30a245f.md`,
`cluster-gui-1201-session-one-undo-reverts-everything-a-sc-005dcb217181.md`,
`cluster-gui-1201-session-one-undo-reverts-everything-a-sc-e7d694fc07a6.md`.

## Code evidence (file:line, read this session)

- The fixture (outside the repository):
  `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60/fixtures/lua/add-two-tracks.lua`
  is `local patterns = zene.song():patternStore()`, then `a = patterns:addInstrumentTrack()`,
  `a:setName("Script Track A")`, `b = patterns:addInstrumentTrack()`, `b:setName("Script Track B")`. Its
  header says "adds two instrument tracks"; it never asks the `Song` for a track.
- `src/core/ScriptBindings.cpp:920-927` - `LuaPatternStore::addInstrumentTrack()` queues
  `ScriptCommand::Type::AddInstrumentTrack` and returns the wrapper for the newest **pattern-store** row
  (`engine->trackAt(engine->patternTrackCount() - 1)`). It is registered on the PatternStore wrapper at
  `src/core/ScriptBindings.cpp:423`.
- `src/core/ScriptEngine.cpp:526-528` - that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`: the row is created in the
  `PatternStore`, never in the `Song`. The command's own declaration says so:
  `include/ScriptEngine.h:162` - `AddInstrumentTrack, //!< create an instrument row in the pattern store`.
- `include/PatternStore.h:60-62` - the class contract: "Do not confuse tracks and clips in the PatternStore
  with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."
  (`class LMMS_EXPORT PatternStore : public TrackContainer` at `include/PatternStore.h:64`).
- `docs/LUA-API-SURFACE.md:130` lists the binding as `class PatternStore: addInstrumentTrack` (the
  `zene: patternStore` object at `docs/LUA-API-SURFACE.md:178`), not on `Song`.
- `tests/src/core/ScriptBindingsTest.cpp:322-331` already pins that meaning: `LuaPatternStore store;` then
  `store.addInstrumentTrack()` and `engine->trackAt(0)` - pattern-store row 0.
- The GUI path in the finding is the same command: `src/gui/MainWindow.cpp:381-382` (menu action
  `Run &Script...` -> `MainWindow::runScript`) and `src/gui/MainWindow.cpp:1096-1110`, which invokes
  `ControlRegistry::instance()->invoke("script.run", {{"path", path}})`.
- Ctrl+Z is the same journal call my driver makes: `src/gui/MainWindow.cpp:1738-1741`
  (`void MainWindow::undo() { Engine::projectJournal()->undo(); }`).

The one-undo half is specified and implemented, and it covers the pattern store:

- `src/core/ControlCommandsScript.cpp:446-454` - `script.run` description: "the project is captured whole
  before the script runs ... and everything the script changed is ONE undo step: control.undo restores the
  exact pre-script project and control.redo reapplies the run's result."
- `src/core/ControlCommandsScript.cpp:308` takes the checkpoint; `src/core/SessionCheckpoint.cpp:301`
  (`finishScriptCheckpoint`) drops the run's finer steps and pushes the one restore step. The snapshot is
  the whole save document (`src/core/SongUndoSnapshot.cpp`), and the pattern store is part of that document
  (`src/tracks/PatternTrack.cpp:193`, `Engine::patternStore()->saveState(doc, _this)`).
- `tests/src/core/SessionCheckpointTest.cpp:245` (`aScriptRunIsOneUndoStepAndRedoReappliesIt`) already locks
  "one run, one step, exact restore, redo reapplies" against a whole-project comparison.

## Live evidence (this session, this worktree's `build/zene`, control socket)

Driver: `logs/repro-patternstore-undo.py` (sha256
`6938057c193658cb352d40d27909c8d8ce7ee1501dea93b858ffa75b7eac1f58`), built on the repository's shared
harness `tests/control_socket_harness.py`, which starts the real binary with `--control-socket` under
`QT_QPA_PLATFORM=offscreen`. One scenario per fresh instance; a save of the base project happens BEFORE
the run so no step of mine sits on top of the run's own undo step. Every observation is parsed from the
`.mmp` document the engine itself wrote, or is a field of the engine's own reply.

`logs/repro-7.log` (EXIT=0):

```
after-run: ARRANGEMENT BEFORE: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
after-run: PATTERN STORE BEFORE: ['Kicker']
after-run: script.run -> {... 'changed_project': True, 'log': ['add-two-tracks.lua added 2 tracks'], 'ran': True}
after-run: ARRANGEMENT AFTER: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
after-run: PATTERN STORE AFTER: ['Kicker', 'Script Track A', 'Script Track B']
after-run: FIXTURE ROWS: [('Script Track A', 'trackcontainer < patterntrack < track < trackcontainer < song < zene-project'),
                           ('Script Track B', 'trackcontainer < patterntrack < track < trackcontainer < song < zene-project')]
undo: control.undo -> {'undone': True, 'undone_command': 'script.run', 'undone_commands': 1,
                       'mechanism': 'lmms::ProjectJournal', 'can_redo': True}
undo: PATTERN STORE AFTER ONE UNDO: ['Kicker']
redo: control.redo -> {'redone': True, 'can_undo': True, 'can_redo': False}
redo: PATTERN STORE AFTER ONE REDO: ['Kicker', 'Script Track A', 'Script Track B']
arrangement: ARRANGEMENT AFTER: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'Script Track A', 'Script Track B']
arrangement: control.undo -> {'undone': True, 'undone_command': 'script.run', 'undone_commands': 1}
arrangement: ARRANGEMENT AFTER ONE UNDO: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
arrangement: ARRANGEMENT AFTER ONE REDO: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'Script Track A', 'Script Track B']
```

All 21 checks in that log report `ok`, ending `=== PASS ===`. Note the two facts the finding conflates:
the fixture's rows are owned by the `patterntrack` (the Pattern Editor's store, saved inside the song's
`Pattern 0` track), and the Arrangement stays at its four tracks - the same "four tracks" the sweep
reported. The `arrangement:` scenarios run `zene.command('track.add', {type='instrument', name=...})`
twice in ONE `script.run`: the Arrangement gains both names, one undo takes both off, one redo brings both
back - so the expected end state is reachable today through the command the Arrangement itself uses.

`logs/repro-3.log` (EXIT=1) is kept for the record: that first attempt saved the project *between* the run
and `control.undo`, and the undo then answered `irreversible: cannot undo 'project.save'` - the documented
refusal to skip the newest recorded step, not a product defect (see Other findings).

## Commands and EXIT codes

```
W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-one-undo-reverts-everything-a-sc-4a2f1a27cf19
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-one-undo-reverts-everything-a-sc-4a2f1a27cf19.r1/logs
S=/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-60

cd $W/tests && ZENE_REPRO_FIXTURE=$S/fixtures/lua/add-two-tracks.lua PYTHONPATH=$W/tests timeout 280 \
  python3 -u $L/repro-patternstore-undo.py $W/build/zene > $L/repro-3.log 2>&1; echo EXIT=$?
                                                                        # EXIT=1, first attempt (save between run and undo)
cd $W/tests && ZENE_REPRO_FIXTURE=$S/fixtures/lua/add-two-tracks.lua PYTHONPATH=$W/tests timeout 280 \
  python3 -u $L/repro-patternstore-undo.py $W/build/zene > $L/repro-7.log 2>&1; echo EXIT=$?
                                                                        # EXIT=0, every check ok, "=== PASS ==="
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-1.log 2>&1; echo EXIT=$?                           # EXIT=0, "RESULT: PASS" (0 changed files)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-2.log 2>&1; echo EXIT=$?                           # EXIT=0, "RESULT: PASS" (1 changed file: this report)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W \
  gui-1202-session-one-undo-reverts-everything-a-sc-4a2f1a27cf19 > $L/submit-check-1.log 2>&1; echo EXIT=$?
                                                                        # EXIT=0, "RESULT: PASS - submit"
```

`submit-check-1.log` (EXIT=0), run with the verdict committed as `b081ebf94b` and the tree clean:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1202-session-one-undo-reverts-everything-a-sc-4a2f1a27cf19.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

`feature-check-1.log` (EXIT=0), `0 changed files`, and `feature-check-2.log` (EXIT=0) re-run with this
report committed, `1 changed files`, base `30e677844`:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

No product file changed, so there was nothing to build and no regression test to add: the binary is this
worktree's already-built `build/zene` at the branch's own commit (`30e677844`), and `git status` was clean
when it was driven. `feature-check-2.log` is the same gate with the report as the branch's only changed
file, so the registration gates are green on the state a reviewer receives.

## What the sweep fixture should do (outside this repository)

- To move what the step watched, write the two tracks the arrangement way:
  `zene.command('track.add', {type = 'instrument', name = 'Script Track A'})` (proven live in
  `logs/repro-7.log`, scenario `arrangement`).
- Or keep the fixture and assert on the Pattern Editor rows (`patternStore:trackCount()` /
  `patternStore:track(i):name()`). Either way the observation after Ctrl+Z / Ctrl+Shift+Z must read the
  container the fixture wrote.

`docs/specs/AGENT-SURFACE-INVENTORY.md:127` lists the row as "Add an instrument track (headless)" while
naming `lmms.patternStore():addInstrumentTrack()` in the same row; the phrase alone can be read as an
arrangement track, which is the most likely origin of the expectation. Documentation outside this finding's
scope, left unchanged.

## Self-check

Verdict FALSE-POSITIVE, no product change. Each ASK item from `submit_check.py`, answered with this
session's evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There
   is no product change and no regression test: this is a claim-only closure, which the check accepts for
   FALSE-POSITIVE. The executable evidence is `logs/repro-patternstore-undo.py`, whose checks exit 1 when
   an observation does not hold (rows not landing under `patterntrack`, one undo not restoring the base
   rows, one redo not restoring them, the arrangement path not unwinding in one step). It exited 1 on its
   first attempt (`logs/repro-3.log`) and 0 on the corrected ordering (`logs/repro-7.log`), so it is not a
   driver that passes regardless.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The driver takes no timestamps
   and injects no delays. Ordering is the socket's own request/response order plus the harness's bounded
   readiness poll (`wait_ready` polls `control.ping` until `engine_ready`); every assertion reads a field
   of an engine reply or parses the `.mmp` document the engine wrote.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** Nothing was changed, so there is no caller to keep consistent. Both entries into
   this behaviour were exercised: the PatternStore binding (`src/core/ScriptBindings.cpp:920` ->
   `src/core/ScriptEngine.cpp:526-528`, `logs/repro-7.log` scenarios `after-run`/`undo`/`redo`) and the
   arrangement command `track.add` (`logs/repro-7.log` scenario `arrangement`). Its sibling
   `LuaPatternStore::addPattern()` (`src/core/ScriptBindings.cpp:935`) uses the same `AddInstrumentTrack`
   command plus `AddPatternTrack` and is covered by the same checkpoint; its readback
   (`ScriptEngine::patternTrackCount()` / `trackAt()`) is unchanged by anything here.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers."** No product file changed (`feature-check-1.log`: `0 changed files`,
   EXIT=0), so no save format, load path, limit or command surface moved. The saved documents in the log
   are the start-up project before the run and the same project restored by the undo; they round-trip
   through `project.save` unchanged apart from the fixture's own two rows.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** `include/PatternStore.h:60-62` (PatternStore rows are not Song Editor tracks),
   `src/core/ScriptEngine.cpp:526-528` and `include/ScriptEngine.h:162` (the binding's command creates the
   row in `Engine::patternStore()`), `docs/LUA-API-SURFACE.md:130` (the binding is published on
   `PatternStore`), with the one-undo contract at `src/core/ControlCommandsScript.cpp:446-454` implemented
   at `src/core/SessionCheckpoint.cpp:301` and proven live in `logs/repro-7.log` (EXIT=0).

Also checked (not asked, but part of the brief): no command was added, so the ControlCommandsSnapshot
canary is untouched; nothing new runs on the audio thread; `feature_check.py` EXIT=0 with the table above;
the only changed file is this report, which needs no source registration.

**Not verified.** No screenshot of the Pattern Editor's on-screen rows: the change touches no `src/gui`
file, so no GUI harness run was required, and the rows are shown through the engine's own saved document
instead. The sweep's driver was not re-run, because its fixtures and expectations live outside this
repository.

## Other findings

- `project.save` is itself recorded as a journal step, so a `control.undo` issued straight after a save
  refuses with `irreversible: cannot undo 'project.save' (class 'snapshot') ... no revision 0 exists and no
  inverse is offered` (`logs/repro-3.log`, `logs/repro-4.log`). That is the documented "undo only the
  newest recorded command" contract, not this finding, and it is not fixed here - but a sweep step must not
  save (or run a probe script) between the change it wants to undo and the Ctrl+Z.
- The recorded observed text "the read-only track list reported four tracks after the run" matches this
  session's arrangement list exactly (`['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation
  track']`), so that list was the `Song`'s - where the fixture's rows were never going to appear.

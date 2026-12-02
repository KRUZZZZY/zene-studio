FALSE-POSITIVE

# Cluster gui-1201-session-one-undo-reverts-everything-a-sc-e7d694fc07a6

Finding: `src/core/ScriptEngine.cpp:527` — *"The fixture adds Pattern Editor tracks, not Song Editor tracks"*,
the sweep control *One undo reverts everything a script run changed* (`docs/050-features/Q050-044.md`), run
`050/m0-train-58`. The sweep ran `{FIXTURES}/lua/add-two-tracks.lua` through File > Run Script, watched the
Song Editor's track list, and recorded "neither named track appeared; the track count remained four".

## Verdict

Not a product defect. `add-two-tracks.lua` calls `zene.song():patternStore():addInstrumentTrack()`, and that
binding is specified to create a row in the Pattern Editor's `PatternStore` — a different container from the
Song Editor's track list. The container the fixture writes is exactly where its two named rows appear (this
session's screenshot below shows them), and ONE undo removes both while ONE redo restores both; the Song
arrangement list does not move because the fixture never asks for a Song track. The expectation itself is
reachable on this build, in one undo step, through the registered command the arrangement uses
(`zene.command('track.add', …)`) — proven in part B below.

The three findings in the sentence "the owner's expected use says otherwise" are answered by the split:
the *use* (run a script, one undo reverts it, one redo reasserts it) holds; the *probe* (Song Editor track
count) cannot see a `PatternStore` row.

## Code evidence (read this session)

- Fixture, outside the repository and unchanged since `m0-train-57`
  (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/fixtures/lua/add-two-tracks.lua`,
  sha256 `309b56b772f905abee21321f2f250baaeb41018c2b65c3b566901b52bc929984`):
  `local patterns = zene.song():patternStore()` then `patterns:addInstrumentTrack()` /
  `a:setName("Script Track A")` / a second `:addInstrumentTrack()` / `b:setName("Script Track B")`. It
  never names the Song.
- `src/core/ScriptBindings.cpp:920-928` — `LuaPatternStore::addInstrumentTrack()` queues
  `ScriptCommand::Type::AddInstrumentTrack` and returns the wrapper for the newest **pattern-store** row
  (`engine->trackAt(engine->patternTrackCount() - 1)`); the binding is registered on the `PatternStore` class
  (`src/core/ScriptBindings.cpp:418-425`) and reached through `song():patternStore()`
  (`src/core/ScriptBindings.cpp:295`, `:429`).
- `src/core/ScriptEngine.cpp:526-528` (`:527` is the finding's line) — that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`.
- `include/ScriptEngine.h:162` — the command's own declaration: `AddInstrumentTrack, //!< create an
  instrument row in the pattern store`.
- `include/PatternStore.h:60-62` — the class contract: "Do not confuse tracks and clips in the PatternStore
  with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."
- `src/gui/editors/PatternEditor.cpp:53-54` — `PatternEditor::PatternEditor(PatternStore* ps) :
  TrackContainerView(ps)`: that store is the Pattern Editor's model; `src/gui/MainWindow.cpp:697` mounts
  that editor as the shell's `pattern` panel, and `src/gui/ControlCommandsWindow.cpp:66`
  (`{"pattern", "pattern", nullptr, nullptr}`) is the editor id this session's driver opened.
- `docs/LUA-API-SURFACE.md:130` — the surface lists it as `class PatternStore: addInstrumentTrack`, under
  `zene: patternStore` (`docs/LUA-API-SURFACE.md:178`), not on `Song`.
- `tests/src/core/ScriptBindingsTest.cpp:326-331` — an existing test already pins that meaning:
  `store.addInstrumentTrack()` then `engine->trackAt(0)`, i.e. pattern-store row 0.
- File > Run Script is the same command this driver calls: `src/gui/MainWindow.cpp:365` (menu action
  `Run &Script...` → `MainWindow::runScript`) and `src/gui/MainWindow.cpp:1090-1093`, which invokes
  `script.run` with `{"path": …}`. Ctrl+Z is the same journal call as `control.undo`:
  `src/gui/MainWindow.cpp:1721-1724` (`void MainWindow::undo() { Engine::projectJournal()->undo(); }`).
- One undo step is the documented contract and is implemented: `src/core/ControlCommandsScript.cpp:451-454`
  ("everything the script changed is ONE undo step"), `src/core/SessionCheckpoint.cpp:301`
  (`finishScriptCheckpoint`).

## Live evidence (this session, real `build/zene` at this branch's HEAD, control socket)

Driver: `logs/repro-1.py` (sha256 `264b89a171f56faa7fd564632be51046fb077a8cd085225c32cb842c75028516`), run
through the repository harness `tests/control_socket_harness.py` (`QT_QPA_PLATFORM=offscreen`, bounded
readiness poll, one socket). It passes the fixture by `path`, exactly as the menu does.

### Part A — the fixture's rows land in the Pattern Editor, and one undo/redo is one step (`logs/repro-2.log`, EXIT=0)

```
PATTERN PANEL: {'editor': 'pattern', 'panel': 'pattern', 'view': 'arrange', 'visible': True}
PATTERNSTORE ROWS BEFORE: ['patternStore.trackCount=1 | row[0]=Kicker']
ARRANGEMENT BEFORE:       ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
SCRIPT RUN: changed_project=True log=['add-two-tracks.lua added 2 tracks']
ARRANGEMENT AFTER:        ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
UNDO: {'can_redo': True, 'can_undo': False, 'mechanism': 'lmms::ProjectJournal', 'undone': True,
       'undone_command': 'script.run', 'undone_commands': 1}
SAVED PROJECT AFTER ONE UNDO holds A=False B=False
REDO: {'can_redo': False, 'can_undo': True, 'redone': True}
SAVED PROJECT AFTER ONE REDO holds A=True B=True
PATTERNSTORE ROWS AFTER UNDO+REDO: ['patternStore.trackCount=3 | row[0]=Kicker | row[1]=Script Track A | row[2]=Script Track B']
```

The screenshots are the product's own `window.screenshot` of the driven state:

- `logs/a1-after-run-pattern-editor.png` (sha256 `d2d6196581ba8d2cfb46f0301a1aa33d7b38bffed8f10e55473614edf6e2aa0c`):
  after the run, the **Pattern Editor** panel lists `Kicker`, `Script Track A`, `Script Track B`, while the
  Arranger above it still lists the original four tracks. The rows the sweep reported as missing are on
  screen.
- `logs/a2-after-undo-pattern-editor.png` (sha256 `011958579add3546f6cefc963cee26669150a6134710f05dc3c08a7ab9fe4693`):
  after ONE undo, the Pattern Editor lists only `Kicker`; the Arranger is unchanged.

### Part B — the outcome the step expected is reachable, in one undo step (`logs/repro-2.log`, EXIT=0)

The same two names through the registered command the arrangement uses, in ONE `script.run`:
`zene.command('track.add', {type = 'instrument', name = 'Script Track A'})` (and `'Script Track B'`).

```
ARRANGEMENT BEFORE THE track.add RUN: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER THE RUN:            [..., 'Script Track A', 'Script Track B']
UNDO: {..., 'undone_command': 'script.run', 'undone_commands': 1}
ARRANGEMENT AFTER ONE UNDO:           ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER ONE REDO:           [..., 'Script Track A', 'Script Track B']
```

`logs/b1-after-redo-arrangement.png` (sha256 `51c1a399e1537e8c17ec1e3ffddafe0c443aeb94e2260544b871db53afda9f1e`)
shows the six-track Arranger after that redo.

### Negative control (`logs/negctl-1.log`, EXIT=1)

`logs/negctl-1.py` asserts the sweep's own reading — "the watched arrangement list must move after the
fixture run" — and FAILS on it, with `track.list` reporting `count: 4` before and after and the same four
names. So the measurement discriminates: the observation that the arrangement does not move is reproducible,
and a driver that passed here would have made this finding REAL.

## Commands and EXIT codes

```
W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-one-undo-reverts-everything-a-sc-e7d694fc07a6
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-one-undo-reverts-everything-a-sc-e7d694fc07a6.r1/logs
S=/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58

cd $W/tests && PYTHONPATH=$W/tests timeout 600 python3 $L/repro-1.py $W/build/zene \
  $S/fixtures/lua/add-two-tracks.lua $L > $L/repro-1.log 2>&1; echo EXIT=$?         # EXIT=0
cd $W/tests && PYTHONPATH=$W/tests timeout 600 python3 $L/repro-1.py $W/build/zene \
  $S/fixtures/lua/add-two-tracks.lua $L > $L/repro-2.log 2>&1; echo EXIT=$?         # EXIT=0
cd $W/tests && PYTHONPATH=$W/tests timeout 600 python3 $L/negctl-1.py $W/build/zene \
  $S/fixtures/lua/add-two-tracks.lua > $L/negctl-1.log 2>&1; echo EXIT=$?           # EXIT=1 (expected)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-1.log 2>&1; echo EXIT=$?                                       # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-2.log 2>&1; echo EXIT=$?                                       # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W \
  gui-1201-session-one-undo-reverts-everything-a-sc-e7d694fc07a6 \
  > $L/submit-check-1.log 2>&1; echo EXIT=$?                                        # EXIT=0
```

`repro-1.log` and `repro-2.log` are the same driver; `repro-2.log` is the second run, after I added the
`ARRANGEMENT AFTER ONE UNDO` print. Both exited 0 with the observations quoted above. No product file
changed, so no build was needed: the binary is this worktree's already-built `build/zene` at
`e7d694fc07a6abbc63da09b1c10c325ed556f88d`.

`feature-check-1.log` (EXIT=0, before the report existed): `0 changed files`, PASS on fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
file-length ("no new item in your files"); `RESULT: PASS`. `feature-check-2.log` (EXIT=0) is the same table
on the tree that holds this report: `1 changed files`, every row PASS. `submit-check-1.log` (EXIT=0) ran
after the report was committed: `RESULT: PASS - submit`, with `commits on the branch`, `working tree clean`,
`report`, `tests added or changed` (claim-only closure) and `gates` all PASS.

## What the sweep fixture should do (outside this repository)

- To move what the step watched, write the two tracks the arrangement way:
  `zene.command('track.add', {type = 'instrument', name = 'Script Track A'})` (proven in part B above).
- Or keep the fixture and assert on the Pattern Editor rows: `patternStore:trackCount()` and
  `patternStore:track(i):name()` (proven in part A above). Either way the observation after Ctrl+Z /
  Ctrl+Shift+Z must use the container the fixture wrote.

## Self-check

Verdict: FALSE-POSITIVE, no product change. Each ASK item from `submit_check.py`, answered with this
session's evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There
   is no product change, so this is a claim-only closure and there is no red/green pair in the fix sense.
   The executable evidence is the driver pair: `logs/repro-2.log` EXIT=0 (the fixture's rows land in the
   PatternStore, one undo removes them, one redo restores them as one step) and `logs/negctl-1.log` EXIT=1
   (the sweep's own assertion — that the watched arrangement list must move — fails), which shows the
   observation discriminates rather than passing vacuously.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)."** The drivers take no timestamps and inject no delays. Readiness is the harness's bounded
   `wait_ready` poll on `control.ping` (`tests/control_socket_harness.py`), ordering is request/response on
   one socket, and every assertion reads text the engine returned (`track.list`, the `control.undo` /
   `control.redo` replies, the Lua rows probe) or the project file `project.save` wrote. The one ordering
   rule the design imposes is honoured: no `script.run` between the change and the undo (a read-only script
   run itself becomes the newest command), so the probe runs before the fixture and after the redo.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** Nothing was changed, so no caller moves. Both entries into the same behaviour were
   exercised this session: the Lua binding
   (`src/core/ScriptBindings.cpp:920` → `src/core/ScriptEngine.cpp:526-528`, part A) and the arrangement
   command `track.add` (part B).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers."** No product file changed (`feature-check-1.log`: `0 changed files`),
   so no save format, load path, limit or command surface moved. The two saves taken in `repro-2.log` — the
   one right after the undo and the one after the redo — round-trip that difference: the first holds neither
   `Script Track A` nor `Script Track B`, the second holds both. The session started as the stock four-track
   arrangement (`TripleOscillator`, `Sample track`, `Pattern 0`, `Automation track`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it."** `include/ScriptEngine.h:162` (the command creates "an instrument row in the pattern store"),
   `src/core/ScriptEngine.cpp:526-528` (it creates it in `Engine::patternStore()`),
   `include/PatternStore.h:60-62` (PatternStore rows are not Song Editor tracks),
   `docs/LUA-API-SURFACE.md:130` (the binding is on `PatternStore`), and `src/core/ControlCommandsScript.cpp:451-454`
   (everything a script changed is ONE undo step, proven in part A).

Also checked, though not asked: no control command was added, so the ControlCommandsSnapshot canary is
untouched; nothing runs on the audio thread; the only changed file is this report, which needs no source
registration.

**Not verified.** The sweep's own harness was not re-run (its fixtures and expectations live outside this
repository); the Pattern Editor rows are shown through the product's `window.screenshot`, the Lua API and the
saved project, not through a mouse click on the fixture in the sweep's own environment.

## Other findings

- `docs/specs/AGENT-SURFACE-INVENTORY.md:127` calls the binding "Add an instrument track (headless)" and
  still writes the API as `lmms.patternStore():addInstrumentTrack()` (the namespace is `zene` now). The row
  does name `patternStore`, but the phrase "add an instrument track" next to Song-Editor capabilities is
  where an arrangement-track expectation is easy to form. Left unchanged: documentation is outside this
  finding's scope and a doc edit would not change the behaviour under test.
- `zene.command` returns the command's *result* object, not an `{ok}` wrapper
  (`src/core/ScriptCommandBridge.cpp:275-314`, `pushObject(L, request.result.result)`), so a script cannot
  read `ok` from it; my driver's `track.add A=nil B=nil` print is that, not a refusal — the arrangement
  grew, as the log shows.
- Both live runs print `JO-ID … already in use by automatablemodel:…` while loading the start-up project.
  Not investigated; it did not affect any observation here.

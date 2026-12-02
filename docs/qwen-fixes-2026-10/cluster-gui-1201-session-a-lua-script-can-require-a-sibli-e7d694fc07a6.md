FALSE-POSITIVE

# Cluster gui-1201-session-a-lua-script-can-require-a-sibli: "The fixture creates a Pattern Editor track, not an arrangement track"

Control `b-lua-require-sibling-module` (*A Lua script can require a sibling module file in its own folder*,
`docs/050-features/Q050-051.md`). The sweep ran `{FIXTURES}/lua/main.lua` through File > Run Script...,
watched the **Arranger's** track list and recorded "main.lua reported Script finished but no
'util says 42' track appeared".

## Verdict

Not a product defect. `main.lua` asks for a **Pattern Editor** row:
`zene.song():patternStore():addInstrumentTrack()`. That binding creates the row in
`Engine::patternStore()` by name, by the command's documented meaning and by the class contract, and the row
*does* appear there: this session's run of the sweep's own fixture shows `row[1]=util says 42` in the
PatternStore and the Pattern Editor panel rendering it, while the Arranger keeps its four tracks — the
container the sweep watched, which that fixture never writes. The other half of the control holds too: the
sibling require logs `hello from util.lua, answer 42`, and `require('../outside')` is refused with
`'..' is not allowed in a module name` and adds nothing.

An arrangement row is not missing from the product either: `zene.command('track.add', ...)` adds one from a
script (proven below). Writing the track into the Arranger from `patternStore():addInstrumentTrack()` would
change the documented script API and break the test that pins it.

## Code evidence (file:line, read this session)

- Fixture (outside the repository):
  `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/fixtures/lua/main.lua` is
  `local util = require("util")`, `local t = zene.song():patternStore():addInstrumentTrack()`,
  `t:setName("util says " .. util.answer)`. It asks the PatternStore, never the Song.
- `src/core/ScriptBindings.cpp:920-928` — `LuaPatternStore::addInstrumentTrack()` queues
  `ScriptCommand::Type::AddInstrumentTrack`, flushes it, and returns the wrapper for the newest **pattern
  store** row (`engine->trackAt(engine->patternTrackCount() - 1)`).
- `src/core/ScriptEngine.cpp:526-528` — that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`. The row is created in the PatternStore,
  never in the Song.
- `include/ScriptEngine.h:162` — the command's own declaration: `AddInstrumentTrack, //!< create an
  instrument row in the pattern store`.
- `include/PatternStore.h:60-62` — the class contract: "Do not confuse tracks and clips in the PatternStore
  with PatternTracks and PatternClips. - PatternTracks are used in the Song Editor."
  (`class LMMS_EXPORT PatternStore : public TrackContainer` at `:64`.)
- `docs/LUA-API-SURFACE.md:130` — the binding is listed as `class PatternStore: addInstrumentTrack`
  (`zene: patternStore` at `:178`), not on `Song`.
- `docs/specs/AGENT-SURFACE-INVENTORY.md:127` — names the receiver itself:
  `lmms.patternStore():addInstrumentTrack()`.
- `tests/src/core/ScriptBindingsTest.cpp:322-334` — `instrumentTrackWrapper()` already pins the meaning:
  `store.addInstrumentTrack()` (line 327), then `engine->trackAt(0)` (line 330), i.e. PatternStore row 0.
  It passes on this branch (`logs/test-1.log`, EXIT=0).
- `src/gui/MainWindow.cpp:1079-1104` — the menu path the control names: `runScript()` opens the file
  picker, invokes `script.run` with `{"path": ...}`, and shows "Script finished" when `result.ok`. It makes
  no claim about which view shows the result.
- `docs/050-features/Q050-051.md` — the control's feature (sandboxed module imports) specifies module
  resolution, refusals and bounds. It says nothing about which track container an imported module's value
  is written into; the track is the fixture's own witness for `answer 42`.

## Live evidence (this session, the worktree's own `build/zene`, control socket)

Drivers are in the log folder: `repro-1.py` (sha256
`4624fba4a0b5ab1585c6280b7480fe21cb7998cae221998232c28bbede703927`) and `repro-2-negative.py` (sha256
`cb653ec2f6b46e31fb773446a82007b9343809be6cf525f420fd893a869d2ae8`). Both use the repository's shared
harness `tests/control_socket_harness.py`, which starts the real binary with `--control-socket`. `repro-1.py` drives `script.run` with the **path** form — the same command and
argument `MainWindow::runScript()` passes — over the sweep's own fixture files.

### 1. The fixture's track lands in the PatternStore, named, and the Arranger stays put (`logs/repro-2.log`, EXIT=0)

```
ARRANGEMENT BEFORE: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
PATTERNSTORE ROWS BEFORE: (1, ['Kicker'])
MAIN.LUA LOG: 'hello from util.lua, answer 42'
ARRANGEMENT AFTER: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
PATTERNSTORE ROWS AFTER: (2, ['Kicker', 'util says 42'])
PATTERN PANEL STATE: '{"editor": "pattern", "panel": "pattern", "view": "arrange", "visible": true}'
SCREENSHOT: .../logs/pattern-editor.png exists=True
REQUIRE-OUTSIDE ERROR: '... require \'../outside\': \'..\' is not allowed in a module name ...'
ARRANGEMENT AFTER track.add: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track', 'util says 42']
=== PASS ===
```

`logs/pattern-editor.png` (1600x1000, rendered by the product's own `window.screenshot` after
`window.toggle {editor: "pattern"}`) shows the **Arranger with its four tracks** and, in the **Pattern
Editor** panel below it, the rows `Kicker` and `util says 42`. The track the control says should appear is
there, in the view that owns it.

### 2. The control's own require half (`logs/repro-2.log`, EXIT=0)

`main.lua` runs `ok` with `changed_project: true` and `log: ["hello from util.lua, answer 42"]`;
`require-outside.lua` comes back `ok: false`, `kind: refused`, message
`require '../outside': '..' is not allowed in a module name`, and neither container changed afterwards
(the driver asserts both).

### 3. The sweep's expectation taken literally fails on this branch (`logs/repro-3.log`, EXIT=1)

`repro-2-negative.py` asserts exactly what the sweep expected — after `main.lua`, the Arranger holds
`util says 42`:

```
ARRANGEMENT BEFORE: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
ARRANGEMENT AFTER:  ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
FAIL: the sweep's arrangement expectation
  - the sweep's expectation does not hold: the arrangement is ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
=== FAIL ===
```

Together with run 1 (same track, PatternStore assertion, EXIT=0) this is the red/green pair for the
observation: the assertion that names the Arranger fails, the one that names the container the fixture
writes passes.

### 4. The sweep's own capture shows the same reading

`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/chunk-07/shot-26.png` (the
`pair` of the result record) shows the `require-outside.lua` refusal dialog over an Arranger with the same
four tracks, and the Pattern Editor panel **not open** (the Mixer tab is selected). The row was out of
sight, not absent.

## Why the change must not be made

Redirecting `LuaPatternStore::addInstrumentTrack()` to the Song would (a) contradict
`include/ScriptEngine.h:162`, `include/PatternStore.h:60-62` and `docs/LUA-API-SURFACE.md:130`;
(b) break `ScriptBindingsTest::instrumentTrackWrapper` (`tests/src/core/ScriptBindingsTest.cpp:330` asserts
PatternStore row 0) and every sibling read that goes through
`ScriptEngine::trackAt()`/`patternTrackCount()` (`src/core/ScriptEngine.cpp:850-863`, e.g.
`LuaPatternStore::addPattern()` at `src/core/ScriptBindings.cpp:935-955`); and (c) make
`patternStore():trackCount()` stop describing the rows the same object just created. A Song track from a
script already exists and works — `zene.command('track.add', {type = 'instrument', name = 'util says 42'})`
added the fifth Arranger track in `logs/repro-2.log`.

## What the sweep should do (outside this repository)

- Assert on the container the fixture writes: `patternStore:trackCount()` and
  `patternStore:track(i):name()` — proven in `logs/repro-2.log` (EXIT=0); or
- write the track the arrangement way, `zene.command('track.add', {type = 'instrument', name = 'util says 42'})`,
  also proven in `logs/repro-2.log`.
Either way the observation must look at the container the fixture asked for.

## Commands and EXIT codes

```
W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-a-lua-script-can-require-a-sibli-e7d694fc07a6
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-a-lua-script-can-require-a-sibli-e7d694fc07a6.r1/logs
S=/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58

cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-1.py $W/build/zene $S/fixtures/lua $L \
  > $L/repro-1.log 2>&1; echo EXIT=$?            # EXIT=1 (my driver's own count bug, see Other findings)
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-1.py $W/build/zene $S/fixtures/lua $L \
  > $L/repro-2.log 2>&1; echo EXIT=$?            # EXIT=0  (every observation held)
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-2-negative.py $W/build/zene $S/fixtures/lua \
  > $L/repro-3.log 2>&1; echo EXIT=$?            # EXIT=1  (the sweep's Arranger expectation)
cmake --build $W/build --target ScriptBindingsTest -j4 > $L/build-1.log 2>&1; echo EXIT=$?   # EXIT=0
cd $W/build/tests && ctest -R ScriptBindingsTest --output-on-failure > $L/test-1.log 2>&1; echo EXIT=$?  # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-1.log 2>&1; echo EXIT=$?    # EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W \
  > $L/feature-check-2.log 2>&1; echo EXIT=$?    # EXIT=0, on the tree that holds this report
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W \
  gui-1201-session-a-lua-script-can-require-a-sibli-e7d694fc07a6 > $L/submit-check-1.log 2>&1; echo EXIT=$?
                                                 # EXIT=0: five PASS, five ASK items, "RESULT: PASS - submit"
```

`feature-check-2.log` (EXIT=0) is the same gate on the tree that holds this report: `1 changed files`, every
row PASS, `RESULT: PASS`. `submit-check-1.log` (EXIT=0) prints `PASS commits on the branch`, `PASS working
tree clean`, `PASS report ...`, `PASS tests added or changed - claim-only closure`, `PASS gates`, and
`RESULT: PASS - submit`; its five ASK items are answered in `## Self-check` below.

`feature-check-1.log` (EXIT=0) on the unchanged tree: `0 changed files`, PASS on fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity
("no new item in your files"), file-length ("no new item in your files"); `RESULT: PASS`.
No product file changed, so no rebuild of `zene` was needed; the binary used is the worktree's own
`build/zene` at `e7d694fc07`. `build-1.log` builds only the test target used for the pinned contract.

## Self-check

Verdict: FALSE-POSITIVE, no product change. The `submit_check.py` items, answered with this session's
evidence:

1. **Regression test FAILS with the product change reverted and PASSES with it.** No product change, so
   there is no red/green pair to produce; this is a claim-only closure, which the check accepts for
   FALSE-POSITIVE. The executable evidence is the driver pair: `logs/repro-2.log` (EXIT=0) asserts the
   track in the PatternStore and the require behaviour; `logs/repro-3.log` (EXIT=1) asserts the sweep's
   Arranger expectation and fails, so the two assertions do distinguish the containers.
2. **Deterministic.** No timestamps, sleeps or races: the drivers take no clock, inject no delay, and every
   assertion is on text the engine returned (`track.list` names, the `script.run` log, the error message,
   `window.get_state`) or on the PNG the product wrote. Ordering is request/response on one socket, with the
   harness's bounded `control.ping` readiness poll (`tests/control_socket_harness.py:455`).
3. **Fix at the cause and complete.** No fix. Both entries into the behaviour were checked and left
   untouched: the binding (`src/core/ScriptBindings.cpp:920`) and its sibling `addPattern()`
   (`:935-955`), which uses the same command and the same container; and the Arranger path
   (`zene.command('track.add', ...)`), exercised in `logs/repro-2.log`.
4. **No collateral damage.** No product file changed (`logs/feature-check-1.log`: `0 changed files`); no
   save format, load path, limit or command surface moved; the project format and old projects are
   untouched.
5. **ALREADY-FIXED or FALSE-POSITIVE evidence.** `include/PatternStore.h:60-62`,
   `src/core/ScriptEngine.cpp:526-528`, `include/ScriptEngine.h:162`, `docs/LUA-API-SURFACE.md:130`,
   `docs/specs/AGENT-SURFACE-INVENTORY.md:127`, plus the live run `logs/repro-2.log` and the capture
   `logs/pattern-editor.png`.

Also checked: no control command added (ControlCommandsSnapshot canary untouched), nothing runs on the
audio thread, and no test was added, weakened or skipped.

**Not verified.** The sweep harness itself was not re-run end to end (its fixtures and expectations live
outside this repository); the sweep's own artifacts were read, not regenerated. The GUI capture was made
with the offscreen platform, so it shows layout and state, not a physical screen.

## Other findings

- `logs/repro-1.log` (EXIT=1) is my own driver's bug, kept for the record: it compared the number of log
  lines the probe returned instead of the parsed `patternStore.trackCount`. The driver was corrected before
  `logs/repro-2.log`; the failure says nothing about the product.
- The first `repro-2-negative.py` run crashed on a `timeout` keyword the inner helper did not accept
  (`TypeError`), before printing any verdict; `logs/repro-3.log` is the corrected run.
- The Pattern Editor rows are only visible when the shell's "Pattern Editor" panel is open (bottom tab).
  The sweep never opened it, which is what made a row that exists look absent. A session-view check that
  wants to see PatternStore rows must open that panel or read `patternStore:track(i):name()`.
- `docs/specs/AGENT-SURFACE-INVENTORY.md:127` labels the binding "Add an instrument track (headless)" while
  its neighbouring rows are all pattern/PatternStore rows and the receiver is spelled out. It is accurate;
  it was left unchanged.
- The two earlier reports on this branch for the same reading (`cluster-gui-1129-session-b-...md`,
  `cluster-gui-1201-session-one-undo-...md`) reach the same verdict; this report's evidence is its own.

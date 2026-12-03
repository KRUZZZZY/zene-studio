FALSE-POSITIVE

# Cluster gui-1202-session-b-lua-require-sibling-module-b24-6df5d524a1d5: "PatternStore track mistaken for a missing Arranger track"

Control `b-lua-require-sibling-module` (check B24). The sweep ran `{FIXTURES}/lua/main.lua` (and
`add-two-tracks.lua`) through File > Run Script..., watched the **Arranger**, and saw no new track.

## Verdict

Not a product defect. Both fixtures call `zene.song():patternStore():addInstrumentTrack()`, which by
design creates a row in the **PatternStore** (the Pattern Editor), not a Song/Arranger track. The row
exists and is named correctly; the Arranger was never written. The sibling `require` also behaves as the
control specifies (sibling resolves, `'../outside'` is refused). No product file changed.

## Code evidence (file:line, read this session)

- `src/core/ScriptBindings.cpp:920-927` — `LuaPatternStore::addInstrumentTrack()` enqueues
  `ScriptCommand::Type::AddInstrumentTrack`, flushes, returns the wrapper for
  `engine->trackAt(engine->patternTrackCount() - 1)` (the newest pattern-store row).
- `src/core/ScriptEngine.cpp:526-528` — that command is
  `Track::create(Track::Type::Instrument, Engine::patternStore())`: PatternStore, never the Song.
- `include/ScriptEngine.h:162` — `AddInstrumentTrack, //!< create an instrument row in the pattern store`.
- `include/PatternStore.h:60-62` — class contract: "Do not confuse tracks and clips in the PatternStore
  with PatternTracks ... PatternTracks are used in the Song Editor."
- `docs/LUA-API-SURFACE.md:130` — listed as `class PatternStore: addInstrumentTrack`, not on `Song`.
- `tests/src/core/ScriptBindingsTest.cpp:327-330` (`instrumentTrackWrapper`) already pins it:
  `store.addInstrumentTrack()` then `engine->trackAt(0)` is pattern-store row 0.
- Fixtures (outside the repo), `.../ux-sweep/session/runs/m0-train-59/fixtures/lua/main.lua`:
  `local t = zene.song():patternStore():addInstrumentTrack()`; `add-two-tracks.lua` the same, twice.
- The sweep's expectation text (`expected-uses.json` / results.jsonl) says "the track 'util says 42'
  appears" and never names the Arranger; the sweep agent looked at the Arranger. Its own capture
  (`chunk-07/shot-26.png`) has the Pattern Editor panel closed, so the row was out of sight, not absent.

An Arranger track from a script exists separately: `zene.command('track.add', {type='instrument', ...})`
(proven below). Redirecting `addInstrumentTrack()` to the Song would contradict the contract lines above,
break `instrumentTrackWrapper`, and desynchronise `patternStore():trackCount()` / `addPattern()`
(`ScriptBindings.cpp:935-955`), which read the same container.

## Live evidence (this session, this worktree's `build/zene`, control socket)

Drivers in the log folder (`repro-1.py` sha256
`4624fba4a0b5ab1585c6280b7480fe21cb7998cae221998232c28bbede703927`; `repro-2-negative.py` sha256
`cb653ec2f6b46e31fb773446a82007b9343809be6cf525f420fd893a869d2ae8`), reused from the sibling cluster
gui-1201 and run against the m0-train-59 fixtures. They use `tests/control_socket_harness.py` and
`script.run {path}` — the command `MainWindow::runScript()` sends.

`logs/repro-1.log` (EXIT=0):

```
ARRANGEMENT BEFORE: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
PATTERNSTORE ROWS BEFORE: (1, ['Kicker'])
MAIN.LUA LOG: 'hello from util.lua, answer 42'
ARRANGEMENT AFTER: ['TripleOscillator', 'Sample track', 'Pattern 0', 'Automation track']
PATTERNSTORE ROWS AFTER: (2, ['Kicker', 'util says 42'])
REQUIRE-OUTSIDE ERROR: ... require '../outside': '..' is not allowed in a module name ...
ARRANGEMENT AFTER track.add: [..., 'Automation track', 'util says 42']
=== PASS ===
```

`logs/pattern-editor.png` (sha256 `771eea80eb3e41859f9fe5f943aba309c7537835908b80118afa4b368f34e42c`,
rendered by `window.screenshot` after `window.toggle {editor:"pattern"}`) shows the Arranger with its four
tracks and the Pattern Editor panel with rows `Kicker` and `util says 42` — I viewed it.

`logs/repro-2.log` (EXIT=1) asserts the sweep's literal expectation (track in the Arranger after
`main.lua`) and fails, as intended: the arrangement is unchanged. Together, the assertion naming the
Arranger fails and the one naming the container the fixture writes passes.

## Commands and EXIT codes

```
W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-b-lua-require-sibling-module-b24-6df5d524a1d5
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-lua-require-sibling-module-b24-6df5d524a1d5.r1/logs
S=/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-59
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-1.py $W/build/zene $S/fixtures/lua $L > $L/repro-1.log 2>&1; echo EXIT=$?          # EXIT=0
cd $W/tests && PYTHONPATH=$W/tests timeout 280 python3 $L/repro-2-negative.py $W/build/zene $S/fixtures/lua > $L/repro-2.log 2>&1; echo EXIT=$?  # EXIT=1 (expected: the sweep's Arranger expectation fails)
```

No product file changed, so no rebuild; the binary is the worktree's `build/zene` at `4a2f1a27cf`.

## What the sweep should do (outside this repository)

Look in the Pattern Editor / assert on `patternStore:trackCount()` and `patternStore:track(i):name()`, or
make the fixture write an Arranger row with `zene.command('track.add', {type = 'instrument', name = ...})`.

## Other findings

- Usability note, not fixed here: a script run that only adds Pattern Editor rows gives no on-screen hint
  where they went ("Script finished" only). A product decision (e.g. a toast naming the container), not a
  defect in this binding.

## Self-check

`submit_check.py` (EXIT=0, `RESULT: PASS - submit`; `logs/submit-check-1.log`) and `feature_check.py`
(EXIT=0, `RESULT: PASS`; `logs/feature-check-1.log`) passed. Its five ASK items:

1. **Regression test red/green.** No product change, so no red/green pair; claim-only closure for
   FALSE-POSITIVE. The executable pair is the drivers: `repro-1.log` (EXIT=0, assertion on the
   PatternStore container) vs `repro-2.log` (EXIT=1, assertion on the Arranger). The existing
   `ScriptBindingsTest::instrumentTrackWrapper` (`tests/src/core/ScriptBindingsTest.cpp:327-330`) pins the
   contract; I did not re-run it this session.
2. **Deterministic.** The drivers use no clocks or sleeps beyond the harness's bounded socket-readiness
   poll; every assertion is on text the engine returned (`track.list`, `script.run` log/error).
3. **Cause/complete.** No fix. Siblings checked by reading: `addPattern()` (`ScriptBindings.cpp:935-955`)
   uses the same command/container; the Arranger path `track.add` was exercised in `repro-1.log`.
4. **No collateral damage.** No product, save-format or command-surface change (`feature-check-1.log`:
   `1 changed files`, the report only).
5. **FALSE-POSITIVE evidence.** `src/core/ScriptEngine.cpp:526-528`, `include/ScriptEngine.h:162`,
   `include/PatternStore.h:60-62`, `docs/LUA-API-SURFACE.md:130`, `src/core/ScriptBindings.cpp:920-927`,
   plus `repro-1.log` and `pattern-editor.png`.

**Not verified.** The sweep harness was not re-run end to end; its artifacts were read, not regenerated.
The ScriptBindingsTest was not run this session.

Delegation: Haiku copied the two existing drivers and ran them against this worktree's `build/zene`,
reporting exit codes and the key output lines, which I re-read from the logs. I read the code, wrote the
verdict and this report myself.

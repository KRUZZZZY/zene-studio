FALSE-POSITIVE

# Cluster gui-1129-session-b-undo-after-run-script-b24: "Lua-created PatternStore tracks do not appear as Arrangement tracks"

## Verdict

Not a defect. `PatternStore:addInstrumentTrack()` is specified to add an instrument row
to the Pattern Editor's `PatternStore`. It is not specified to add a track to the Song
Editor (Arrangement). The sweep looked at the Arrangement, which by contract stays
unchanged. No product code was changed.

## Evidence (file:line, read this session)

- Contract: `include/PatternStore.h:39-63`. The PatternStore is the backend of the Pattern
  Editor. Lines 60-62: "Do not confuse tracks and clips in the PatternStore with
  PatternTracks and PatternClips. PatternTracks are used in the Song Editor."
- Binding: `src/core/ScriptBindings.cpp:920-927`. `LuaPatternStore::addInstrumentTrack()`
  enqueues `AddInstrumentTrack` and reads the new row back from the pattern store
  (`engine->trackAt(engine->patternTrackCount() - 1)`).
- Apply side: `src/core/ScriptEngine.cpp:526-528`. `Track::create(Track::Type::Instrument,
  Engine::patternStore())`. The target container is the PatternStore, not the Song.
- Readback: `src/core/ScriptEngine.cpp:850-864`. `patternTrackCount()` and `trackAt()` index
  `Engine::patternStore()->tracks()`.
- Existing test of that contract: `tests/src/core/ScriptBindingsTest.cpp:322-334`
  (`instrumentTrackWrapper`) asserts the new track is `trackAt(0)`, i.e. row 0 of the
  PatternStore.
- Design note: `docs/LUA-SCRIPT-DEVICES-DESIGN.md:82` lists `AddInstrumentTrack` as "an
  instrument row in the pattern store" (`include/ScriptEngine.h:162`).
- The menu path is `src/gui/MainWindow.cpp:1032-1058`. It calls `script.run` and shows "Script
  finished" when `result.ok`. It makes no claim about which view shows the result.
- The finding's own repro text concedes the point: "an unchanged Arrangement does not show
  whether the PatternStore tracks were added." The fixture scripts (add-two-tracks.lua,
  main.lua) are not in the repository, so I could not run them. The claim rests on the code
  above, not on a run.

Making the binding add Song-Editor tracks instead would change the documented script
behaviour and break `ScriptBindingsTest::instrumentTrackWrapper` and every caller of
`trackAt()`. An "owner's expected use" for Arrangement tracks would be a feature request
and a new API (it needs a Song-level track binding), not a bug fix here.

## Commands run

No build or test was run: the verdict rests on reading code, and no product file changed.
No regression test was added, because nothing was fixed.

## Self-check

- Verdict has file:line evidence: yes, see above.
- Regression test: not applicable, FALSE-POSITIVE with no product change.
- Regression test fails without / passes with the fix: not applicable, no fix (FALSE-POSITIVE, no product change; no red/green exit codes exist).
- Determinism: no test added.
- Fix at the cause, callers and siblings: no change made. I checked the siblings of the binding: `LuaPatternStore::addPattern()` (`src/core/ScriptBindings.cpp:935-950`) uses the same `AddInstrumentTrack` command and the same PatternStore.
- Collateral damage: none, no product file changed; saved data and old projects are untouched.
- Contract for FALSE-POSITIVE: `include/PatternStore.h:60-62` and `src/core/ScriptEngine.cpp:526-528`.
- Completion check: `submit_check.py` printed `RESULT: PASS - submit`, EXIT=0 (log `submit-1.log`). `feature_check.py` ran inside it and passed.
- Not verified: the Pattern Editor rows and undo/redo of the scripts in the live GUI (the
  fixture scripts are absent from the repo).

Delegation: none. The session needed only code reading and no build, test or mechanical
edit, so nothing was worth handing to Haiku.

## Other findings

- The "undo after run script" part of the check name (one undo step for everything a script
  changes, per the comment at `src/gui/MainWindow.cpp:1043-1044`) was not examined here.

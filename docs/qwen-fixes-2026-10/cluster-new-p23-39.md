FALSE-POSITIVE - cluster new-p23-39: `transport.tempo_map_clear` already switches the map off

## The finding

`tempo_map_clear may leave the map active` (src/core/ControlCommandsTransportMap.cpp:459-462,
historical lines). The finding says the handler "only calls map.clear() and never explicitly
deactivates it", with the condition "TempoMap::clear does not reset the active flag", and
proposes `setActive(false)` before/with clear, or to ensure clear deactivates.

## Verdict: FALSE-POSITIVE

The condition the finding rests on is false on this branch, and the handler's single
`map.clear()` *is* the deactivation step it asks for.

1. `include/TempoMap.h:184-188` -- the map's own `clear()` resets both members:

       void clear()
       {
           m_count = 0;
           m_active = false;
       }

   `m_active` is the authority flag read by `active()` and written by `setActive()`
   (`include/TempoMap.h:176-177`); it is also what `shouldPersist()` returns
   (`include/TempoMap.h:182`). Clearing the events and clearing the flag are one call.

2. `src/core/ControlCommandsTransportMap.cpp:459-462` -- the handler calls exactly that call:

       if (!editMapWithUndo(song, before, [](TempoMap& map) {
               map.clear();
               return true;
           }))

   The reply's `active` field is read back from the edited map, not from a stale copy:
   `mutationResult` inserts `map.active()` (`src/core/ControlCommandsTransportMap.cpp:220-226`),
   so a `transport.tempo_map_clear` reply reports `active:false`. The `before` map is captured
   before the edit (`:452`) and is what the action checkpoint restores, flag included.

3. The intended contract says the same thing. `docs/TEMPO-MAP.md:147` classifies the command as
   "every event + switch off, one step"; `docs/TEMPO-MAP.md:128-134` lists "cleared" among the
   ways a map stops being in force and hands the engine's own frame/tick rate back.

4. This is not a defect that was repaired later on this branch. `git log -S 'm_active = false'
   -- include/TempoMap.h` returns one commit, `cb4a3823c1` ("030/w15 tempo map: tempo and
   time-signature events on the timeline (D11)"), the commit that introduced the file, and
   `git show cb4a3823c1:include/TempoMap.h` shows the same two-line body at introduction. The
   premise "TempoMap::clear does not reset the active flag" has never held here, so the finding
   is a false positive about the engine's contract rather than an already-fixed defect.

The finding's own metadata agrees it was a guess: `confidence: low`, `difficulty: needs_context`.

## Reproduction attempt (the trigger does not reproduce)

(a) A throwaway probe compiled against the worktree's `include/TempoMap.h` with the flags the
build tree uses for `src/core/TempoMap.cpp`
(`logs/tempo-clear-probe.cpp`, driver `logs/probe-build.py`, log `logs/probe-1.log`):

    before clear: active=1 count=0 shouldPersist=1
    after clear: active=0 count=0 shouldPersist=0
    COMPILE EXIT=0  LINK EXIT=0  RUN EXIT=0

(b) The repository's own command test drives the whole handler on a NON-EMPTY, ACTIVE map:
`ControlTempoMapCommandsTest::addRemoveClearEditTheMap` adds two tempo events, asserts the map is
in force (`QVERIFY(mapActive())`, tests/src/core/ControlTempoMapCommandsTest.cpp:212), calls
`transport.tempo_map_clear` (:257), and requires the cleared map to be off
(`QCOMPARE(mapActive(), false)`, :261; `removed` is 2, :259). That assertion is the property the
finding says is missing; it passes here. If `clear()` stopped resetting `m_active`, the published
`active` would come back true through `mutationResult()` (`:225`) and that `QCOMPARE` would fail.
I did not run a mutated build for that (the header is included by most of the core, so a mutation
costs a full core rebuild); the argument follows from the code path above and is marked as
reasoning, not as an executed red run.

## Test matrix: the paths checked

| path | where | result |
|---|---|---|
| normal: active map with events -> clear | ControlTempoMapCommandsTest::addRemoveClearEditTheMap (:198-264) | PASS |
| refusal: empty AND inactive -> invalid_args | same file :351-352 (guard at ControlCommandsTransportMap.cpp:453-457) | PASS |
| undo: clear restores the events AND the flag, one step | ControlTempoMapCommandsTest::everyMapEditUndoesToItsPreCommandState, step (6) at :572-579 | PASS |
| persistence: a cleared map writes nothing | TempoMapPersistenceTest | PASS |
| engine rate hand-back after clear | TempoMapTest (:442-445, "clearing the map did not restore the engine's timing scalar") | PASS |
| GUI Clear button (the user path) | TempoMapPanelTest::thePanelEditsTheMapThroughTheCommands clicks the button (:123-128) | PASS |
| audio thread | no product change; the follower reads the published flag (`src/core/Song.cpp:1559-1578`) | not touched |
| supported-platform build | no product change, nothing new to build; the report is prose | not touched |

## Callers and siblings walked

- `src/core/Song.cpp:1896` -- a new project clears the map the same way (`map.clear()` inside
  `m_tempoMap.edit`), and the comment at :1890-1895 relies on exactly this deactivation: a map
  from one project must not retime the next. It gets the flag reset from the same `clear()`.
- `src/gui/TempoMapPanel.cpp:237,251` -- the Clear button is created with
  `commandButton(..., "transport.tempo_map_clear")`; its click handler runs the command. No
  direct model write, so there is no second clear path that could miss the flag.
- The siblings in the same command file use the same edit/reply plumbing: `tempo_map_add`
  (registered from :303) and `tempo_map_remove` (:366) go through
  `editMapWithUndo`/`mutationResult`; `tempo_map_set_active` writes the same flag through
  `map.setActive(wanted)` (:501-503). The two ways of switching the map off therefore agree.
- `interchange.smf_import` replaces the whole map by assignment (`map = after`,
  `src/core/ControlCommandsInterchange.cpp:430`), so both members come from the imported map;
  it is unaffected by this finding.

## Commands and exit codes (copied from the logs in the run's log folder)

| # | command | log | exit |
|---|---|---|---|
| 1 | `cmake --build build --target ControlTempoMapCommandsTest TempoMapTest TempoMapPersistenceTest -j4` | build-1.log | 0 |
| 2 | `cmake --build build --target TempoMapPanelTest -j4` | build-2.log | 0 |
| 3 | `cd build/tests && ctest -R TempoMap --output-on-failure` (before target 2 was built) | test-1.log | 8 |
| 4 | `cd build/tests && ctest -R TempoMap --output-on-failure` (after) | test-2.log | 0 |
| 5 | `cd build/tests && ./ControlTempoMapCommandsTest addRemoveClearEditTheMap everyMapEditUndoesToItsPreCommandState -v1` | test-3.log | 0 |
| 6 | `python3 logs/probe-build.py` (probe above) | probe-1.log | 0 |
| 7 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-2.log | 0 |
| 8 | `git log -S 'm_active = false' -- include/TempoMap.h` | (stdout quoted in item 4 of the verdict) | 0 |
| 9 | `git show cb4a3823c1:include/TempoMap.h` | (stdout quoted in item 4 of the verdict) | 0 |

Run 3's exit 8 is my own incomplete build, not a failing assertion: ctest reported
`TempoMapPanelTest ... Not Run` ("Could not find executable"), while
`ControlTempoMapCommandsTest`, `TempoMapTest` and `TempoMapPersistenceTest` had already passed.
After run 2 the same command is 5/5 green (run 4: "100% tests passed out of 5").

Run 5 names the two slots: `PASS : ControlTempoMapCommandsTest::addRemoveClearEditTheMap()`,
`PASS : ControlTempoMapCommandsTest::everyMapEditUndoesToItsPreCommandState()`,
"Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted".

No product file was changed and no test was added, weakened or skipped: the verdict is
FALSE-POSITIVE and the property is already asserted by the tests above.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** Not
  applicable: there is no product change to revert. The property the finding describes is already
  asserted in-tree -- `tests/src/core/ControlTempoMapCommandsTest.cpp:212` requires the map to be
  active before the clear and `:261` requires it inactive after it; I ran that slot and it passed
  (run 5, exit 0), and the whole `ctest -R TempoMap` family is 5/5 green (run 4, exit 0). The
  probe in run 6 shows the same fact at the value level (`active=1` -> `active=0`).
- **The test is deterministic.** Both existing tests drive `ControlRegistry::invoke` synchronously
  and read `transport.tempo_map_get` back; there is no sleep, timer or thread in them. The probe
  is a pure function of the header. Nothing was injected because nothing new was written.
- **The fix is at the cause and complete / every caller and sibling checked.** No fix was needed;
  the walk above covers the handler (`ControlCommandsTransportMap.cpp:459-462`), the engine call
  it relies on (`include/TempoMap.h:184-188`), the project-clear caller (`Song.cpp:1896`), the
  GUI entry point (`TempoMapPanel.cpp:237,251`), the sibling commands (`set_active` at :501-503
  and the add/remove commands) and the MIDI-import replacement path.
- **No collateral damage.** No product, test or data file was changed, so old projects load and
  render exactly as before. The empty-map persistence rule (`TempoMap.h:179-182`) is untouched.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** `include/TempoMap.h:184-188` (clear resets
  `m_active`), `src/core/ControlCommandsTransportMap.cpp:459-462` (the handler calls that clear),
  `src/core/ControlCommandsTransportMap.cpp:225` (the reply reports the edited map's flag), and
  the intended contract at `docs/TEMPO-MAP.md:147` and `:128-134`.

## Other findings

- `docs/TEMPO-MAP.md:147` says "an already-empty map is `invalid_args`", but the guard at
  `src/core/ControlCommandsTransportMap.cpp:453-457` refuses only an empty AND inactive map. An
  empty-but-active map is cleared (no events removed, the map switched off), which is correct --
  it does change something -- so the code is right and the doc row is loosely worded. Not changed
  here: outside this finding.
- The finding's line numbers (459-462) still point at the right statement; only the premise about
  `TempoMap::clear` was wrong.

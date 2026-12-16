FIXED

# gui-1211: Transport tempo readout ignores the active tempo map

## Verdict
REAL bug, fixed (round 1), with the round-2 reviewer regression also fixed: the
mapped-tempo display must not hide the global tempo the field's gestures edit.

Round 1 made the header show the mapped tempo past a map event, but wheel/drag/keys
still stepped the hidden global model with no visible feedback, and double-click
typing opened on the global value while the field showed the mapped one. Round 2
makes the field honest in both directions:

- Past an active map event the field shows **"<mapped> (<global>)"** (e.g. `100 (128)`):
  the tempo in force at the play head first, the editable global tempo beside it.
  With no map event in force it shows the single global number exactly as before.
- The field's tooltip carries a detail line naming the editable value ("Tempo map in
  force: 100 BPM here; drag, scroll or type edits the global tempo 128 BPM"),
  refreshed with the value.
- Double-click typing opens on the global tempo (the value the commit writes), via a
  new `bindEditText` hook; the commit still writes the model as one journal step.

## Evidence (file:line)
- Pre-fix bind: `src/gui/shell/TransportReadouts.cpp:401` — `m_tempo->bind(&song->tempoModel(), ...)`.
- The map's answer at a tick: `Song::tempoAtTick` (`src/core/Song.cpp:1534`), already the
  value `transport.tempo_map_get` publishes as `tempo_at_position`
  (`src/core/ControlCommandsTransportMap.cpp:135`).
- The play position the header reads: `Song::getPlayPos()` (`include/Song.h:367`), the same
  source the Position readout already uses.
- Playback follower that changes the rate without the model: `Song::followTempoMap`
  (`src/core/Song.cpp:1553`).
- Editing paths in `ReadoutField` (`src/gui/shell/TransportReadouts.cpp`): `step()`
  (wheel/keys, was :206), drag in `mousePress/MoveEvent`, typed editor in
  `mouseDoubleClickEvent` (was :224) — all write the bound model; the fix makes the
  display, tooltip and editor opening value name that model honestly.
- Tick arithmetic (round-1 review correction): `DefaultTicksPerBar = 192`
  (`include/TimePos.h:39`), so in 4/4 a bar is 768 ticks: tick 192 is bar 2's first
  tick and tick 768 is bar 5's. Round 1's test/harness called 768 "bar 2"; round 2
  places the event at 192 and the past-event readback at 384 (bar 2's second half).

## Fix
`src/gui/shell/TransportReadouts.cpp` + `include/TransportReadouts.h`:
1. `tempoFieldText(song, global)` (file-local helper): mapped tempo at the play head,
   shown as `"<mapped> (<global>)"` when it differs from the global model, else the
   single number. The lambda in `bindToSong` delegates to it.
2. `tempoFieldDetailTip(song)`: the tooltip's second line while a map event governs
   the head, empty otherwise. `ReadoutField::bindDetailTip` + the refresh hook in
   `ReadoutField::refresh()` keep it current; `bindDetailTip` refreshes immediately
   so the first bind is not stale.
3. `ReadoutField::bindEditText`: double-click typing opens on the model value itself
   (the tempo field passes the global tempo), not on a derived display.
4. `TransportReadouts::tick()` refreshes the tempo field every 60 Hz frame alongside
   Position/Time, as in round 1.

No audio-thread change, no new control commands, no persistence change: the readout is
derived state. Sibling check: the Session launcher bar carries no tempo readout
(verified `src/gui/SessionTransportBar.cpp`); `transport.get_state`'s `tempo` is the
project global by its own contract; neither is this readout. The other model-bound
fields (Master volume, Transpose) display their model value directly and are
unaffected — the new hooks default to the old behaviour when unbound.

## Regression test
`tests/src/gui/TransportTempoReadoutTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`, offscreen like its neighbours):

- `theTempoFieldStillEditsTheGlobalTempo` — wheel step moves the global model
  128→129, readout follows (no-map editing contract unchanged).
- `theReadoutShowsTheMappedTempoPastTheEvent` — global 128; before the 100 BPM bar-2
  event (tick 192) the readout says 128; past it (tick 384) it says `100 (128)`, and
  the model is still 128.
- `switchingTheMapOffRestoresTheGlobalTempo` — with the map switched off the readout
  returns to the single global 128.
- `wheelPastAMapEventEditsTheShownGlobalTempo` (round 2) — past the event, one wheel
  notch moves the model 128→129 **and** the field to `100 (129)`; the tooltip names
  the new global value.
- `dragPastAMapEventEditsTheShownGlobalTempo` (round 2) — a 9 px drag (3 steps at
  3 px/step) moves the model to 131 and the field to `100 (131)`.
- `typingPastAMapEventEditsTheShownGlobalTempo` (round 2) — double-click opens the
  editor on `128` (the global value, not the mapped 100); committing `140` sets the
  model to 140, leaves the map event's 100 untouched, and the field shows `100 (140)`.

## Commands (EXIT codes; logs in the r2 run folder unless noted r1)
Round 1 (r1 logs, superseded screenshot/test ticks corrected in round 2):
- RED exit 8 (r1 test-1.log), GREEN exit 0 (r1 test-5.log); reversal exit 8/0
  (r1 test-4.log/test-5.log); gates exit 0 (r1 gates-3.log); submit_check PASS
  (r1 submit-check-2.log).

Round 2:
- RED (extended test vs round-1 product code): build EXIT=0 (build-1.log);
  `ctest -R TransportTempoReadoutTest` EXIT=8 (test-1.log) — all five mapped cases
  fail with Actual `"100"`, Expected `"100 (128)"`; the no-map editing case passes.
- GREEN family: build EXIT=0 (build-2.log; intermediate fixes to the detail-tip
  refresh and editor visibility guard in build-3/4/5.log, test-3/4.log EXIT=8 on the
  by-then-fixed sub-cases); `ctest -R TransportTempoReadoutTest` EXIT=0 (test-5.log).
  Family run `ctest -R 'TransportTempoReadoutTest|RecordRemainingTest|CpuDiagnosticsDialogTest|RecordModeMenuTest'`
  EXIT=8 (test-8.log) solely from the pre-existing environmental RecordRemainingTest
  failure below; the other three pass.
- Reversal proof (procedure 4b, final patch): `git diff -- src/gui/shell/TransportReadouts.cpp
  include/TransportReadouts.h > ...r2/logs/fix.patch && git apply -R .../fix.patch`
  EXIT=0; rebuild EXIT=0 (build-9.log); `ctest -R TransportTempoReadoutTest` EXIT=8
  (test-10.log, Actual `"100"` vs `"100 (128)"`). `git apply .../fix.patch` EXIT=0;
  rebuild EXIT=0 (build-10.log); `ctest -R TransportTempoReadoutTest` EXIT=0
  (test-11.log, Passed).
- GUI harness: `QT_QPA_PLATFORM=offscreen python3 ...r2/logs/drive_tempo_readout.py`
  EXIT=0 (harness-1.log): real built `zene`; `transport.set_tempo` 128;
  `transport.tempo_map_add` {tick 192, bpm 100}; `transport.seek` 1000;
  `tempo_map_get` tempo_at_position 100 / global_tempo 128; `window.screenshot`.
  The image (`tempo-readout-past-map-event.png`, opened and checked) shows the header
  TEMPO field reading **100 (128)** with the tempo lane's 100 step at bar 2 — the
  finding's state, now with the editable global visible beside the mapped tempo.
- Complexity refactor: gates-1.log showed `bindToSong` at CCN 12 (the two new
  lambdas' branches counted against it); the tempo format/detail logic moved to the
  file-local helpers `tempoFieldText`/`tempoFieldDetailTip`. Rebuilt (build-8.log
  EXIT=0), test EXIT=0 (test-9.log), `feature_check.py` EXIT=0 all PASS (gates-2.log).

## Pre-existing failure noticed (not this fix)
`RecordRemainingTest::theReadoutShowsTheCommandTheAgentsAreShown` fails in the family
run (test-8.log): `live.ok` FALSE, "cannot measure the volume holding
'/home/kruzzzzy/Documents/Zene Studio'" — that directory does not exist on this box.
Untouched by this change; the other five cases in that file pass. Left as found.

## Self-check
- Reversal proof: procedure 4b done for the final patch (apply -R → EXIT=8;
  apply → EXIT=0), logs test-10/test-11 named above; the round-1 proof is r1
  test-4/test-5.
- GUI screenshot: product's own `window.screenshot` after driving
  `transport.set_tempo`/`transport.tempo_map_add`/`transport.seek` on the real binary;
  image opened, shows `100 (128)` past the bar-2 event.
- No skip/xfail added; no gate weakened; no new control commands; no audio-thread code
  touched (UI-thread readout only); undo unchanged (model journal path untouched —
  the typed commit still goes through `addJournalCheckPoint` + `setValue`).

## Self-check answers (submit_check ASK items)
- *Regression test FAILS reverted / PASSES with the fix?* Yes, measured twice: round 1
  (r1 test-4/test-5) and round 2 final patch (test-10 EXIT=8 with the fix reverted,
  test-11 EXIT=0 with it applied; the red run shows Actual `"100"` vs Expected
  `"100 (128)"` in all five mapped cases).
- *Deterministic (no wall-clock/sleeps/races)?* Yes. Play head moved with
  `song->setPlayPos` to injected ticks (0, 192, 384); gestures delivered as synthetic
  `QWheelEvent`/`QMouseEvent` via `QApplication::sendEvent`; typed commit driven by
  emitting the editor's `editingFinished` signal with the readouts shown; the map
  event added through the registered command. No sleeps, no playback, no device.
- *Fix at the cause and complete (callers/siblings checked)?* Cause: the header's
  tempo bind/format and the field's edit paths. All `ReadoutField` edit paths (drag,
  wheel, keys, typed) were audited: they all write the bound model, so the fix makes
  the display (`100 (128)`), tooltip detail and editor opening value name that model —
  no path still edits a hidden value. Other `bind()` fields (Master, Transpose)
  display their model directly; the new hooks are inert unless bound. Session bar and
  `transport.get_state` checked as siblings above.
- *No collateral damage?* Display/tooltip/editor-opening only: nothing persisted
  differently, no limit added, old projects load identically (empty/inactive map
  answers the global tempo — proved by `switchingTheMapOffRestoresTheGlobalTempo`),
  and no-map behaviour is the old single number (proved by
  `theTempoFieldStillEditsTheGlobalTempo`).
- *ALREADY-FIXED / FALSE-POSITIVE?* Not applicable — verdict FIXED (round 1), round-2
  regression fixed here.
- *Gates:* `feature_check.py` EXIT=0, all rows PASS (gates-2.log), after extracting
  `tempoFieldText`/`tempoFieldDetailTip` to bring `bindToSong` under the CCN limit
  (gates-1.log had flagged CCN 12). `submit_check.py` to be re-run after commit; its
  ASK items are answered here with the evidence above.
